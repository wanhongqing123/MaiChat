#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "MaiCloudDriveClient.h"
#include "MaiCurlNetworkRoute.h"
#include "MaiFirstPartyRouteInternal.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <chrono>

#ifdef _WIN32
#include <windows.h>
#include "MaiNetworkWindowsPath.h"
#include <io.h>
#else
#include <unistd.h>
#endif

struct MaiCloudDriveCancel {
    std::atomic_bool requested{false};
    MaiDownloadCancel* download = mai_download_cancel_create();
    ~MaiCloudDriveCancel() { mai_download_cancel_destroy(download); }
};

namespace {

using json = nlohmann::json;
// Personal cloud policy is independent of Session attachments and temporary
// publications. Their existing limits must not grow with the cloud ceiling.
// The account service enforces the remaining quota. Only OSS geometry limits an object.
constexpr uint64_t kMaximumPartBytes = 5ull << 30;
constexpr uint64_t kMaxObjectBytes = 10000 * kMaximumPartBytes;
constexpr uint64_t kSessionMaxVideoBytes = 2'000'000'000;
constexpr uint64_t kSessionMaxImageBytes = 20'000'000;
constexpr uint64_t kMaxThumbnailBytes = 2'000'000;
constexpr uint64_t kPartBytes = 8 * 1024 * 1024;
// A fixed rule keeps every legacy checkpoint at 8 MiB. Match cloud-drive-service.js.
constexpr uint64_t uploadPartBytes(uint64_t bytes) {
    constexpr uint64_t unit = 1024 * 1024;
    return std::max(kPartBytes, ((bytes + 10000 * unit - 1) / (10000 * unit)) * unit);
}
constexpr size_t kMaxJsonBytes = 1024 * 1024;
constexpr size_t kMaxHeaderBytes = 16 * 1024;
constexpr size_t kMaxRequestBytes = 32 * 1024;

struct Response {
    std::string body;
    size_t headers = 0;
    bool tooLarge = false;
    bool progressCanceled = false;
    const MaiCloudDriveCancel* cancel = nullptr;
    MaiCloudDriveProgress progress = nullptr;
    void* progressContext = nullptr;
    uint64_t progressBase = 0;
    uint64_t progressTotal = 0;
    uint64_t partBytes = 0;
};

struct Part {
    uint32_t number = 0;
    uint64_t size = 0;
    std::string etag;
};

struct Checkpoint {
    std::string videoId;
    std::string uploadId;
    std::string fingerprint;
    std::string name;
    std::string contentType;
    std::string sourceId;
    std::string roomKey;
    std::string ownerLogin;
    std::string messageId;
    std::string partId;
    uint64_t expiresAt = 0;
    uint64_t size = 0;
    uint64_t partSize = 0;
    uint32_t partsTotal = 0;
    bool completed = false;
    std::string thumbnailUploadId;
    std::string thumbnailFingerprint;
    uint64_t thumbnailSize = 0;
    bool thumbnailCompleted = false;
};

// The optional JPEG is small enough to snapshot once. All signed thumbnail
// bytes then come from the same immutable contents used for its fingerprint,
// even if a host replaces its adjacent file while the original is uploading.
struct ThumbnailSnapshot {
    std::string path;
    std::string fingerprint;
    std::vector<unsigned char> bytes;
};

bool canceled(const MaiCloudDriveCancel* cancel) {
    return cancel && cancel->requested.load(std::memory_order_relaxed);
}

bool printable(const std::string& value) {
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c >= 0x20 && c != 0x7f;
    });
}

bool validToken(const char* token) {
    if (!token) return false;
    const size_t length = std::strlen(token);
    return length > 0 && length <= 8192 &&
        std::all_of(token, token + length, [](unsigned char c) {
            return c >= 0x21 && c <= 0x7e;
        });
}

bool validUuid(const std::string& text) {
    if (text.size() != 36) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

bool nextUtf8CodePoint(const std::string& value, size_t* offset, uint32_t* output) {
    if (*offset >= value.size()) return false;
    const auto first = static_cast<unsigned char>(value[(*offset)++]);
    if (first < 0x80) { *output = first; return true; }
    unsigned remaining = 0;
    uint32_t code = 0;
    uint32_t minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) {
        remaining = 1; code = first & 0x1f; minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
        remaining = 2; code = first & 0x0f; minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
        remaining = 3; code = first & 0x07; minimum = 0x10000;
    } else return false;
    if (remaining > value.size() - *offset) return false;
    while (remaining-- > 0) {
        const auto next = static_cast<unsigned char>(value[(*offset)++]);
        if ((next & 0xc0) != 0x80) return false;
        code = (code << 6) | (next & 0x3f);
    }
    if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        return false;
    *output = code;
    return true;
}

bool unicodeWhitespace(uint32_t code) {
    // Match ECMAScript String.trim() used by the account metadata service.
    return (code >= 0x09 && code <= 0x0d) || code == 0x20 || code == 0xa0 ||
        code == 0x1680 || (code >= 0x2000 && code <= 0x200a) || code == 0x2028 ||
        code == 0x2029 || code == 0x202f || code == 0x205f || code == 0x3000 ||
        code == 0xfeff;
}

bool validFolderName(const std::string& name) {
    if (name.empty() || name.size() > 240 || name == "." || name == ".." ||
        name.back() == '.' || name.find_first_of("<>:\"|?*/\\") != std::string::npos)
        return false;
    size_t offset = 0;
    uint32_t first = 0;
    uint32_t last = 0;
    while (offset < name.size()) {
        const bool atStart = offset == 0;
        uint32_t code = 0;
        if (!nextUtf8CodePoint(name, &offset, &code) || code < 0x20 ||
            (code >= 0x7f && code <= 0x9f) || code == 0x2028 || code == 0x2029)
            return false;
        if (atStart) first = code;
        last = code;
    }
    if (unicodeWhitespace(first) || unicodeWhitespace(last)) return false;
    // NFC normalization and its final byte limit remain authoritative on the
    // service; platform clients do not each carry a separate Unicode database.
    std::string stem = name.substr(0, name.find('.'));
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
        !(stem.size() == 4 && (stem.compare(0, 3, "com") == 0 ||
                              stem.compare(0, 3, "lpt") == 0) &&
          stem[3] >= '1' && stem[3] <= '9');
}

bool stringField(const json& value, const char* name, std::string* output) {
    if (!value.is_object() || !value.contains(name) || !value[name].is_string())
        return false;
    *output = value[name].get<std::string>();
    return true;
}

bool uintField(const json& value, const char* name, uint64_t min, uint64_t max,
               uint64_t* output) {
    if (!value.is_object() || !value.contains(name) ||
        !value[name].is_number_integer() ||
        (!value[name].is_number_unsigned() && value[name].get<int64_t>() < 0))
        return false;
    const uint64_t number = value[name].get<uint64_t>();
    if (number < min || number > max) return false;
    *output = number;
    return true;
}

bool validFolder(const json& value) {
    std::string id;
    std::string name;
    uint64_t timestamp = 0;
    constexpr uint64_t maxSafeJsonInteger = 9'007'199'254'740'991;
    if (!value.is_object() || !stringField(value, "id", &id) || !validUuid(id) ||
        !stringField(value, "name", &name) || !validFolderName(name) ||
        !uintField(value, "created_at", 1, maxSafeJsonInteger, &timestamp) ||
        !uintField(value, "updated_at", 1, maxSafeJsonInteger, &timestamp) ||
        !value.contains("parent_id")) return false;
    return value["parent_id"].is_null() ||
        (value["parent_id"].is_string() &&
         validUuid(value["parent_id"].get<std::string>()));
}

bool mediaInfo(const std::string& name, MaiCloudDriveMediaInfo* output,
               bool session = false) {
    if (!output || name.size() < 3 || name.size() > 240 || !printable(name) ||
        name.front() == ' ' || name.back() == ' ' ||
        name.find('/') != std::string::npos ||
        name.find('\\') != std::string::npos) return false;
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return char(std::tolower(c));
    });
    if (session) {
        if (name.find_first_of("<>:\"|?*") != std::string::npos ||
            name.back() == '.') return false;
        const std::string stem = lower.substr(0, lower.find('.'));
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
            (stem.size() == 4 && (stem.rfind("com", 0) == 0 ||
                                  stem.rfind("lpt", 0) == 0) &&
             stem.back() >= '1' && stem.back() <= '9')) return false;
    }
    struct Format {
        const char* extension;
        const char* contentType;
        const char* mediaType;
        uint64_t maxBytes;
    };
    // Preserve the M4V object suffix and content type. Do not change the Session attachment contract.
    if (!session && lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".m4v") == 0) {
        *output = {"video/x-m4v", "video", kMaxObjectBytes};
        return true;
    }
    static constexpr Format formats[] = {
        {".mp4", "video/mp4", "video", kMaxObjectBytes},
        {".mov", "video/quicktime", "video", kMaxObjectBytes},
        {".jpg", "image/jpeg", "image", kMaxObjectBytes},
        {".jpeg", "image/jpeg", "image", kMaxObjectBytes},
        {".png", "image/png", "image", kMaxObjectBytes},
        {".webp", "image/webp", "image", kMaxObjectBytes},
        {".heic", "image/heic", "image", kMaxObjectBytes},
    };
    for (const Format& format : formats) {
        const size_t length = std::strlen(format.extension);
        if (lower.size() > length &&
            lower.compare(lower.size() - length, length, format.extension) == 0) {
            const auto limit = session
                ? (std::strcmp(format.mediaType, "image") == 0
                    ? kSessionMaxImageBytes : kSessionMaxVideoBytes)
                : format.maxBytes;
            *output = {format.contentType, format.mediaType, limit};
            return true;
        }
    }
    if (session) {
        static constexpr Format extras[] = {
            {".gif", "image/gif", "image", kSessionMaxImageBytes},
            {".mp3", "audio/mpeg", "audio", kSessionMaxVideoBytes},
            {".m4a", "audio/mp4", "audio", kSessionMaxVideoBytes},
            {".aac", "audio/aac", "audio", kSessionMaxVideoBytes},
            {".wav", "audio/wav", "audio", kSessionMaxVideoBytes},
            {".flac", "audio/flac", "audio", kSessionMaxVideoBytes},
            {".ogg", "audio/ogg", "audio", kSessionMaxVideoBytes},
        };
        for (const Format& format : extras) {
            const size_t length = std::strlen(format.extension);
            if (lower.size() > length &&
                lower.compare(lower.size() - length, length, format.extension) == 0) {
                *output = {format.contentType, format.mediaType, format.maxBytes};
                return true;
            }
        }
        const size_t dot = lower.rfind('.');
        if (dot != std::string::npos && dot > 0 &&
            lower.size() - dot - 1 <= 12 &&
            std::all_of(lower.begin() + dot + 1, lower.end(),
                        [](unsigned char c) { return std::isalnum(c); })) {
            *output = {"application/octet-stream", "file", kSessionMaxVideoBytes};
            return true;
        }
    }
    return false;
}

bool validResponseMediaType(const json& response, const std::string& contentType) {
    const auto field = response.find("media_type");
    if (field == response.end()) return true; // Existing deployed video API.
    if (!field->is_string()) return false;
    const std::string actual = field->get<std::string>();
    return actual == (contentType.rfind("image/", 0) == 0 ? "image" :
        contentType.rfind("audio/", 0) == 0 ? "audio" :
        contentType.rfind("video/", 0) == 0 ? "video" : "file");
}

bool validHttpsUrl(const std::string& raw, bool queryRequired,
                   const char* hostSuffix) {
    if (raw.empty() || raw.size() > 16384 || !printable(raw)) return false;
    CURLU* parsed = curl_url();
    if (!parsed) return false;
    char* scheme = nullptr;
    char* host = nullptr;
    char* query = nullptr;
    char* fragment = nullptr;
    char* user = nullptr;
    char* password = nullptr;
    const bool valid = curl_url_set(parsed, CURLUPART_URL, raw.c_str(), 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        scheme && std::strcmp(scheme, "https") == 0 &&
        curl_url_get(parsed, CURLUPART_HOST, &host, 0) == CURLUE_OK && host && *host &&
        (queryRequired ? curl_url_get(parsed, CURLUPART_QUERY, &query, 0) == CURLUE_OK &&
                         query && *query
                       : curl_url_get(parsed, CURLUPART_QUERY, &query, 0) != CURLUE_OK) &&
        curl_url_get(parsed, CURLUPART_FRAGMENT, &fragment, 0) != CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_USER, &user, 0) != CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_PASSWORD, &password, 0) != CURLUE_OK;
    bool hostMatches = true;
    if (hostSuffix) {
        const std::string suffix(hostSuffix);
        std::string lower = host ? host : "";
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
            return char(std::tolower(c));
        });
        hostMatches = !suffix.empty() && suffix.size() <= 253 &&
            std::all_of(suffix.begin(), suffix.end(), [](unsigned char c) {
                return std::isalnum(c) || c == '-' || c == '.';
            }) &&
            (lower == suffix || (lower.size() > suffix.size() &&
                lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0 &&
                lower[lower.size() - suffix.size() - 1] == '.'));
    }
    curl_free(scheme);
    curl_free(host);
    curl_free(query);
    curl_free(fragment);
    curl_free(user);
    curl_free(password);
    curl_url_cleanup(parsed);
    return valid && hostMatches;
}

bool validBase(const char* raw, std::string* output) {
    if (!raw || std::strlen(raw) > 2048 || !validHttpsUrl(raw, false, nullptr) ||
        std::strstr(raw, "/../") || std::strstr(raw, "/./")) return false;
    *output = raw;
    while (output->size() > 8 && output->back() == '/') output->pop_back();
    return true;
}

bool validRoomID(const char* value) {
    if (!value) return false;
    const size_t length = std::strlen(value);
    return length > 0 && length <= 128 &&
        std::all_of(value, value + length, [](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == '-';
        });
}

bool sessionMode(const MaiCloudDriveOptions* options) {
    return options->session_id_utf8 != nullptr;
}

bool temporaryImage(const MaiCloudDriveOptions* options) {
    return options->temporary_session_image != 0;
}

uint64_t currentMilliseconds() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string apiRoot(const MaiCloudDriveOptions* options) {
    return sessionMode(options) ? "/v1/session-attachments" :
        "/v1/cloud-drive/videos";
}

std::string roomKey(const MaiCloudDriveOptions* options) {
    if (!sessionMode(options)) return {};
    return std::string(options->owner_device_slot_utf8) + ":" +
        options->session_id_utf8;
}

bool validOptions(const MaiCloudDriveOptions* options, bool accountRequired) {
    if (!options) return false;
    if (temporaryImage(options) && (!sessionMode(options) ||
        !validRoomID(options->message_id_utf8) || !validRoomID(options->part_id_utf8))) return false;
    if (!temporaryImage(options) && (options->message_id_utf8 || options->part_id_utf8)) return false;
    const bool hasRoom = options->owner_device_slot_utf8 ||
        options->owner_login_session_id_utf8 || options->session_id_utf8;
    if (hasRoom) {
        if (!options->owner_device_slot_utf8 ||
            !options->owner_login_session_id_utf8 ||
            !validRoomID(options->owner_login_session_id_utf8) ||
            !validRoomID(options->session_id_utf8)) return false;
        const std::string slot(options->owner_device_slot_utf8);
        if (slot != "ios_phone" && slot != "android_phone" &&
            slot != "tablet" && slot != "mac" && slot != "windows") return false;
    }
    return options && (!accountRequired || validToken(options->account_token_utf8)) &&
        !(options->ca_pem_length > 0 && !options->ca_pem) &&
        !(options->ca_pem_length > 0 && options->ca_path_utf8 &&
          *options->ca_path_utf8);
}

bool assignBody(MaiCloudDriveResult* result, const std::string& body) {
    if (body.empty()) return true;
    char* buffer = static_cast<char*>(std::malloc(body.size() + 1));
    if (!buffer) return false;
    std::memcpy(buffer, body.data(), body.size());
    buffer[body.size()] = '\0';
    result->response_json_utf8 = buffer;
    result->response_bytes = body.size();
    return true;
}

void resetResult(MaiCloudDriveResult* result) {
    *result = {MAI_CLOUD_DRIVE_INVALID_ARGUMENT, 0, 0, nullptr, 0};
}

bool initializeCurl(MaiCloudDriveResult* result) {
    static std::once_flag once;
    static CURLcode code = CURLE_FAILED_INIT;
    std::call_once(once, [] { code = curl_global_init(CURL_GLOBAL_DEFAULT); });
    if (code == CURLE_OK) return true;
    result->status = MAI_CLOUD_DRIVE_NETWORK_ERROR;
    result->curl_code = int(code);
    return false;
}



FILE* openFile(const char* path, const char* mode) {
    if (!path || !*path) return nullptr;
#ifdef _WIN32
    const std::wstring wide = maiNetworkWindowsPath(path);
    if (wide.empty()) return nullptr;
    std::wstring wideMode;
    for (const char* c = mode; *c; ++c) wideMode.push_back(wchar_t(*c));
    return _wfopen(wide.c_str(), wideMode.c_str());
#else
#ifdef __ANDROID__
    return fopen64(path, mode);
#else
    return std::fopen(path, mode);
#endif
#endif
}

bool seekFile(FILE* file, uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(file, __int64(offset), SEEK_SET) == 0;
#elif defined(__ANDROID__)
    return offset <= uint64_t(std::numeric_limits<off64_t>::max()) &&
        fseeko64(file, off64_t(offset), SEEK_SET) == 0;
#else
    return fseeko(file, off_t(offset), SEEK_SET) == 0;
#endif
}

bool fileSize(FILE* file, uint64_t* output) {
#ifdef _WIN32
    if (_fseeki64(file, 0, SEEK_END) != 0) return false;
    const auto length = _ftelli64(file);
#elif defined(__ANDROID__)
    if (fseeko64(file, 0, SEEK_END) != 0) return false;
    const auto length = ftello64(file);
#else
    if (fseeko(file, 0, SEEK_END) != 0) return false;
    const auto length = ftello(file);
#endif
    if (length < 0 || !seekFile(file, 0)) return false;
    *output = uint64_t(length);
    return true;
}

MaiCloudDriveStatus readSource(const MaiCloudDriveSource* source,
                               uint64_t offset, unsigned char* output,
                               size_t bytes) {
    const int status = source->read_at(source->context, offset, output, bytes);
    return status == 1 ? MAI_CLOUD_DRIVE_OK :
           status == -1 ? MAI_CLOUD_DRIVE_SOURCE_NOT_SEEKABLE :
                          MAI_CLOUD_DRIVE_FILE_ERROR;
}

MaiCloudDriveStatus digestSource(const MaiCloudDriveSource* source,
                                 const MaiCloudDriveCancel* cancel,
                                 std::string* output) {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                &EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    std::vector<unsigned char> chunk(1024 * 1024);
    uint64_t remaining = source->size_bytes;
    uint64_t offset = 0;
    while (remaining > 0) {
        if (canceled(cancel)) return MAI_CLOUD_DRIVE_CANCELED;
        const size_t count = size_t(std::min<uint64_t>(remaining, chunk.size()));
        const MaiCloudDriveStatus read = readSource(source, offset, chunk.data(), count);
        if (read != MAI_CLOUD_DRIVE_OK) return read;
        if (EVP_DigestUpdate(ctx.get(), chunk.data(), count) != 1)
            return MAI_CLOUD_DRIVE_FILE_ERROR;
        remaining -= count;
        offset += count;
    }
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int hashLength = 0;
    if (EVP_DigestFinal_ex(ctx.get(), hash, &hashLength) != 1 || hashLength != 32)
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    static constexpr char digits[] = "0123456789abcdef";
    output->resize(64);
    for (unsigned int i = 0; i < hashLength; ++i) {
        (*output)[2 * i] = digits[hash[i] >> 4];
        (*output)[2 * i + 1] = digits[hash[i] & 15];
    }
    return MAI_CLOUD_DRIVE_OK;
}

int readThumbnailAt(void* context, uint64_t offset, unsigned char* output,
                    size_t requested) {
    const auto& bytes = *static_cast<const std::vector<unsigned char>*>(context);
    if (offset > bytes.size() || requested > bytes.size() - size_t(offset)) return 0;
    std::memcpy(output, bytes.data() + size_t(offset), requested);
    return 1;
}

bool boundedThumbnailJpeg(const std::vector<unsigned char>& bytes) {
    if (bytes.size() < 4 || bytes[0] != 0xff || bytes[1] != 0xd8 ||
        bytes[bytes.size() - 2] != 0xff || bytes.back() != 0xd9) return false;
    size_t position = 2;
    bool frame = false;
    while (position + 1 < bytes.size()) {
        if (bytes[position++] != 0xff) return false;
        while (position < bytes.size() && bytes[position] == 0xff) ++position;
        if (position >= bytes.size()) return false;
        const unsigned marker = bytes[position++];
        if (marker == 0 || marker == 0xd8 || marker == 0xd9) return false;
        if (marker == 1 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (position + 2 > bytes.size()) return false;
        const size_t length = (size_t(bytes[position]) << 8) | bytes[position + 1];
        if (length < 2 || length > bytes.size() - position) return false;
        if (marker == 0xda) return frame;
        const bool startOfFrame = marker >= 0xc0 && marker <= 0xcf &&
            marker != 0xc4 && marker != 0xc8 && marker != 0xcc;
        if (startOfFrame) {
            if (frame || length < 11) return false;
            const unsigned height = (unsigned(bytes[position + 3]) << 8) | bytes[position + 4];
            const unsigned width = (unsigned(bytes[position + 5]) << 8) | bytes[position + 6];
            const unsigned components = bytes[position + 7];
            if (!width || width > 320 || !height || height > 320 ||
                components < 1 || components > 4 || length != 8 + 3 * components) return false;
            frame = true;
        }
        position += length;
    }
    return false;
}

MaiCloudDriveStatus prepareThumbnail(const MaiCloudDriveOptions* options,
                                     const MaiCloudDriveCancel* cancel,
                                     ThumbnailSnapshot* snapshot) {
    const char* path = options->cloud_drive_thumbnail_path_utf8;
    if (!path || !*path || std::strlen(path) > 4096) return MAI_CLOUD_DRIVE_FILE_ERROR;
#ifdef _WIN32
    const auto wide = maiNetworkWindowsPath(path);
    const bool absolute = wide.size() >= 3 &&
        (((wide[0] >= L'A' && wide[0] <= L'Z') || (wide[0] >= L'a' && wide[0] <= L'z')) &&
         wide[1] == L':' && (wide[2] == L'\\' || wide[2] == L'/'));
    if (!absolute && !(wide.size() >= 2 && wide[0] == L'\\' && wide[1] == L'\\'))
        return MAI_CLOUD_DRIVE_FILE_ERROR;
#else
    if (path[0] != '/') return MAI_CLOUD_DRIVE_FILE_ERROR;
#endif
    if (canceled(cancel)) return MAI_CLOUD_DRIVE_CANCELED;
    std::unique_ptr<FILE, decltype(&std::fclose)> file(openFile(path, "rb"), &std::fclose);
    uint64_t size = 0;
    if (!file || !fileSize(file.get(), &size) || !size || size > kMaxThumbnailBytes)
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    snapshot->bytes.resize(size_t(size));
    if (std::fread(snapshot->bytes.data(), 1, snapshot->bytes.size(), file.get()) != snapshot->bytes.size() ||
        std::fgetc(file.get()) != EOF || std::ferror(file.get()) || !boundedThumbnailJpeg(snapshot->bytes))
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    snapshot->path = path;
    MaiCloudDriveSource source{path, size, readThumbnailAt, &snapshot->bytes};
    return digestSource(&source, cancel, &snapshot->fingerprint);
}

int fileReadAt(void* context, uint64_t offset,
               unsigned char* output, size_t requested) {
    FILE* file = static_cast<FILE*>(context);
    if (!seekFile(file, offset)) return errno == ESPIPE ? -1 : 0;
    return std::fread(output, 1, requested, file) == requested ? 1 : 0;
}

// Keep small immutable parts in memory. Larger ranges are hashed in bounded
// chunks and read again for the signed PUT. OSS checks the signed Content-MD5.
struct UploadPart {
    const MaiCloudDriveSource* source;
    uint64_t start;
    uint64_t length;
    std::vector<unsigned char> snapshot;
    uint64_t size() const { return length; }
};

MaiCloudDriveStatus preparePart(UploadPart& part, const MaiCloudDriveCancel* cancel,
                               std::string* output) {
    if (!part.length || part.length > kMaximumPartBytes) return MAI_CLOUD_DRIVE_FILE_ERROR;
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_md5(), nullptr) != 1)
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    std::vector<unsigned char> chunk(size_t(std::min(part.length, kPartBytes)));
    for (uint64_t offset = 0; offset < part.length;) {
        if (canceled(cancel)) return MAI_CLOUD_DRIVE_CANCELED;
        const auto count = size_t(std::min<uint64_t>(chunk.size(), part.length - offset));
        auto status = readSource(part.source, part.start + offset, chunk.data(), count);
        if (status != MAI_CLOUD_DRIVE_OK) return status;
        if (EVP_DigestUpdate(ctx.get(), chunk.data(), count) != 1) return MAI_CLOUD_DRIVE_FILE_ERROR;
        offset += count;
    }
    if (part.length <= kPartBytes) part.snapshot = std::move(chunk);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (EVP_DigestFinal_ex(ctx.get(), digest, &length) != 1 || length != 16)
        return MAI_CLOUD_DRIVE_FILE_ERROR;
    unsigned char encoded[25]{};
    const int encodedLength = EVP_EncodeBlock(encoded, digest, int(length));
    if (encodedLength != 24) return MAI_CLOUD_DRIVE_FILE_ERROR;
    output->assign(reinterpret_cast<char*>(encoded), size_t(encodedLength));
    return MAI_CLOUD_DRIVE_OK;
}

bool writeCheckpoint(const char* path, const Checkpoint& value) {
    json body{{"version", 1}, {"video_id", value.videoId},
        {"upload_id", value.uploadId}, {"file_sha256", value.fingerprint},
        {"file_size", value.size}, {"source_id", value.sourceId},
        {"name", value.name}, {"room_key", value.roomKey},
        {"content_type", value.contentType}, {"part_size", value.partSize},
        {"parts_total", value.partsTotal}, {"completed", value.completed},
        {"owner_login_session_id", value.ownerLogin}, {"message_id", value.messageId},
        {"part_id", value.partId}, {"expires_at", value.expiresAt}};
    if (value.thumbnailSize) {
        body["thumbnail"] = {{"upload_id", value.thumbnailUploadId},
            {"size_bytes", value.thumbnailSize},
            {"file_sha256", value.thumbnailFingerprint},
            {"completed", value.thumbnailCompleted}};
    }
    const std::string serialized = body.dump();
    const std::string temp = std::string(path) + ".tmp";
    std::unique_ptr<FILE, decltype(&std::fclose)> file(openFile(temp.c_str(), "wb"),
                                                     &std::fclose);
    if (!file || std::fwrite(serialized.data(), 1, serialized.size(), file.get()) !=
                     serialized.size() || std::fflush(file.get()) != 0) return false;
#ifdef _WIN32
    if (_commit(_fileno(file.get())) != 0) return false;
#else
    if (fsync(fileno(file.get())) != 0) return false;
#endif
    file.reset();
#ifdef _WIN32
    const std::wstring source = maiNetworkWindowsPath(temp.c_str());
    const std::wstring target = maiNetworkWindowsPath(path);
    return !source.empty() && !target.empty() &&
        MoveFileExW(source.c_str(), target.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(temp.c_str(), path) == 0;
#endif
}

bool readCheckpoint(const char* path, Checkpoint* output, bool* exists) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(openFile(path, "rb"), &std::fclose);
    if (!file) {
        *exists = errno != ENOENT;
        return !*exists;
    }
    *exists = true;
    // Full publication binding accompanies a possibly long platform source ID.
    // Bound parsing while allowing the existing maximum-length source identity.
    char buffer[16 * 1024];
    const size_t count = std::fread(buffer, 1, sizeof(buffer), file.get());
    if (count == sizeof(buffer) || std::ferror(file.get())) return false;
    const json parsed = json::parse(std::string(buffer, count), nullptr, false);
    uint64_t version = 0;
    uint64_t partTotal = 0;
    if (!uintField(parsed, "version", 1, 1, &version) ||
        !stringField(parsed, "video_id", &output->videoId) ||
        !validUuid(output->videoId) ||
        !stringField(parsed, "upload_id", &output->uploadId) ||
        output->uploadId.empty() || output->uploadId.size() > 512 ||
        !stringField(parsed, "file_sha256", &output->fingerprint) ||
        output->fingerprint.size() != 64 ||
        !std::all_of(output->fingerprint.begin(), output->fingerprint.end(),
                     [](unsigned char c) {
                         return (c >= '0' && c <= '9') ||
                                (c >= 'a' && c <= 'f');
                     }) ||
        !stringField(parsed, "name", &output->name) ||
        !stringField(parsed, "source_id", &output->sourceId) ||
        output->sourceId.empty() || output->sourceId.size() > 4096 ||
        !stringField(parsed, "content_type", &output->contentType) ||
        !uintField(parsed, "file_size", 1, kMaxObjectBytes, &output->size) ||
        !uintField(parsed, "part_size", kPartBytes, kMaximumPartBytes, &output->partSize) ||
        !uintField(parsed, "parts_total", 1, 10000, &partTotal)) return false;
    const auto room = parsed.find("room_key");
    if (room != parsed.end() &&
        (!room->is_string() || room->get<std::string>().size() > 400)) return false;
    output->roomKey = room == parsed.end() ? "" : room->get<std::string>();
    if (parsed.contains("expires_at")) {
        if (!uintField(parsed, "expires_at", 0, 9'007'199'254'740'991, &output->expiresAt) ||
            !stringField(parsed, "owner_login_session_id", &output->ownerLogin) ||
            !stringField(parsed, "message_id", &output->messageId) ||
            !stringField(parsed, "part_id", &output->partId)) return false;
        if (output->expiresAt && (!validRoomID(output->ownerLogin.c_str()) ||
            !validRoomID(output->messageId.c_str()) || !validRoomID(output->partId.c_str()))) return false;
    }
    MaiCloudDriveMediaInfo info{};
    if (!mediaInfo(output->name, &info, !output->roomKey.empty()) ||
        output->contentType != info.content_type_utf8 ||
        output->size > info.max_size_bytes)
        return false;
    if (parsed.contains("thumbnail")) {
        const auto& thumbnail = parsed["thumbnail"];
        if (!output->roomKey.empty() || std::string(info.media_type_utf8) != "image" ||
            !thumbnail.is_object() ||
            !stringField(thumbnail, "upload_id", &output->thumbnailUploadId) ||
            output->thumbnailUploadId.empty() || output->thumbnailUploadId.size() > 512 ||
            !uintField(thumbnail, "size_bytes", 1, kMaxThumbnailBytes, &output->thumbnailSize) ||
            !stringField(thumbnail, "file_sha256", &output->thumbnailFingerprint) ||
            output->thumbnailFingerprint.size() != 64 ||
            !std::all_of(output->thumbnailFingerprint.begin(), output->thumbnailFingerprint.end(),
                [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }) ||
            !thumbnail.contains("completed") || !thumbnail["completed"].is_boolean()) return false;
        output->thumbnailCompleted = thumbnail["completed"].get<bool>();
    }
    output->partsTotal = uint32_t(partTotal);
    const auto completed = parsed.find("completed");
    if (completed != parsed.end()) {
        if (!completed->is_boolean()) return false;
        output->completed = completed->get<bool>();
    }
    return output->partSize == uploadPartBytes(output->size) &&
           output->partsTotal == (output->size + output->partSize - 1) / output->partSize;
}

bool removeCheckpoint(const char* path) {
#ifdef _WIN32
    const std::wstring wide = maiNetworkWindowsPath(path);
    if (wide.empty()) return false;
    return _wremove(wide.c_str()) == 0 || errno == ENOENT;
#else
    return std::remove(path) == 0 || errno == ENOENT;
#endif
}

size_t receiveBody(char* bytes, size_t size, size_t count, void* context) {
    auto* response = static_cast<Response*>(context);
    if (canceled(response->cancel)) return 0;
    if (size != 0 && count > SIZE_MAX / size) {
        response->tooLarge = true;
        return 0;
    }
    const size_t length = size * count;
    if (length > kMaxJsonBytes - response->body.size()) {
        response->tooLarge = true;
        return 0;
    }
    response->body.append(bytes, length);
    return length;
}

size_t receiveHeader(char*, size_t size, size_t count, void* context) {
    auto* response = static_cast<Response*>(context);
    if (size != 0 && count > SIZE_MAX / size) {
        response->tooLarge = true;
        return 0;
    }
    const size_t length = size * count;
    if (length > kMaxHeaderBytes - response->headers) {
        response->tooLarge = true;
        return 0;
    }
    response->headers += length;
    return length;
}

int onProgress(void* context, curl_off_t, curl_off_t,
               curl_off_t, curl_off_t uploaded) {
    auto* response = static_cast<Response*>(context);
    if (canceled(response->cancel)) return 1;
    if (response->progress) {
        const uint64_t now = response->progressBase +
            std::min(response->partBytes,
                     uint64_t(std::max<curl_off_t>(uploaded, 0)));
        if (response->progress(now, response->progressTotal,
                               response->progressContext) != 0) {
            response->progressCanceled = true;
            return 1;
        }
    }
    return 0;
}

struct PartReader {
    const UploadPart* part;
    uint64_t offset = 0;
};

size_t readUploadPart(char* output, size_t size, size_t count, void* context) {
    auto* input = static_cast<PartReader*>(context);
    if (size != 0 && count > SIZE_MAX / size) return CURL_READFUNC_ABORT;
    const auto& part = *input->part;
    const auto length = size_t(std::min<uint64_t>(size * count, part.length - input->offset));
    if (!length) return 0;
    if (!part.snapshot.empty()) std::memcpy(output, part.snapshot.data() + input->offset, length);
    else if (readSource(part.source, part.start + input->offset,
                        reinterpret_cast<unsigned char*>(output), length) != MAI_CLOUD_DRIVE_OK)
        return CURL_READFUNC_ABORT;
    input->offset += length;
    return length;
}

int seekUploadPart(void* context, curl_off_t offset, int origin) {
    auto* input = static_cast<PartReader*>(context);
    int64_t target = offset;
    if (origin == SEEK_CUR) target += int64_t(input->offset);
    else if (origin == SEEK_END) target += int64_t(input->part->length);
    else if (origin != SEEK_SET) return CURL_SEEKFUNC_FAIL;
    if (target < 0 || uint64_t(target) > input->part->length) return CURL_SEEKFUNC_FAIL;
    input->offset = uint64_t(target);
    return CURL_SEEKFUNC_OK;
}

bool configureProxy(CURL* curl, const MaiCloudDriveOptions* options,
                    const std::string& url, MaiCloudDriveResult* result,
                    std::string* proxy, std::string* user, std::string* password) {
    MaiDownloadProxy selected{options->proxy_url_utf8, options->proxy_username_utf8,
                              options->proxy_password_utf8};
    if (options->proxy_resolver &&
        options->proxy_resolver(url.c_str(), options->proxy_context, &selected) != 1) {
        result->status = MAI_CLOUD_DRIVE_NETWORK_ERROR;
        result->curl_code = CURLE_COULDNT_RESOLVE_PROXY;
        return false;
    }
    if (selected.url_utf8) {
        *proxy = selected.url_utf8;
        if (curl_easy_setopt(curl, CURLOPT_PROXY, proxy->c_str()) != CURLE_OK)
            return false;
        curl_easy_setopt(curl, CURLOPT_NOPROXY, proxy->empty() ? "*" : "");
    }
    if (selected.username_utf8) {
        *user = selected.username_utf8;
        if (curl_easy_setopt(curl, CURLOPT_PROXYUSERNAME, user->c_str()) != CURLE_OK)
            return false;
    }
    if (selected.password_utf8) {
        *password = selected.password_utf8;
        if (curl_easy_setopt(curl, CURLOPT_PROXYPASSWORD, password->c_str()) != CURLE_OK)
            return false;
    }
    return true;
}

void performHttp(const MaiCloudDriveOptions* options, const std::string& url,
                 const char* method, const std::string& body,
                 const char* contentMd5Header, const UploadPart* part,
                 const MaiCloudDriveCancel* cancel, MaiCloudDriveProgress progress,
                 void* progressContext, uint64_t progressBase, uint64_t progressTotal,
                 MaiCloudDriveResult* result, int defaultMetadataTimeoutMs = 30'000) {
    if (canceled(cancel)) {
        result->status = MAI_CLOUD_DRIVE_CANCELED;
        return;
    }
    if (!initializeCurl(result)) return;
    CURL* curl = curl_easy_init();
    if (!curl) {
        result->status = MAI_CLOUD_DRIVE_NETWORK_ERROR;
        result->curl_code = CURLE_FAILED_INIT;
        return;
    }
    Response response;
    response.cancel = cancel;
    response.progress = progress;
    response.progressContext = progressContext;
    response.progressBase = progressBase;
    response.progressTotal = progressTotal;
    response.partBytes = part ? part->size() : 0;
    PartReader reader{part};
    curl_slist* headers = nullptr;
    std::string proxy;
    std::string proxyUser;
    std::string proxyPassword;
    std::string authorization;
    std::string contentLength;
    std::string contentMd5;
    curl_blob caBlob{const_cast<char*>(options->ca_pem), options->ca_pem_length, CURL_BLOB_COPY};
    CURLcode setup = CURLE_OK;
    const auto set = [&](CURLoption key, auto value) {
        if (setup == CURLE_OK) setup = curl_easy_setopt(curl, key, value);
    };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_PROTOCOLS_STR, "https");
    set(CURLOPT_REDIR_PROTOCOLS_STR, "https");
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_MAXREDIRS, 0L);
    set(CURLOPT_NETRC, long(CURL_NETRC_IGNORED));
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_CONNECTTIMEOUT_MS,
        long(options->connect_timeout_ms > 0 ? options->connect_timeout_ms : 10'000));
    const long timeoutMs = options->transfer_timeout_ms > 0
        ? options->transfer_timeout_ms
        : part ? 600'000 : defaultMetadataTimeoutMs;
    set(CURLOPT_TIMEOUT_MS, timeoutMs);
    set(CURLOPT_LOW_SPEED_LIMIT, 1024L);
    // OSS CompleteMultipartUpload can be silent while it assembles the object.
    // Its total timeout, including an explicit caller override, must not be
    // cut short by the low-speed timer. Keep the 30-second stall limit for PUTs.
    set(CURLOPT_LOW_SPEED_TIME, part ? 30L
        : std::max(30L, timeoutMs / 1000 + (timeoutMs % 1000 != 0)));
    set(CURLOPT_ACCEPT_ENCODING, "identity");
    set(CURLOPT_WRITEFUNCTION, receiveBody);
    set(CURLOPT_WRITEDATA, &response);
    set(CURLOPT_HEADERFUNCTION, receiveHeader);
    set(CURLOPT_HEADERDATA, &response);
    set(CURLOPT_NOPROGRESS, 0L);
    set(CURLOPT_XFERINFOFUNCTION, onProgress);
    set(CURLOPT_XFERINFODATA, &response);
    if (options->ca_pem_length > 0) set(CURLOPT_CAINFO_BLOB, &caBlob);
    else if (options->ca_path_utf8 && *options->ca_path_utf8)
        set(CURLOPT_CAINFO, options->ca_path_utf8);
#ifdef _WIN32
    else set(CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
#endif
    // Select before sending any business request. A signed OSS part must not
    // inherit the account endpoint's DNS or proxy route.
    const bool routed = options->first_party_route_selector &&
        maiFirstPartyRoute::eligible(url, part == nullptr);
    int route = MAI_FIRST_PARTY_ROUTE_SYSTEM;
    if (setup == CURLE_OK && routed)
        route = options->first_party_route_selector(url.c_str(), options->ca_path_utf8,
                                                    options->first_party_route_context);
    if (setup == CURLE_OK && route != MAI_FIRST_PARTY_ROUTE_SYSTEM)
        setup = maiFirstPartyRoute::apply(curl, route);
    else if (setup == CURLE_OK &&
             !configureProxy(curl, options, url, result, &proxy, &proxyUser, &proxyPassword))
        setup = CURLE_COULDNT_RESOLVE_PROXY;
    if (part) {
        // Signed OSS URL: deliberately omit account Authorization and cookies.
        contentLength = "Content-Length: " + std::to_string(part->size());
        contentMd5 = std::string("Content-MD5: ") + contentMd5Header;
        headers = curl_slist_append(headers, contentLength.c_str());
        if (headers) headers = curl_slist_append(headers, contentMd5.c_str());
        if (headers) headers = curl_slist_append(headers, "Expect:");
        set(CURLOPT_UPLOAD, 1L);
        set(CURLOPT_READFUNCTION, readUploadPart);
        set(CURLOPT_READDATA, &reader);
        set(CURLOPT_SEEKFUNCTION, seekUploadPart);
        set(CURLOPT_SEEKDATA, &reader);
        set(CURLOPT_INFILESIZE_LARGE, curl_off_t(part->size()));
    } else {
        authorization = std::string("Authorization: Bearer ") + options->account_token_utf8;
        headers = curl_slist_append(headers, authorization.c_str());
        if (headers) headers = curl_slist_append(headers, "Accept: application/json");
        if (std::strcmp(method, "POST") == 0 || std::strcmp(method, "PATCH") == 0) {
            if (headers) headers = curl_slist_append(headers, "Content-Type: application/json");
            set(CURLOPT_POST, 1L);
            set(CURLOPT_POSTFIELDS, body.c_str());
            set(CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(body.size()));
            if (std::strcmp(method, "PATCH") == 0) set(CURLOPT_CUSTOMREQUEST, "PATCH");
        } else if (std::strcmp(method, "DELETE") == 0) {
            set(CURLOPT_CUSTOMREQUEST, "DELETE");
        } else {
            set(CURLOPT_HTTPGET, 1L);
        }
    }
    if (!headers && setup == CURLE_OK) setup = CURLE_OUT_OF_MEMORY;
    if (headers) set(CURLOPT_HTTPHEADER, headers);
    long httpStatus = 0;
    const auto routingStarted = std::chrono::steady_clock::now();
    MaiCurlNetworkRoute networkRoute;
    if (setup == CURLE_OK && route == MAI_FIRST_PARTY_ROUTE_SYSTEM)
        setup = static_cast<CURLcode>(networkRoute.prepare(curl, url, !proxy.empty(),
            options->connect_timeout_ms > 0 ? options->connect_timeout_ms : 10000,
            [&] { return canceled(cancel); }));
    if (setup == CURLE_OK) {
        const auto remaining = timeoutMs - std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - routingStarted).count();
        if (remaining <= 0) setup = CURLE_OPERATION_TIMEDOUT;
        else set(CURLOPT_TIMEOUT_MS, static_cast<long>(remaining));
    }
    CURLcode code = setup;
    if (setup == CURLE_OK && !canceled(cancel)) {
        code = curl_easy_perform(curl);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
        // The server may already have applied a write. Invalidate only for the
        // next operation; never replay this request after an ambiguous failure.
        if (routed && code != CURLE_OK && !canceled(cancel) &&
            options->first_party_route_invalidator)
            options->first_party_route_invalidator(options->first_party_route_context);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    result->curl_code = int(code);
    result->http_status = httpStatus;
    if (canceled(cancel) || response.progressCanceled ||
        (code == CURLE_ABORTED_BY_CALLBACK && !response.tooLarge)) {
        result->status = MAI_CLOUD_DRIVE_CANCELED;
        return;
    }
    if (response.tooLarge) {
        result->status = MAI_CLOUD_DRIVE_RESPONSE_TOO_LARGE;
        return;
    }
    if (!assignBody(result, response.body)) {
        result->status = MAI_CLOUD_DRIVE_NETWORK_ERROR;
        result->curl_code = CURLE_OUT_OF_MEMORY;
        return;
    }
    if (code != CURLE_OK) {
        result->status = MAI_CLOUD_DRIVE_NETWORK_ERROR;
        return;
    }
    result->status = httpStatus >= 200 && httpStatus < 300
        ? MAI_CLOUD_DRIVE_OK : MAI_CLOUD_DRIVE_HTTP_ERROR;
}

void requestInternal(const MaiCloudDriveOptions* options, const std::string& base,
                     const std::string& route, const char* method,
                     const json& body, const MaiCloudDriveCancel* cancel,
                     MaiCloudDriveResult* result,
                     int defaultMetadataTimeoutMs = 30'000) {
    resetResult(result);
    const bool hasBody = std::strcmp(method, "POST") == 0 || std::strcmp(method, "PATCH") == 0;
    const std::string encoded = hasBody ? body.dump() : "";
    if (encoded.size() > kMaxRequestBytes) return;
    performHttp(options, base + route, method, encoded, nullptr, nullptr,
                cancel, nullptr, nullptr, 0, 0, result,
                defaultMetadataTimeoutMs);
    if (result->status == MAI_CLOUD_DRIVE_OK) {
        const json parsed = json::parse(result->response_json_utf8
            ? std::string(result->response_json_utf8, result->response_bytes) : "",
            nullptr, false);
        if (!parsed.is_object()) result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    }
}

void moveResult(MaiCloudDriveResult* destination, MaiCloudDriveResult* source) {
    *destination = *source;
    resetResult(source);
}

bool parseInitial(const json& response, uint64_t fileBytes,
                  const std::string& name, const std::string& contentType,
                  const std::string& fingerprint, Checkpoint* output) {
    uint64_t partSize = 0;
    uint64_t partCount = 0;
    std::string expiry;
    if (!stringField(response, "video_id", &output->videoId) ||
        !validUuid(output->videoId) ||
        !validResponseMediaType(response, contentType) ||
        !stringField(response, "upload_id", &output->uploadId) ||
        output->uploadId.empty() || output->uploadId.size() > 512 ||
        !uintField(response, "part_size", kPartBytes, kMaximumPartBytes, &partSize) ||
        !uintField(response, "parts_total", 1, 10000, &partCount) ||
        !stringField(response, "upload_expires_at", &expiry) || expiry.empty() ||
        partSize != uploadPartBytes(fileBytes) || partCount != (fileBytes + partSize - 1) / partSize) return false;
    output->size = fileBytes;
    output->partSize = partSize;
    output->partsTotal = uint32_t(partCount);
    output->name = name;
    output->contentType = contentType;
    output->fingerprint = fingerprint;
    return true;
}

uint64_t expectedPartBytes(const Checkpoint& checkpoint, uint32_t number) {
    if (number < 1 || number > checkpoint.partsTotal) return 0;
    return std::min<uint64_t>(checkpoint.partSize,
        checkpoint.size - uint64_t(number - 1) * checkpoint.partSize);
}

bool parseParts(const json& response, const Checkpoint& checkpoint,
                std::vector<Part>* parts, bool* alreadyReady) {
    std::string videoId;
    std::string status;
    if (!stringField(response, "video_id", &videoId) ||
        videoId != checkpoint.videoId ||
        !stringField(response, "status", &status)) return false;
    // A completion request may have reached OSS while its response was lost.
    // Reissuing the idempotent complete call settles either state.
    *alreadyReady = status == "ready" || status == "completing";
    if (*alreadyReady) return true;
    uint64_t partSize = 0;
    uint64_t partCount = 0;
    if (status != "uploading" ||
        !uintField(response, "part_size", kPartBytes, kMaximumPartBytes, &partSize) ||
        !uintField(response, "parts_total", 1, 10000, &partCount) ||
        partSize != checkpoint.partSize || partCount != checkpoint.partsTotal ||
        !response.contains("parts") || !response["parts"].is_array() ||
        response["parts"].size() > checkpoint.partsTotal) return false;
    parts->clear();
    std::vector<bool> seen(checkpoint.partsTotal + 1, false);
    for (const json& entry : response["parts"]) {
        uint64_t number = 0;
        uint64_t bytes = 0;
        std::string etag;
        if (!uintField(entry, "part_number", 1, checkpoint.partsTotal, &number) ||
            !uintField(entry, "size_bytes", 1, checkpoint.partSize, &bytes) ||
            !stringField(entry, "etag", &etag) || etag.empty() ||
            etag.size() > 512 || seen[size_t(number)] ||
            bytes != expectedPartBytes(checkpoint, uint32_t(number))) return false;
        seen[size_t(number)] = true;
        parts->push_back({uint32_t(number), bytes, std::move(etag)});
    }
    return true;
}

bool parsePartSign(const json& response, const MaiCloudDriveOptions* options,
                   uint32_t number, uint64_t bytes, const std::string& md5,
                   std::string* url) {
    uint64_t signedNumber = 0;
    uint64_t signedBytes = 0;
    uint64_t expires = 0;
    std::string lengthHeader;
    std::string md5Header;
    if (!uintField(response, "part_number", number, number, &signedNumber) ||
        !uintField(response, "part_size_bytes", bytes, bytes, &signedBytes) ||
        !uintField(response, "expires_in", 1, 3600, &expires) ||
        !stringField(response, "upload_url", url) ||
        !validHttpsUrl(*url, true, options->signed_upload_host_suffix_utf8
                                      ? options->signed_upload_host_suffix_utf8
                                      : "aliyuncs.com") ||
        !response.contains("upload_headers") ||
        !stringField(response["upload_headers"], "Content-Length", &lengthHeader) ||
        !stringField(response["upload_headers"], "Content-MD5", &md5Header) ||
        lengthHeader != std::to_string(bytes) || md5Header != md5) return false;
    return true;
}

bool parseCompletion(const json& response, const Checkpoint& checkpoint) {
    std::string id;
    std::string status;
    std::string name;
    std::string contentType;
    uint64_t bytes = 0;
    if (checkpoint.expiresAt) {
        const json expected{{"attachment_id", checkpoint.videoId}, {"room_key", checkpoint.roomKey},
            {"retention", "temporary"}, {"expires_at", checkpoint.expiresAt},
            {"owner_login_session_id", checkpoint.ownerLogin}, {"message_id", checkpoint.messageId},
            {"part_id", checkpoint.partId}};
        for (auto field = expected.begin(); field != expected.end(); ++field)
            if (!response.contains(field.key()) || response[field.key()] != field.value()) return false;
    }
    return stringField(response, "video_id", &id) && id == checkpoint.videoId &&
        stringField(response, "status", &status) && status == "ready" &&
        validResponseMediaType(response, checkpoint.contentType) &&
        stringField(response, "name", &name) && name == checkpoint.name &&
        stringField(response, "content_type", &contentType) &&
        contentType == checkpoint.contentType &&
        uintField(response, "size_bytes", checkpoint.size, checkpoint.size, &bytes);
}

json parseResponse(const MaiCloudDriveResult& result) {
    return json::parse(result.response_json_utf8
        ? std::string(result.response_json_utf8, result.response_bytes) : "",
        nullptr, false);
}

bool pausedWait(const MaiCloudDriveCancel* cancel, unsigned milliseconds) {
    for (unsigned elapsed = 0; elapsed < milliseconds; elapsed += 50) {
        if (canceled(cancel)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !canceled(cancel);
}

struct MonotonicProgress {
    MaiCloudDriveProgress callback = nullptr;
    void* context = nullptr;
    uint64_t highWater = 0;
};

int onMonotonicProgress(uint64_t uploaded, uint64_t total, void* context) {
    auto* progress = static_cast<MonotonicProgress*>(context);
    progress->highWater = std::max(progress->highWater, uploaded);
    return progress->callback(progress->highWater, total, progress->context);
}

void uploadPart(const MaiCloudDriveOptions* options, const std::string& base,
                const MaiCloudDriveSource* source,
                const Checkpoint& checkpoint, uint32_t number,
                uint64_t confirmedBytes, const MaiCloudDriveCancel* cancel,
                MaiCloudDriveProgress progress, void* progressContext,
                MaiCloudDriveResult* result, bool thumbnail = false) {
    resetResult(result);
    const uint64_t bytes = expectedPartBytes(checkpoint, number);
    UploadPart contents{source, uint64_t(number - 1) * checkpoint.partSize, bytes, {}};
    std::string md5;
    result->status = preparePart(contents, cancel, &md5);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    const std::string route = apiRoot(options) + "/uploads/" +
        checkpoint.videoId + (thumbnail ? "/thumbnail" : "") +
        "/parts/" + std::to_string(number) + "/sign";
    MonotonicProgress monotonic{progress, progressContext, confirmedBytes};
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        if (canceled(cancel)) {
            result->status = MAI_CLOUD_DRIVE_CANCELED;
            return;
        }
        MaiCloudDriveResult signedResult{};
        requestInternal(options, base, route, "POST",
                        json{{"content_md5_base64", md5}}, cancel, &signedResult);
        if (signedResult.status != MAI_CLOUD_DRIVE_OK) {
            moveResult(result, &signedResult);
        } else {
            std::string url;
            if (!parsePartSign(parseResponse(signedResult), options,
                               number, bytes, md5, &url)) {
                result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
                mai_cloud_drive_result_free(&signedResult);
                return;
            }
            mai_cloud_drive_result_free(&signedResult);
            performHttp(options, url, "PUT", "", md5.c_str(), &contents,
                        cancel, progress ? onMonotonicProgress : nullptr,
                        progress ? &monotonic : nullptr,
                        confirmedBytes, checkpoint.size, result);
        }
        if (result->status == MAI_CLOUD_DRIVE_OK ||
            result->status == MAI_CLOUD_DRIVE_CANCELED) return;
        const bool retry = result->status == MAI_CLOUD_DRIVE_NETWORK_ERROR ||
            (result->status == MAI_CLOUD_DRIVE_HTTP_ERROR &&
             (result->http_status == 403 || result->http_status == 408 ||
              result->http_status == 429 || result->http_status >= 500));
        if (!retry || attempt == 2) return;
        mai_cloud_drive_result_free(result);
        if (!pausedWait(cancel, 250U * (attempt + 1))) {
            result->status = MAI_CLOUD_DRIVE_CANCELED;
            return;
        }
    }
}

void createSession(const MaiCloudDriveOptions* options, const std::string& base,
                   const char* checkpointPath, uint64_t bytes,
                   const char* sourceId,
                   const std::string& name, const std::string& contentType,
                   const std::string& fingerprint, const ThumbnailSnapshot& thumbnail,
                   const MaiCloudDriveCancel* cancel, Checkpoint* checkpoint,
                   MaiCloudDriveResult* result) {
    MaiCloudDriveResult initial{};
    json request{{"name", name}, {"size_bytes", bytes},
                 {"content_type", contentType}};
    if (!thumbnail.bytes.empty()) request["thumbnail_size_bytes"] = thumbnail.bytes.size();
    if (sessionMode(options)) {
        request["owner_slot"] = options->owner_device_slot_utf8;
        request["owner_login_session_id"] = options->owner_login_session_id_utf8;
        request["session_id"] = options->session_id_utf8;
    }
    if (temporaryImage(options)) {
        request["purpose"] = "temporary_session_image";
        request["message_id"] = options->message_id_utf8;
        request["part_id"] = options->part_id_utf8;
    }
    requestInternal(options, base, apiRoot(options) + "/uploads", "POST",
        request, cancel, &initial);
    // A quota rejection precedes any reservation. If only the optional
    // preview would overflow, retry once without it. Never repeat an unknown
    // or timed-out initialization, or change an existing checkpoint.
    if (!thumbnail.bytes.empty() && !sessionMode(options) &&
        initial.status == MAI_CLOUD_DRIVE_HTTP_ERROR && initial.http_status == 413) {
        const auto body = parseResponse(initial);
        if (body.is_object() && body.contains("quota") && body["quota"].is_object()) {
            const auto& quota = body["quota"];
            uint64_t used = 0, reserved = 0, total = 0;
            constexpr uint64_t safeInteger = 9'007'199'254'740'991;
            if (uintField(quota, "limit_bytes", 1, safeInteger, &total) &&
                uintField(quota, "used_bytes", 0, total, &used) &&
                uintField(quota, "reserved_bytes", 0, total - used, &reserved) &&
                bytes <= total - used - reserved) {
                mai_cloud_drive_result_free(&initial);
                createSession(options, base, checkpointPath, bytes, sourceId, name, contentType,
                              fingerprint, ThumbnailSnapshot{}, cancel, checkpoint, result);
                return;
            }
        }
    }
    if (initial.status != MAI_CLOUD_DRIVE_OK) {
        moveResult(result, &initial);
        return;
    }
    const json response = parseResponse(initial);
    std::string returnedRoom;
    Checkpoint initialized;
    if (!parseInitial(response, bytes, name, contentType,
                      fingerprint, &initialized) ||
        (sessionMode(options) &&
         (!stringField(response, "room_key", &returnedRoom) ||
          returnedRoom != roomKey(options)))) {
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        mai_cloud_drive_result_free(&initial);
        return;
    }
    *checkpoint = std::move(initialized);
    // Once the main identity and geometry are validated, any rejected companion
    // response must release that newly created reservation, requested or not.
    const auto abortUnboundSession = [&] {
        MaiCloudDriveResult aborted{};
        requestInternal(options, base, apiRoot(options) + "/uploads/" + checkpoint->videoId,
                        "DELETE", json::object(), nullptr, &aborted);
        mai_cloud_drive_result_free(&aborted);
    };
    if (!thumbnail.bytes.empty()) {
        const auto entry = response.find("thumbnail");
        uint64_t size = 0, partSize = 0, total = 0;
        std::string uploadId;
        if (entry == response.end() || !entry->is_object() ||
            !stringField(*entry, "upload_id", &uploadId) || uploadId.empty() || uploadId.size() > 512 ||
            !uintField(*entry, "size_bytes", thumbnail.bytes.size(), thumbnail.bytes.size(), &size) ||
            !uintField(*entry, "part_size", kPartBytes, kPartBytes, &partSize) ||
            !uintField(*entry, "parts_total", 1, 1, &total)) {
            // The main identity is valid and newly created, but this server did
            // not bind the requested companion. Abort instead of leaving an
            // unresumable reservation or publishing a broken large-image card.
            abortUnboundSession();
            mai_cloud_drive_result_free(&initial);
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
            return;
        }
        checkpoint->thumbnailUploadId = std::move(uploadId);
        checkpoint->thumbnailSize = size;
        checkpoint->thumbnailFingerprint = thumbnail.fingerprint;
    } else if (response.contains("thumbnail")) {
        abortUnboundSession();
        mai_cloud_drive_result_free(&initial);
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        return;
    }
    checkpoint->sourceId = sourceId;
    checkpoint->roomKey = roomKey(options);
    if (temporaryImage(options)) {
        uint64_t expiry = 0;
        const json expected{{"attachment_id", checkpoint->videoId}, {"retention", "temporary"},
            {"owner_login_session_id", options->owner_login_session_id_utf8},
            {"message_id", options->message_id_utf8}, {"part_id", options->part_id_utf8}};
        bool matches = uintField(response, "expires_at", 1, 9'007'199'254'740'991, &expiry);
        for (auto field = expected.begin(); field != expected.end(); ++field)
            matches = matches && response.contains(field.key()) && response[field.key()] == field.value();
        if (!matches || expiry <= currentMilliseconds()) {
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
            mai_cloud_drive_result_free(&initial);
            return;
        }
        checkpoint->expiresAt = expiry;
        checkpoint->ownerLogin = options->owner_login_session_id_utf8;
        checkpoint->messageId = options->message_id_utf8;
        checkpoint->partId = options->part_id_utf8;
    }
    mai_cloud_drive_result_free(&initial);
    if (writeCheckpoint(checkpointPath, *checkpoint)) {
        result->status = MAI_CLOUD_DRIVE_OK;
        return;
    }
    // A session without a durable checkpoint cannot be resumed. Release its
    // reservation; expiry cleanup remains a fallback if this request fails.
    MaiCloudDriveResult aborted{};
    requestInternal(options, base,
        apiRoot(options) + "/uploads/" + checkpoint->videoId,
        "DELETE", json::object(), cancel, &aborted);
    mai_cloud_drive_result_free(&aborted);
    result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
}

bool listParts(const MaiCloudDriveOptions* options, const std::string& base,
               const Checkpoint& checkpoint, const MaiCloudDriveCancel* cancel,
               std::vector<Part>* parts, bool* ready,
               MaiCloudDriveResult* result, bool thumbnail = false) {
    MaiCloudDriveResult listed{};
    requestInternal(options, base,
        apiRoot(options) + "/uploads/" + checkpoint.videoId +
            (thumbnail ? "/thumbnail/parts" : "/parts"),
        "GET", json::object(), cancel, &listed);
    if (listed.status != MAI_CLOUD_DRIVE_OK) {
        moveResult(result, &listed);
        return false;
    }
    if (!parseParts(parseResponse(listed), checkpoint, parts, ready)) {
        result->status = MAI_CLOUD_DRIVE_PART_MISMATCH;
        mai_cloud_drive_result_free(&listed);
        return false;
    }
    mai_cloud_drive_result_free(&listed);
    return true;
}

bool completeUpload(const MaiCloudDriveOptions* options, const std::string& base,
                    const Checkpoint& checkpoint, const char* checkpointPath,
                    const MaiCloudDriveCancel* cancel, MaiCloudDriveResult* result) {
    MaiCloudDriveResult completed{};
    requestInternal(options, base,
        apiRoot(options) + "/uploads/" + checkpoint.videoId + "/complete",
        "POST", json::object(), cancel, &completed, 200'000);
    if (completed.status != MAI_CLOUD_DRIVE_OK) {
        moveResult(result, &completed);
        return false;
    }
    if (!parseCompletion(parseResponse(completed), checkpoint)) {
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        mai_cloud_drive_result_free(&completed);
        return false;
    }
    moveResult(result, &completed);
    if (options->retain_completed_checkpoint) {
        Checkpoint receipt = checkpoint;
        receipt.completed = true;
        // A ready original is acknowledged only after the service verified its
        // declared companion, even when the earlier companion reply was lost.
        if (receipt.thumbnailSize) receipt.thumbnailCompleted = true;
        if (!writeCheckpoint(checkpointPath, receipt))
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
    } else if (!removeCheckpoint(checkpointPath))
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
    return true;
}

bool ensureThumbnail(const MaiCloudDriveOptions* options, const std::string& base,
                     Checkpoint* checkpoint, const char* checkpointPath,
                     ThumbnailSnapshot* snapshot, const MaiCloudDriveCancel* cancel,
                     MaiCloudDriveResult* result) {
    if (!checkpoint->thumbnailSize) return true;
    Checkpoint resource;
    resource.videoId = checkpoint->videoId;
    resource.uploadId = checkpoint->thumbnailUploadId;
    resource.contentType = "image/jpeg";
    resource.size = checkpoint->thumbnailSize;
    resource.partSize = kPartBytes;
    resource.partsTotal = 1;
    std::vector<Part> parts;
    bool ready = false;
    if (!listParts(options, base, resource, cancel, &parts, &ready, result, true)) return false;
    if (!ready) {
        if (snapshot->bytes.empty()) {
            result->status = prepareThumbnail(options, cancel, snapshot);
            if (result->status != MAI_CLOUD_DRIVE_OK) return false;
        }
        if (snapshot->bytes.size() != resource.size ||
            snapshot->fingerprint != checkpoint->thumbnailFingerprint) {
            result->status = MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH;
            return false;
        }
        if (parts.empty()) {
            MaiCloudDriveSource source{snapshot->path.c_str(), resource.size,
                                      readThumbnailAt, &snapshot->bytes};
            uploadPart(options, base, &source, resource, 1, 0, cancel,
                       nullptr, nullptr, result, true);
            if (result->status != MAI_CLOUD_DRIVE_OK) return false;
            mai_cloud_drive_result_free(result);
        }
    }
    MaiCloudDriveResult completed{};
    requestInternal(options, base, apiRoot(options) + "/uploads/" +
        checkpoint->videoId + "/thumbnail/complete", "POST", json::object(),
        cancel, &completed, 200'000);
    if (completed.status != MAI_CLOUD_DRIVE_OK) {
        moveResult(result, &completed);
        return false;
    }
    const json response = parseResponse(completed);
    std::string id, status, type, media;
    uint64_t size = 0;
    const bool valid = stringField(response, "video_id", &id) && id == checkpoint->videoId &&
        stringField(response, "status", &status) && status == "ready" &&
        stringField(response, "content_type", &type) && type == "image/jpeg" &&
        stringField(response, "media_type", &media) && media == "image" &&
        uintField(response, "size_bytes", resource.size, resource.size, &size);
    mai_cloud_drive_result_free(&completed);
    if (!valid) {
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        return false;
    }
    checkpoint->thumbnailCompleted = true;
    if (!writeCheckpoint(checkpointPath, *checkpoint)) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return false;
    }
    result->status = MAI_CLOUD_DRIVE_OK;
    return true;
}

// Search consumes ordinary owner-only listing pages, never media or read links.
// Source cursors are preserved at page boundaries so filters cannot skip a
// partially consumed page. A batch can contain 50..99 matches at its last page.
std::string foldSearchText(std::string value) {
    for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}

bool validListCursor(const std::string& cursor) {
    return !cursor.empty() && cursor.size() <= 256 &&
        std::all_of(cursor.begin(), cursor.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-';
        });
}

json cloudFolderPath(const json& folderId, const std::map<std::string, json>& folders) {
    json current = folderId;
    std::vector<std::string> names;
    std::set<std::string> visited;
    while (!current.is_null()) {
        if (!current.is_string() || names.size() >= 64) return nullptr;
        const std::string id = current.get<std::string>();
        const auto found = folders.find(id);
        if (found == folders.end() || !visited.insert(id).second) return nullptr;
        names.push_back(found->second["name"].get<std::string>());
        current = found->second["parent_id"];
    }
    std::string path;
    for (auto it = names.rbegin(); it != names.rend(); ++it) {
        path += "/" + *it;
        if (path.size() > 4096) return nullptr;
    }
    return path.empty() ? "/" : path;
}

void searchMedia(const MaiCloudDriveOptions* options, const json& input,
                 const MaiCloudDriveCancel* cancel, MaiCloudDriveResult* result) {
    std::string query, type, cursor, folder;
    if (sessionMode(options) || !stringField(input, "query", &query) || query.empty() ||
        query.size() > 240 || !printable(query) ||
        std::all_of(query.begin(), query.end(), [](unsigned char c) { return c == ' '; })) return;
    for (auto it = input.begin(); it != input.end(); ++it) {
        if (it.key() != "query" && it.key() != "media_type" && it.key() != "folder_id" &&
            it.key() != "before" && it.key() != "exact_name") return;
    }
    if (input.contains("media_type") && (!stringField(input, "media_type", &type) ||
        (type != "image" && type != "video"))) return;
    if (input.contains("before") && (!stringField(input, "before", &cursor) || !validListCursor(cursor))) return;
    if (input.contains("folder_id") && (!stringField(input, "folder_id", &folder) ||
        (!folder.empty() && !validUuid(folder)))) return;
    if (input.contains("exact_name") && !input["exact_name"].is_boolean()) return;
    if (canceled(cancel)) { result->status = MAI_CLOUD_DRIVE_CANCELED; return; }
    const bool exact = input.value("exact_name", false);
    const std::string needle = foldSearchText(query);
    mai_cloud_drive_request(options, MAI_CLOUD_DRIVE_LIST_FOLDERS, "{}", cancel, result);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    const json tree = parseResponse(*result);
    mai_cloud_drive_result_free(result);
    std::map<std::string, json> folders;
    for (const json& entry : tree["folders"]) {
        if (!folders.emplace(entry["id"].get<std::string>(), entry).second) {
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE; return;
        }
    }
    if (!folder.empty() && !folders.count(folder)) {
        result->status = MAI_CLOUD_DRIVE_HTTP_ERROR; result->http_status = 404; return;
    }
    json matches = json::array();
    size_t scanned = 0;
    std::set<std::string> seenCursors{cursor};
    std::set<std::string> seenMedia;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    for (int page = 0; page < 20; ++page) {
        if (canceled(cancel)) { result->status = MAI_CLOUD_DRIVE_CANCELED; return; }
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (page && remaining <= 0) break;
        json arguments = json::object();
        if (!cursor.empty()) arguments["before"] = cursor;
        if (input.contains("folder_id")) arguments["folder_id"] = folder;
        const std::string payload = arguments.dump();
        MaiCloudDriveOptions bounded = *options;
        bounded.transfer_timeout_ms = int(std::min<int64_t>(std::max<int64_t>(1, remaining),
            options->transfer_timeout_ms > 0 ? options->transfer_timeout_ms : 30000));
        bounded.connect_timeout_ms = std::min(bounded.transfer_timeout_ms,
            options->connect_timeout_ms > 0 ? options->connect_timeout_ms : 10000);
        mai_cloud_drive_request(&bounded, MAI_CLOUD_DRIVE_LIST_MEDIA, payload.c_str(), cancel, result);
        if (result->status != MAI_CLOUD_DRIVE_OK) return;
        const json response = parseResponse(*result);
        mai_cloud_drive_result_free(result);
        const json& media = response["videos"];
        const json& next = response["next_cursor"];
        if (media.size() > 50 || (!next.is_null() &&
            (!next.is_string() || !validListCursor(next.get<std::string>()) ||
             !seenCursors.insert(next.get<std::string>()).second))) {
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE; return;
        }
        scanned += media.size();
        for (const json& entry : media) {
            std::string id, name, contentType;
            uint64_t size = 0, created = 0;
            MaiCloudDriveMediaInfo info{};
            if (!stringField(entry, "id", &id) || !validUuid(id) ||
                !stringField(entry, "name", &name) || !mediaInfo(name, &info) ||
                !stringField(entry, "content_type", &contentType) || contentType != info.content_type_utf8 ||
                !uintField(entry, "size_bytes", 1, info.max_size_bytes, &size) ||
                !uintField(entry, "created_at", 1, 9'007'199'254'740'991, &created) ||
                !entry.contains("folder_id") || !(entry["folder_id"].is_null() ||
                    (entry["folder_id"].is_string() && validUuid(entry["folder_id"].get<std::string>()))) ||
                (entry.contains("media_type") && entry["media_type"] != info.media_type_utf8) ||
                (input.contains("folder_id") && (folder.empty() ? !entry["folder_id"].is_null() :
                     entry["folder_id"] != folder))) {
                result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE; return;
            }
            const std::string folded = foldSearchText(name);
            if ((exact ? folded != needle : folded.find(needle) == std::string::npos) ||
                (!type.empty() && type != info.media_type_utf8) || !seenMedia.insert(id).second) continue;
            const json folderPath = cloudFolderPath(entry["folder_id"], folders);
            json path = nullptr;
            if (folderPath.is_string()) {
                const std::string prefix = folderPath.get<std::string>();
                const std::string full = prefix + (prefix == "/" ? "" : "/") + name;
                if (full.size() <= 4096) path = full;
            }
            // Only public metadata is copied; arbitrary response fields and
            // internal object keys/URLs cannot leak into a model result.
            matches.push_back({{"media_id", id}, {"name", name}, {"folder_id", entry["folder_id"]},
                {"folder_path", folderPath}, {"cloud_path", path}, {"size_bytes", size},
                {"content_type", contentType}, {"media_type", info.media_type_utf8}, {"created_at", created}});
        }
        cursor = next.is_null() ? "" : next.get<std::string>();
        if (cursor.empty() || matches.size() >= 50) break;
    }
    if (canceled(cancel)) { result->status = MAI_CLOUD_DRIVE_CANCELED; return; }
    const std::string body = json{{"matches", matches}, {"query", query}, {"scanned_count", scanned},
        {"has_more", !cursor.empty()}, {"search_complete", cursor.empty()},
        {"next_cursor", cursor.empty() ? json(nullptr) : json(cursor)}}.dump();
    if (body.size() > kMaxJsonBytes) { result->status = MAI_CLOUD_DRIVE_RESPONSE_TOO_LARGE; return; }
    result->status = assignBody(result, body) ? MAI_CLOUD_DRIVE_OK : MAI_CLOUD_DRIVE_FILE_ERROR;
    result->http_status = 200;
}

}  // namespace

extern "C" int mai_cloud_drive_media_info(const char* displayName,
                                           MaiCloudDriveMediaInfo* output) {
    if (!displayName || !output || std::strlen(displayName) > 240) return 0;
    *output = {};
    return mediaInfo(displayName, output) ? 1 : 0;
}

extern "C" int mai_cloud_drive_folder_name_valid(const char* name) {
    return name && std::strlen(name) <= 240 && validFolderName(name) ? 1 : 0;
}

extern "C" int mai_session_attachment_media_info(const char* displayName,
                                                    MaiCloudDriveMediaInfo* output) {
    if (!displayName) return 0;
    return mediaInfo(displayName, output, true) ? 1 : 0;
}

extern "C" MaiCloudDriveCancel* mai_cloud_drive_cancel_create(void) {
    return new (std::nothrow) MaiCloudDriveCancel();
}

extern "C" void mai_cloud_drive_cancel_request(MaiCloudDriveCancel* cancel) {
    if (cancel) {
        cancel->requested.store(true, std::memory_order_relaxed);
        mai_download_cancel_request(cancel->download);
    }
}

extern "C" void mai_cloud_drive_cancel_destroy(MaiCloudDriveCancel* cancel) {
    delete cancel;
}

extern "C" void mai_cloud_drive_result_free(MaiCloudDriveResult* result) {
    if (!result) return;
    std::free(result->response_json_utf8);
    resetResult(result);
}

extern "C" void mai_cloud_drive_request(const MaiCloudDriveOptions* options,
                                          MaiCloudDriveAction action,
                                          const char* payloadJson,
                                          const MaiCloudDriveCancel* cancel,
                                          MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    const auto requestStartedAt = currentMilliseconds();
    if (!validOptions(options, true)) return;
    std::string base;
    if (!validBase(options->auth_base_url_utf8, &base)) return;
    const std::string payload = payloadJson ? payloadJson : "{}";
    if (payload.size() > kMaxRequestBytes) return;
    const json input = json::parse(payload, nullptr, false);
    if (!input.is_object()) return;
    if (action == MAI_CLOUD_DRIVE_SEARCH_MEDIA) {
        searchMedia(options, input, cancel, result);
        return;
    }
    if (action == MAI_CLOUD_DRIVE_DOWNLOAD_MEDIA || action == MAI_SESSION_IMAGE_DOWNLOAD) {
        // The local path is never forwarded to the account server. The read
        // link is consumed here, so neither platform code nor the Agent sees it.
        const bool temporary = action == MAI_SESSION_IMAGE_DOWNLOAD;
        std::string id, path;
        if ((temporary ? !temporaryImage(options) || input.size() != 7 : sessionMode(options) || input.size() != 2) ||
            !stringField(input, temporary ? "attachment_id" : "media_id", &id) || !validUuid(id) ||
            !stringField(input, "output_path", &path) || path.empty() ||
            path.size() > 4096 || path.find('\0') != std::string::npos ||
            !std::filesystem::u8path(path).is_absolute()) return;
        uint64_t expectedSize = 0, expectedExpiry = 0;
        if (temporary) {
            std::string name, type, mediaType;
            MaiCloudDriveMediaInfo media{};
            if (!stringField(input, "name", &name) || !mediaInfo(name, &media, true) ||
                std::string(media.media_type_utf8) != "image" ||
                !stringField(input, "content_type", &type) || type != media.content_type_utf8 ||
                !stringField(input, "media_type", &mediaType) || mediaType != "image" ||
                !uintField(input, "size_bytes", 1, media.max_size_bytes, &expectedSize) ||
                !uintField(input, "expires_at", 1, 9'007'199'254'740'991, &expectedExpiry)) return;
            if (expectedExpiry <= currentMilliseconds()) {
                result->status = MAI_CLOUD_DRIVE_HTTP_ERROR;
                result->http_status = 410;
                assignBody(result, "{\"error_code\":\"image_expired\"}");
                return;
            }
        }
        if (canceled(cancel)) { result->status = MAI_CLOUD_DRIVE_CANCELED; return; }
        const std::string linkArguments = json{{"video_id", id}}.dump();
        mai_cloud_drive_request(options, MAI_CLOUD_DRIVE_PLAY_LINK,
                                linkArguments.c_str(), cancel, result);
        if (result->status != MAI_CLOUD_DRIVE_OK) return;
        const json details = parseResponse(*result);
        std::string url, type, mediaType;
        uint64_t size = 0;
        const bool valid = stringField(details, "read_url", &url) &&
            stringField(details, "content_type", &type) &&
            stringField(details, "media_type", &mediaType) &&
            uintField(details, "size_bytes", 1,
                      temporary ? kSessionMaxImageBytes : kMaxObjectBytes, &size);
        const bool image = mediaType == "image" &&
            (type == "image/jpeg" || type == "image/png" || type == "image/webp" || type == "image/heic");
        const bool video = mediaType == "video" &&
            (type == "video/mp4" || type == "video/quicktime" || type == "video/x-m4v");
        bool matches = true;
        if (temporary) {
            for (const char* key : {"name", "content_type", "media_type", "size_bytes", "expires_at", "attachment_id"})
                matches = matches && details.contains(key) && details[key] == input[key];
        }
        mai_cloud_drive_result_free(result);
        if (!valid || !matches || (!temporary && !image && !video) ||
            (temporary && (mediaType != "image" || size != expectedSize)) ||
            (image && size > (temporary ? kSessionMaxImageBytes : kMaxObjectBytes))) {
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE; return;
        }
        if (cancel && !cancel->download) { result->status = MAI_CLOUD_DRIVE_FILE_ERROR; return; }
        MaiDownloadOptions download{};
        download.url_utf8 = url.c_str(); download.target_path_utf8 = path.c_str();
        download.max_bytes = size;
        download.ca_pem = options->ca_pem; download.ca_pem_length = options->ca_pem_length;
        download.ca_path_utf8 = options->ca_path_utf8;
        download.proxy_url_utf8 = options->proxy_url_utf8;
        download.proxy_username_utf8 = options->proxy_username_utf8;
        download.proxy_password_utf8 = options->proxy_password_utf8;
        download.proxy_resolver = options->proxy_resolver; download.proxy_context = options->proxy_context;
        download.connect_timeout_ms = options->connect_timeout_ms;
        download.transfer_timeout_ms = options->transfer_timeout_ms > 0 ? options->transfer_timeout_ms : 7'200'000;
        MaiDownloadResult received{};
        mai_download_new_file(&download, size, cancel ? cancel->download : nullptr, &received);
        result->http_status = received.http_status; result->curl_code = received.curl_code;
        if (received.status != MAI_DOWNLOAD_OK) {
            result->status = received.status == MAI_DOWNLOAD_CANCELED ? MAI_CLOUD_DRIVE_CANCELED
                : received.status == MAI_DOWNLOAD_WRITE_ERROR ? MAI_CLOUD_DRIVE_FILE_ERROR
                : received.status == MAI_DOWNLOAD_SIZE_MISMATCH || received.status == MAI_DOWNLOAD_TOO_LARGE
                    ? MAI_CLOUD_DRIVE_INVALID_RESPONSE : MAI_CLOUD_DRIVE_NETWORK_ERROR;
            return;
        }
        result->status = MAI_CLOUD_DRIVE_OK;
        json receipt{{"downloaded", true}, {temporary ? "attachment_id" : "media_id", id}, {"path", path},
            {"size_bytes", size}, {"content_type", type}, {"media_type", mediaType}};
        if (temporary) receipt["expires_at"] = expectedExpiry;
        assignBody(result, receipt.dump());
        return;
    }
    const std::string root = apiRoot(options);
    std::string route;
    const char* method = "GET";
    json request = json::object();
    const bool folderAction = action >= MAI_CLOUD_DRIVE_LIST_FOLDERS &&
        action <= MAI_CLOUD_DRIVE_RENAME_MEDIA;
    if (folderAction && sessionMode(options)) return;
    if (action == MAI_SESSION_ATTACHMENT_CLEANUP_ROOM && sessionMode(options)) {
        route = root + "/cleanup-room";
        method = "POST";
        request = {{"owner_slot", options->owner_device_slot_utf8},
                   {"owner_login_session_id", options->owner_login_session_id_utf8},
                   {"session_id", options->session_id_utf8}};
    } else if (action == MAI_CLOUD_DRIVE_LIST_VIDEOS) {
        route = root;
        if (input.contains("before")) {
            std::string cursor;
            if (!stringField(input, "before", &cursor) || cursor.empty() ||
                cursor.size() > 256 ||
                !std::all_of(cursor.begin(), cursor.end(), [](unsigned char c) {
                    return std::isalnum(c) || c == '_' || c == '-';
                })) return;
            route += "?before=" + cursor;
        }
        if (input.contains("folder_id")) {
            std::string folder;
            if (sessionMode(options) || !stringField(input, "folder_id", &folder) ||
                (!folder.empty() && !validUuid(folder))) return;
            route += std::string(route.find('?') == std::string::npos ? "?" : "&") +
                "folder_id=" + folder;
        }
    } else if (folderAction) {
        const std::string folders = "/v1/cloud-drive/folders";
        if (action == MAI_CLOUD_DRIVE_LIST_FOLDERS) {
            if (!input.empty()) return;
            route = folders;
        } else if (action == MAI_CLOUD_DRIVE_MOVE_MEDIA || action == MAI_CLOUD_DRIVE_RENAME_MEDIA) {
            std::string id;
            if (input.size() != 2 || !stringField(input, "media_id", &id) || !validUuid(id)) return;
            if (action == MAI_CLOUD_DRIVE_RENAME_MEDIA) {
                std::string name;
                MaiCloudDriveMediaInfo media{};
                if (!stringField(input, "name", &name) || !validFolderName(name) ||
                    !mediaInfo(name, &media)) return;
                request["name"] = name;
            } else {
                std::string folder;
                if (!stringField(input, "folder_id", &folder) ||
                    (!folder.empty() && !validUuid(folder))) return;
                request["folder_id"] = folder;
            }
            route = root + "/" + id;
            method = "PATCH";
        } else {
            const bool create = action == MAI_CLOUD_DRIVE_CREATE_FOLDER;
            std::string id;
            if (!create && (!stringField(input, "folder_id", &id) || !validUuid(id)))
                return;
            route = folders + (create ? "" : "/" + id);
            if (action == MAI_CLOUD_DRIVE_DELETE_FOLDER) {
                if (input.size() != 1) return;
                method = "DELETE";
            } else {
                method = create ? "POST" : "PATCH";
                if (create && !input.contains("name")) return;
                if (!create && !input.contains("name") && !input.contains("parent_id")) return;
                for (auto it = input.begin(); it != input.end(); ++it) {
                    if (!create && it.key() == "folder_id") continue;
                    if (it.key() == "name") {
                        if (!it.value().is_string() ||
                            !validFolderName(it.value().get<std::string>())) return;
                    } else if (it.key() == "parent_id") {
                        if (!it.value().is_string()) return;
                        const std::string parent = it.value().get<std::string>();
                        if (!parent.empty() && !validUuid(parent)) return;
                    } else return;
                    request[it.key()] = it.value();
                }
            }
        }
    } else {
        std::string id;
        if (!stringField(input, "video_id", &id) || !validUuid(id)) return;
        if (action == MAI_CLOUD_DRIVE_PLAY_LINK) route = root + "/" + id + "/play-link";
        else if (action == MAI_CLOUD_DRIVE_THUMBNAIL_LINK)
            route = root + "/" + id + "/thumbnail-link";
        else if (action == MAI_CLOUD_DRIVE_DELETE_VIDEO) {
            route = root + "/" + id;
            method = "DELETE";
        } else if (action == MAI_CLOUD_DRIVE_ABORT_UPLOAD) {
            route = root + "/uploads/" + id;
            method = "DELETE";
        } else return;
        if (action == MAI_CLOUD_DRIVE_PLAY_LINK && temporaryImage(options))
            route += "?owner_slot=" + std::string(options->owner_device_slot_utf8) +
                "&owner_login_session_id=" + options->owner_login_session_id_utf8 +
                "&session_id=" + options->session_id_utf8 + "&message_id=" + options->message_id_utf8 +
                "&part_id=" + options->part_id_utf8;
    }
    requestInternal(options, base, route, method, request, cancel, result);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    const json response = parseResponse(*result);
    std::string field;
    if (action == MAI_CLOUD_DRIVE_LIST_VIDEOS) {
        if (!response.contains("videos") || !response["videos"].is_array() ||
            !response.contains("next_cursor") ||
            !(response["next_cursor"].is_null() ||
              response["next_cursor"].is_string()) ||
            !response.contains("quota") || !response["quota"].is_object())
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    } else if (action == MAI_CLOUD_DRIVE_LIST_FOLDERS) {
        if (!response.is_object() || !response.contains("folders") ||
            !response["folders"].is_array() || response["folders"].size() > 1000 ||
            !std::all_of(response["folders"].begin(), response["folders"].end(),
                         [](const json& folder) { return validFolder(folder); }))
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    } else if (action == MAI_CLOUD_DRIVE_CREATE_FOLDER ||
               action == MAI_CLOUD_DRIVE_UPDATE_FOLDER) {
        if (!validFolder(response) ||
            (action == MAI_CLOUD_DRIVE_UPDATE_FOLDER &&
             response["id"] != input["folder_id"]))
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    } else if (action == MAI_CLOUD_DRIVE_DELETE_FOLDER) {
        std::string status;
        if (!stringField(response, "folder_id", &field) || field != input["folder_id"] ||
            !stringField(response, "status", &status) || status != "deleted")
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    } else if (action == MAI_CLOUD_DRIVE_MOVE_MEDIA || action == MAI_CLOUD_DRIVE_RENAME_MEDIA) {
        std::string status;
        std::string name;
        std::string contentType;
        std::string mediaType;
        uint64_t number = 0;
        MaiCloudDriveMediaInfo media{};
        if (!stringField(response, "video_id", &field) || field != input["media_id"] ||
            !stringField(response, "status", &status) || status != "ready" ||
            !stringField(response, "name", &name) || !mediaInfo(name, &media) ||
            !stringField(response, "content_type", &contentType) ||
            contentType != media.content_type_utf8 ||
            !stringField(response, "media_type", &mediaType) || mediaType != media.media_type_utf8 ||
            !uintField(response, "size_bytes", 1, media.max_size_bytes, &number) ||
            !uintField(response, "created_at", 1, 9'007'199'254'740'991, &number) ||
            !response.contains("folder_id") ||
            !(response["folder_id"].is_null() || (response["folder_id"].is_string() &&
              validUuid(response["folder_id"].get<std::string>()))) ||
            (action == MAI_CLOUD_DRIVE_MOVE_MEDIA &&
             (input["folder_id"] == "" ? !response["folder_id"].is_null() :
              response["folder_id"] != input["folder_id"])))
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        if (result->status == MAI_CLOUD_DRIVE_OK && action == MAI_CLOUD_DRIVE_RENAME_MEDIA) {
            const std::string requestedName = input["name"].get<std::string>();
            std::string returnedExtension = name.substr(name.find_last_of('.'));
            std::string requestedExtension = requestedName.substr(requestedName.find_last_of('.'));
            std::transform(returnedExtension.begin(), returnedExtension.end(), returnedExtension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::transform(requestedExtension.begin(), requestedExtension.end(), requestedExtension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!validFolderName(name) || returnedExtension != requestedExtension)
                result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        }
    } else if (action == MAI_CLOUD_DRIVE_PLAY_LINK ||
               action == MAI_CLOUD_DRIVE_THUMBNAIL_LINK) {
        uint64_t expires = 0;
        const bool thumbnail = action == MAI_CLOUD_DRIVE_THUMBNAIL_LINK;
        if (!stringField(response, thumbnail ? "thumbnail_url" : "read_url", &field) ||
            !validHttpsUrl(field, true,
                thumbnail ? (options->signed_upload_host_suffix_utf8
                    ? options->signed_upload_host_suffix_utf8 : "aliyuncs.com") : nullptr) ||
            !uintField(response,
                thumbnail ? "thumbnail_expires_in" : "read_expires_in",
                1, 3600, &expires) ||
            (thumbnail && (!stringField(response, "content_type", &field) ||
                           field != "image/jpeg")))
            result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        if (!thumbnail && temporaryImage(options)) {
            const json expected{{"retention", "temporary"}, {"attachment_id", input["video_id"]},
                {"room_key", roomKey(options)}, {"owner_login_session_id", options->owner_login_session_id_utf8},
                {"message_id", options->message_id_utf8}, {"part_id", options->part_id_utf8}};
            uint64_t absoluteExpiry = 0;
            for (auto item = expected.begin(); item != expected.end(); ++item)
                if (!response.contains(item.key()) || response[item.key()] != item.value())
                    result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
            if (!uintField(response, "expires_at", 1, 9'007'199'254'740'991, &absoluteExpiry) ||
                absoluteExpiry <= currentMilliseconds() || expires > 60 ||
                // Relative TTL starts at server issuance, before HTTP transit.
                // Bound it against our request start; using receipt time would
                // falsely reject valid links nearing the fixed object expiry.
                expires * 1000 > absoluteExpiry - std::min(absoluteExpiry, requestStartedAt))
                result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        }
    } else if (action == MAI_SESSION_ATTACHMENT_CLEANUP_ROOM) {
        if (!stringField(response, "room_key", &field) ||
            field != roomKey(options)) result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    } else if (!stringField(response, "video_id", &field) ||
               !validUuid(field)) {
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
    }
}

extern "C" void mai_cloud_drive_upload_resumable_source(
    const MaiCloudDriveOptions* options, const MaiCloudDriveSource* source,
    const char* checkpointPath, const char* displayName,
    const char* contentTypeRaw, const MaiCloudDriveCancel* cancel,
    MaiCloudDriveProgress progress, void* progressContext,
    MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    if (!validOptions(options, true) || !source || !source->read_at ||
        !source->stable_id_utf8 || !*source->stable_id_utf8 ||
        std::strlen(source->stable_id_utf8) > 4096 ||
        !printable(source->stable_id_utf8) ||
        !checkpointPath || !*checkpointPath ||
        std::strlen(checkpointPath) > 4096 ||
        !displayName || !contentTypeRaw) return;
    try {
        if (!std::filesystem::u8path(checkpointPath).is_absolute()) return;
    } catch (...) { return; }
    const std::string name(displayName);
    const std::string contentType(contentTypeRaw);
    MaiCloudDriveMediaInfo info{};
    if (!mediaInfo(name, &info, sessionMode(options)) ||
        (temporaryImage(options) && std::string(info.media_type_utf8) != "image") ||
        contentType != info.content_type_utf8) return;
    if (options->cloud_drive_thumbnail_path_utf8 &&
        (sessionMode(options) || std::string(info.media_type_utf8) != "image")) return;
    std::string base;
    if (!validBase(options->auth_base_url_utf8, &base)) return;
    const uint64_t bytes = source->size_bytes;
    if (bytes == 0 || bytes > info.max_size_bytes) return;
    std::string fingerprint;
    result->status = digestSource(source, cancel, &fingerprint);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    Checkpoint checkpoint;
    bool exists = false;
    if (!readCheckpoint(checkpointPath, &checkpoint, &exists)) {
        result->status = MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH;
        return;
    }
    if (exists && (checkpoint.size != bytes ||
                   checkpoint.fingerprint != fingerprint ||
                   checkpoint.name != name ||
                   checkpoint.contentType != contentType ||
                   checkpoint.roomKey != roomKey(options) ||
                   (temporaryImage(options) ? checkpoint.expiresAt == 0 ||
                    checkpoint.ownerLogin != options->owner_login_session_id_utf8 ||
                    checkpoint.messageId != options->message_id_utf8 ||
                    checkpoint.partId != options->part_id_utf8 : checkpoint.expiresAt != 0))) {
        result->status = MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH;
        return;
    }
    if (exists && checkpoint.sourceId != source->stable_id_utf8) {
        checkpoint.sourceId = source->stable_id_utf8;
        if (!writeCheckpoint(checkpointPath, checkpoint)) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
    }
    // A temporary identity is never recreated, including after server cleanup.
    // Keep its durable receipt so a later text update can republish the same ref.
    if (exists && temporaryImage(options) && checkpoint.expiresAt <= currentMilliseconds()) {
        result->status = MAI_CLOUD_DRIVE_HTTP_ERROR;
        result->http_status = 410;
        assignBody(result, "{\"error_code\":\"image_expired\"}");
        return;
    }
    std::vector<Part> parts;
    bool ready = false;
    ThumbnailSnapshot thumbnail;
    for (unsigned sessionAttempt = 0; sessionAttempt < 2; ++sessionAttempt) {
        if (!exists) {
            if (options->cloud_drive_thumbnail_path_utf8) {
                result->status = prepareThumbnail(options, cancel, &thumbnail);
                if (result->status != MAI_CLOUD_DRIVE_OK) return;
            }
            createSession(options, base, checkpointPath, bytes,
                          source->stable_id_utf8, name,
                          contentType, fingerprint, thumbnail, cancel, &checkpoint, result);
            if (result->status != MAI_CLOUD_DRIVE_OK) return;
        }
        if (listParts(options, base, checkpoint, cancel, &parts, &ready, result))
            break;
        if (result->status == MAI_CLOUD_DRIVE_HTTP_ERROR &&
            result->http_status == 410 && sessionAttempt == 0 && !temporaryImage(options)) {
            mai_cloud_drive_result_free(result);
            if (!removeCheckpoint(checkpointPath)) {
                result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
                return;
            }
            exists = false;
            continue;
        }
        return;
    }
    if (ready) {
        completeUpload(options, base, checkpoint, checkpointPath, cancel, result);
        return;
    }
    // The associated resource uses the same list/sign/PUT/complete helpers.
    // Legacy small-image checkpoints have no companion and are never upgraded
    // in the middle of an existing upload just because a new host supplied one.
    if (!ensureThumbnail(options, base, &checkpoint, checkpointPath, &thumbnail, cancel, result)) return;
    uint64_t confirmed = 0;
    std::vector<bool> seen(checkpoint.partsTotal + 1, false);
    for (const Part& part : parts) {
        confirmed += part.size;
        seen[part.number] = true;
    }
    if (progress && progress(confirmed, bytes, progressContext) != 0) {
        result->status = MAI_CLOUD_DRIVE_CANCELED;
        return;
    }
    for (uint32_t number = 1; number <= checkpoint.partsTotal; ++number) {
        if (seen[number]) continue;
        if (canceled(cancel)) {
            result->status = MAI_CLOUD_DRIVE_CANCELED;
            return;
        }
        MaiCloudDriveResult partResult{};
        uploadPart(options, base, source, checkpoint, number, confirmed,
                   cancel, progress, progressContext, &partResult);
        if (partResult.status != MAI_CLOUD_DRIVE_OK) {
            moveResult(result, &partResult);
            return;
        }
        mai_cloud_drive_result_free(&partResult);
        confirmed += expectedPartBytes(checkpoint, number);
    }
    if (!listParts(options, base, checkpoint, cancel, &parts, &ready, result))
        return;
    if (ready) {
        completeUpload(options, base, checkpoint, checkpointPath, cancel, result);
        return;
    }
    if (parts.size() != checkpoint.partsTotal) {
        result->status = MAI_CLOUD_DRIVE_PART_MISMATCH;
        return;
    }
    std::string finalFingerprint;
    result->status = digestSource(source, cancel, &finalFingerprint);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    if (finalFingerprint != fingerprint) {
        result->status = MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH;
        return;
    }
    completeUpload(options, base, checkpoint, checkpointPath, cancel, result);
}

extern "C" void mai_cloud_drive_upload_resumable(
    const MaiCloudDriveOptions* options, const char* filePath,
    const char* checkpointPath, const char* displayName,
    const char* contentType, const MaiCloudDriveCancel* cancel,
    MaiCloudDriveProgress progress, void* progressContext,
    MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    if (!filePath || !*filePath || std::strlen(filePath) > 4096) return;
    MaiCloudDriveMediaInfo info{};
    if (!displayName || !contentType ||
        !mediaInfo(displayName, &info, options && sessionMode(options)) ||
        std::strcmp(contentType, info.content_type_utf8) != 0) return;
    try {
        if (!std::filesystem::u8path(filePath).is_absolute()) return;
    } catch (...) { return; }
    std::unique_ptr<FILE, decltype(&std::fclose)> file(openFile(filePath, "rb"),
                                                     &std::fclose);
    uint64_t bytes = 0;
    if (!file || !fileSize(file.get(), &bytes) ||
        bytes == 0 || bytes > info.max_size_bytes) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
    MaiCloudDriveSource source{filePath, bytes, fileReadAt, file.get()};
    mai_cloud_drive_upload_resumable_source(options, &source, checkpointPath,
        displayName, contentType, cancel, progress, progressContext, result);
}

extern "C" void mai_cloud_drive_stage_stream(
    const char* targetPath, uint64_t expectedBytes,
    MaiCloudDriveReadNext readNext, void* readContext,
    const MaiCloudDriveCancel* cancel, MaiCloudDriveProgress progress,
    void* progressContext, MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    if (!targetPath || !*targetPath || std::strlen(targetPath) > 4096 ||
        !readNext || expectedBytes == 0 || expectedBytes > kMaxObjectBytes) return;
    std::filesystem::path target;
    try {
#ifdef _WIN32
        target = maiNetworkWindowsPath(targetPath);
#else
        target = std::filesystem::u8path(targetPath);
#endif
        if (!target.is_absolute()) return;
        std::error_code error;
        if (!std::filesystem::is_directory(target.parent_path(), error) || error ||
            std::filesystem::exists(target, error) || error) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        const auto space = std::filesystem::space(target.parent_path(), error);
        if (error) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        if (space.available < expectedBytes + 64 * 1024 * 1024) {
            result->status = MAI_CLOUD_DRIVE_INSUFFICIENT_SPACE;
            return;
        }
    } catch (...) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
    const std::string temporary = std::string(targetPath) + ".maicloud-part";
    std::unique_ptr<FILE, decltype(&std::fclose)> file(openFile(temporary.c_str(), "wb"),
                                                     &std::fclose);
    if (!file) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
    const auto fail = [&](MaiCloudDriveStatus status) {
        file.reset();
        removeCheckpoint(temporary.c_str());
        result->status = status;
    };
    if (progress && progress(0, expectedBytes, progressContext) != 0) {
        fail(MAI_CLOUD_DRIVE_CANCELED);
        return;
    }
    std::vector<unsigned char> chunk(1024 * 1024);
    uint64_t copied = 0;
    while (copied < expectedBytes) {
        if (canceled(cancel)) {
            fail(MAI_CLOUD_DRIVE_CANCELED);
            return;
        }
        const size_t requested = size_t(std::min<uint64_t>(chunk.size(),
                                                           expectedBytes - copied));
        size_t received = 0;
        if (readNext(readContext, chunk.data(), requested, &received) != 1 ||
            received == 0 || received > requested ||
            std::fwrite(chunk.data(), 1, received, file.get()) != received) {
            fail(MAI_CLOUD_DRIVE_FILE_ERROR);
            return;
        }
        copied += received;
        if (progress && progress(copied, expectedBytes, progressContext) != 0) {
            fail(MAI_CLOUD_DRIVE_CANCELED);
            return;
        }
    }
    size_t extra = 0;
    if (readNext(readContext, chunk.data(), 1, &extra) != 1 || extra != 0 ||
        std::fflush(file.get()) != 0) {
        fail(MAI_CLOUD_DRIVE_FILE_ERROR);
        return;
    }
#ifdef _WIN32
    if (_commit(_fileno(file.get())) != 0) {
#else
    if (fsync(fileno(file.get())) != 0) {
#endif
        fail(MAI_CLOUD_DRIVE_FILE_ERROR);
        return;
    }
    file.reset();
    if (canceled(cancel)) {
        removeCheckpoint(temporary.c_str());
        result->status = MAI_CLOUD_DRIVE_CANCELED;
        return;
    }
    try {
        std::error_code error;
        if (std::filesystem::exists(target, error) || error) {
            removeCheckpoint(temporary.c_str());
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
    } catch (...) {
        removeCheckpoint(temporary.c_str());
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
#ifdef _WIN32
    const std::wstring sourceWide = maiNetworkWindowsPath(temporary.c_str());
    const std::wstring targetWide = maiNetworkWindowsPath(targetPath);
    const bool moved = !sourceWide.empty() && !targetWide.empty() &&
        MoveFileExW(sourceWide.c_str(), targetWide.c_str(),
                    MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool moved = std::rename(temporary.c_str(), targetPath) == 0;
#endif
    if (!moved) {
        removeCheckpoint(temporary.c_str());
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
    result->status = MAI_CLOUD_DRIVE_OK;
}

extern "C" void mai_cloud_drive_list_local_checkpoints(const char* directory,
                                                         MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    if (!directory || !*directory || std::strlen(directory) > 4096) return;
    try {
        const std::filesystem::path displayRoot = std::filesystem::u8path(directory);
#ifdef _WIN32
        const std::filesystem::path root(maiNetworkWindowsPath(directory));
#else
        const auto& root = displayRoot;
#endif
        if (!root.is_absolute()) return;
        std::error_code error;
        if (!std::filesystem::is_directory(root, error) || error) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        json uploads = json::array();
        size_t invalidCount = 0;
        std::filesystem::directory_iterator iterator(root, error);
        const std::filesystem::directory_iterator end;
        if (error) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        for (; iterator != end; iterator.increment(error)) {
            if (error || uploads.size() + invalidCount > 1000) break;
            if (iterator->is_symlink(error) ||
                !iterator->is_regular_file(error)) continue;
            if (error) break;
            const std::string path = (displayRoot / iterator->path().filename()).u8string();
            const std::string suffix = ".maicloud.json";
            if (path.size() < suffix.size() ||
                path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;
            Checkpoint checkpoint;
            bool exists = false;
            if (!readCheckpoint(path.c_str(), &checkpoint, &exists)) {
                ++invalidCount;
                continue;
            }
            if (exists) uploads.push_back(json{{"checkpoint_path", path},
                {"source_id", checkpoint.sourceId},
                {"video_id", checkpoint.videoId}, {"name", checkpoint.name},
                {"content_type", checkpoint.contentType},
                {"size_bytes", checkpoint.size}});
        }
        if (error) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        const std::string body = json{{"uploads", uploads},
                                      {"invalid_count", invalidCount}}.dump();
        if (body.size() > kMaxJsonBytes) {
            result->status = MAI_CLOUD_DRIVE_RESPONSE_TOO_LARGE;
            return;
        }
        if (!assignBody(result, body)) {
            result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
            return;
        }
        result->status = MAI_CLOUD_DRIVE_OK;
    } catch (...) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
    }
}

extern "C" void mai_cloud_drive_abort_resumable(
    const MaiCloudDriveOptions* options, const char* checkpointPath,
    const MaiCloudDriveCancel* cancel, MaiCloudDriveResult* result) {
    if (!result) return;
    resetResult(result);
    if (!validOptions(options, true) || !checkpointPath || !*checkpointPath ||
        std::strlen(checkpointPath) > 4096) return;
    std::string base;
    if (!validBase(options->auth_base_url_utf8, &base)) return;
    Checkpoint checkpoint;
    bool exists = false;
    if (!readCheckpoint(checkpointPath, &checkpoint, &exists) || !exists) {
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
        return;
    }
    if (checkpoint.roomKey != roomKey(options)) {
        result->status = MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH;
        return;
    }
    requestInternal(options, base,
        apiRoot(options) + "/uploads/" + checkpoint.videoId,
        "DELETE", json::object(), cancel, result);
    if (result->status != MAI_CLOUD_DRIVE_OK) return;
    const json response = parseResponse(*result);
    std::string id;
    std::string status;
    if (!stringField(response, "video_id", &id) || id != checkpoint.videoId ||
        !stringField(response, "status", &status) || status != "deleted") {
        result->status = MAI_CLOUD_DRIVE_INVALID_RESPONSE;
        return;
    }
    if (!removeCheckpoint(checkpointPath))
        result->status = MAI_CLOUD_DRIVE_FILE_ERROR;
}
