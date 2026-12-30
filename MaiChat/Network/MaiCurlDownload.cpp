#include "MaiCurlDownload.h"
#include "MaiCurlNetworkRoute.h"

#include <curl/curl.h>

#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <regex>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include "MaiNetworkWindowsPath.h"
#else
#include <unistd.h>
#ifdef __ANDROID__
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

struct MaiDownloadCancel {
    std::atomic_bool requested{false};
};

namespace {

struct Transfer {
    FILE* file = nullptr;
    uint64_t maximumBytes = 0;
    uint64_t bytes = 0;
    bool tooLarge = false;
    bool writeFailed = false;
    bool redirecting = false;
    const MaiDownloadCancel* cancel = nullptr;
};

bool validUrl(const char* url);

// Only the original signed session GET may retry DNS. Do not change an
// explicit proxy policy, retry HTTP errors, or re-send any upload.
bool canRetrySessionRead(const MaiDownloadOptions& options, CURLcode code) {
    if (code != CURLE_SSL_CONNECT_ERROR && code != CURLE_COULDNT_RESOLVE_HOST &&
        code != CURLE_COULDNT_CONNECT && code != CURLE_OPERATION_TIMEDOUT) return false;
    if (options.proxy_resolver || options.proxy_url_utf8 || options.proxy_username_utf8 ||
        options.proxy_password_utf8) return false;
    for (const auto* name : {"https_proxy", "HTTPS_PROXY", "ALL_PROXY", "all_proxy"}) {
        const char* value = std::getenv(name);
        if (value && *value) return false;
    }
    static const std::regex sessionObject(
        R"(^https://[a-z0-9-]{3,63}\.oss-[a-z0-9-]{1,48}\.aliyuncs\.com/session-attachments/[a-z][a-z0-9_-]{2,31}/[0-9]{4}-[0-9]{2}-[0-9]{2}/[a-f0-9-]{36}\.[a-z0-9]{1,12}\?)");
    const std::string url(options.url_utf8);
    return std::regex_search(url, sessionObject) &&
           (url.find("&x-oss-signature=") != std::string::npos ||
            url.find("?x-oss-signature=") != std::string::npos);
}

bool wasCanceled(const MaiDownloadCancel* cancel) {
    return cancel && cancel->requested.load(std::memory_order_relaxed);
}

size_t writeBytes(char* data, size_t size, size_t count, void* context) {
    auto* transfer = static_cast<Transfer*>(context);
    if (size != 0 && count > SIZE_MAX / size) {
        transfer->tooLarge = true;
        return 0;
    }
    const size_t length = size * count;
    if (wasCanceled(transfer->cancel)) return 0;
    // Redirect responses are not attachment data. Stop before reading a body.
    if (transfer->redirecting) return 0;
    if (length > transfer->maximumBytes - transfer->bytes) {
        transfer->tooLarge = true;
        return 0;
    }
    if (transfer->file && length != 0 && std::fwrite(data, 1, length, transfer->file) != length) {
        transfer->writeFailed = true;
        return 0;
    }
    transfer->bytes += length;
    return length;
}

int checkCanceled(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return wasCanceled(static_cast<Transfer*>(context)->cancel) ? 1 : 0;
}

struct ResponseHeaders {
    Transfer* transfer = nullptr;
    std::string location;
    long status = 0;
};

size_t receiveHeader(char* data, size_t size, size_t count, void* context) {
    if (size != 0 && count > SIZE_MAX / size) return 0;
    const size_t length = size * count;
    auto* headers = static_cast<ResponseHeaders*>(context);
    const std::string line(data, length);
    if (line.rfind("HTTP/", 0) == 0) {
        headers->location.clear();
        const size_t separator = line.find(' ');
        headers->status = separator == std::string::npos ? 0 :
            std::strtol(line.c_str() + separator + 1, nullptr, 10);
        headers->transfer->redirecting = headers->status == 301 || headers->status == 302 ||
            headers->status == 303 || headers->status == 307 || headers->status == 308;
    } else if (line.size() >= 9) {
        const char* prefix = "location:";
        bool location = true;
        for (size_t i = 0; i < 9; ++i) {
            const char c = line[i];
            if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != prefix[i]) {
                location = false;
                break;
            }
        }
        if (location) {
            const size_t first = line.find_first_not_of(" \t", 9);
            const size_t last = line.find_last_not_of(" \t\r\n");
            if (first != std::string::npos && last >= first)
                headers->location = line.substr(first, last - first + 1);
        }
    }
    return length;
}

std::string redirectedUrl(const std::string& current, const std::string& location) {
    if (location.empty() || location.size() > 16384) return {};
    // Keep absolute signed URLs byte-for-byte. Relative Location values are
    // resolved by libcurl's URL parser without decoding the query string.
    if (location.rfind("https://", 0) == 0)
        return validUrl(location.c_str()) ? location : std::string();
    CURLU* parsed = curl_url();
    if (!parsed) return {};
    std::string resolved;
    char* value = nullptr;
    if (curl_url_set(parsed, CURLUPART_URL, current.c_str(), 0) == CURLUE_OK &&
        curl_url_set(parsed, CURLUPART_URL, location.c_str(), 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_URL, &value, 0) == CURLUE_OK && value &&
        validUrl(value)) resolved = value;
    curl_free(value);
    curl_url_cleanup(parsed);
    return resolved;
}

bool validUrl(const char* url) {
    if (!url || std::strlen(url) > 16384) return false;
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(url); *c; ++c) {
        if (*c < 0x20 || *c == 0x7f) return false;
    }
    CURLU* parsed = curl_url();
    if (!parsed) return false;
    char* scheme = nullptr;
    char* host = nullptr;
    char* user = nullptr;
    char* password = nullptr;
    char* fragment = nullptr;
    const bool valid = curl_url_set(parsed, CURLUPART_URL, url, 0) == CURLUE_OK &&
                       curl_url_get(parsed, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
                       scheme && std::strcmp(scheme, "https") == 0 &&
                       curl_url_get(parsed, CURLUPART_HOST, &host, 0) == CURLUE_OK &&
                       host && *host &&
                       curl_url_get(parsed, CURLUPART_USER, &user, 0) != CURLUE_OK &&
                       curl_url_get(parsed, CURLUPART_PASSWORD, &password, 0) != CURLUE_OK &&
                       curl_url_get(parsed, CURLUPART_FRAGMENT, &fragment, 0) != CURLUE_OK;
    curl_free(scheme);
    curl_free(host);
    curl_free(user);
    curl_free(password);
    curl_free(fragment);
    curl_url_cleanup(parsed);
    return valid;
}



class TemporaryFile {
public:
    explicit TemporaryFile(const char* finalPath) {
#ifdef _WIN32
        finalPath_ = maiNetworkWindowsPath(finalPath);
        if (finalPath_.empty()) return;
        static std::atomic_uint64_t sequence{0};
        for (int attempt = 0; attempt < 16; ++attempt) {
            path_ = finalPath_ + L".maitmp-" + std::to_wstring(GetCurrentProcessId()) +
                    L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                    std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
            HANDLE handle = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) {
                const DWORD error = GetLastError();
                path_.clear();
                if (error != ERROR_FILE_EXISTS) break;
                continue;
            }
            const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY);
            if (fd < 0) {
                CloseHandle(handle);
                break;
            }
            file_ = _fdopen(fd, "wb");
            if (!file_) _close(fd);
            break;
        }
#else
        if (!finalPath || !*finalPath) return;
        finalPath_ = finalPath;
        path_ = finalPath_ + ".maitmp-XXXXXX";
        const int fd = mkstemp(path_.data());
        if (fd < 0) {
            path_.clear();
            return;
        }
        file_ = fdopen(fd, "wb");
        if (!file_) close(fd);
#endif
    }

    ~TemporaryFile() {
        if (file_) std::fclose(file_);
#ifdef _WIN32
        if (!path_.empty()) DeleteFileW(path_.c_str());
#else
        if (!path_.empty()) unlink(path_.c_str());
#endif
    }

    FILE* file() const { return file_; }

    bool commit(bool replaceExisting) {
        if (!file_ || std::fflush(file_) != 0) return false;
#ifdef _WIN32
        const bool synced = _commit(_fileno(file_)) == 0;
#else
        const bool synced = fsync(fileno(file_)) == 0;
#endif
        const int closeResult = std::fclose(file_);
        if (!synced || closeResult != 0) {
            file_ = nullptr;
            return false;
        }
        file_ = nullptr;
#ifdef _WIN32
        const DWORD flags = MOVEFILE_WRITE_THROUGH |
            (replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0);
        if (!MoveFileExW(path_.c_str(), finalPath_.c_str(), flags)) return false;
#else
        if (replaceExisting) {
            if (rename(path_.c_str(), finalPath_.c_str()) != 0) return false;
        } else {
#ifdef __ANDROID__
            // Android app-data policy can forbid hard links. The no-replace rename
            // publishes the complete sibling file atomically and rejects EEXIST.
            // Use the syscall because bionic's wrapper requires API 30 while the
            // product supports API 26. Unsupported/denied filesystems fail closed;
            // exists()+rename() would overwrite a competing file in the race.
            if (syscall(__NR_renameat2, AT_FDCWD, path_.c_str(), AT_FDCWD, finalPath_.c_str(), RENAME_NOREPLACE) != 0)
                return false;
#else
            // link publishes the complete inode atomically and rejects EEXIST;
            // a preceding exists() check would race another workspace writer.
            if (link(path_.c_str(), finalPath_.c_str()) != 0) return false;
            unlink(path_.c_str());
#endif
        }
#endif
        path_.clear();
        return true;
    }

private:
    FILE* file_ = nullptr;
#ifdef _WIN32
    std::wstring finalPath_;
    std::wstring path_;
#else
    std::string finalPath_;
    std::string path_;
#endif
};

bool validOptions(const MaiDownloadOptions* options, bool upload, bool loopback) {
    return options && (loopback || validUrl(options->url_utf8)) &&
           (upload || (options->target_path_utf8 && *options->target_path_utf8)) && options->max_bytes > 0 &&
           options->max_bytes <= uint64_t((std::numeric_limits<curl_off_t>::max)()) &&
           (options->ca_pem || options->ca_pem_length == 0) &&
           !(options->ca_pem_length > 0 && options->ca_path_utf8 && *options->ca_path_utf8);
}

}  // namespace

extern "C" MaiDownloadCancel* mai_download_cancel_create(void) {
    return new (std::nothrow) MaiDownloadCancel();
}

extern "C" void mai_download_cancel_request(MaiDownloadCancel* cancel) {
    if (cancel) cancel->requested.store(true, std::memory_order_relaxed);
}

extern "C" void mai_download_cancel_destroy(MaiDownloadCancel* cancel) {
    delete cancel;
}

static void downloadFile(const MaiDownloadOptions* options,
                         const MaiDownloadCancel* cancel,
                         MaiDownloadResult* result,
                         uint64_t expectedBytes, bool replaceExisting,
                         bool studio = false, const void* upload = nullptr, bool loopback = false,
                         bool sessionRead = false) {
    if (!result) return;
    *result = {MAI_DOWNLOAD_INVALID_ARGUMENT, 0, 0, 0};
    if (!validOptions(options, upload != nullptr, loopback)) return;
    if (!replaceExisting && (!expectedBytes || expectedBytes > options->max_bytes)) return;
    if (wasCanceled(cancel)) {
        result->status = MAI_DOWNLOAD_CANCELED;
        return;
    }

    static std::once_flag initialization;
    static CURLcode initializationCode = CURLE_FAILED_INIT;
    std::call_once(initialization, [] { initializationCode = curl_global_init(CURL_GLOBAL_DEFAULT); });
    if (initializationCode != CURLE_OK) {
        result->status = MAI_DOWNLOAD_NETWORK_ERROR;
        result->curl_code = initializationCode;
        return;
    }

    std::optional<TemporaryFile> output;
    if (!upload) output.emplace(options->target_path_utf8);
    if (output && !output->file()) {
        result->status = MAI_DOWNLOAD_WRITE_ERROR;
        return;
    }
    Transfer transfer{output ? output->file() : nullptr, upload ? 16384 : options->max_bytes, 0, false, false, false, cancel};
    std::string currentUrl = options->url_utf8;
    bool retryDNS = false;
    const auto startedAt = std::chrono::steady_clock::now();
    for (int redirects = 0; redirects <= 3;) {
        if (wasCanceled(cancel)) {
            result->status = MAI_DOWNLOAD_CANCELED;
            break;
        }
        MaiDownloadProxy selectedProxy{options->proxy_url_utf8,
                                       options->proxy_username_utf8,
                                       options->proxy_password_utf8};
        if (options->proxy_resolver &&
            options->proxy_resolver(currentUrl.c_str(), options->proxy_context, &selectedProxy) != 1) {
            result->status = MAI_DOWNLOAD_NETWORK_ERROR;
            result->curl_code = CURLE_COULDNT_RESOLVE_PROXY;
            break;
        }
        // The callback may return temporary strings. Own them through the hop.
        const bool hasProxy = selectedProxy.url_utf8 != nullptr;
        const bool hasUser = selectedProxy.username_utf8 != nullptr;
        const bool hasPassword = selectedProxy.password_utf8 != nullptr;
        const std::string proxy = hasProxy ? selectedProxy.url_utf8 : std::string();
        const std::string user = hasUser ? selectedProxy.username_utf8 : std::string();
        const std::string password = hasPassword ? selectedProxy.password_utf8 : std::string();
        CURL* curl = curl_easy_init();
        if (!curl) {
            result->status = MAI_DOWNLOAD_NETWORK_ERROR;
            result->curl_code = CURLE_FAILED_INIT;
            break;
        }
        transfer.redirecting = false;
        ResponseHeaders headers{&transfer, {}, 0};
        CURLcode setup = CURLE_OK;
        const auto set = [&](CURLoption key, auto value) {
            if (setup == CURLE_OK) setup = curl_easy_setopt(curl, key, value);
        };
        set(CURLOPT_URL, currentUrl.c_str());
        set(CURLOPT_PROTOCOLS_STR, loopback ? "http" : "https");
        set(CURLOPT_REDIR_PROTOCOLS_STR, "https");
        set(CURLOPT_FOLLOWLOCATION, 0L);
        set(CURLOPT_FAILONERROR, 1L);
        curl_slist* requestHeaders = nullptr;
        if (upload) {
            // The signed PUT commits content length and rejects overwrites.
            for (const auto* line : {"Content-Type: application/octet-stream", "x-oss-forbid-overwrite: true", "Expect:"}) {
                auto* next = curl_slist_append(requestHeaders, line);
                if (!next) { setup = CURLE_OUT_OF_MEMORY; break; }
                requestHeaders = next;
            }
            set(CURLOPT_HTTPHEADER, requestHeaders);
            set(CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(options->max_bytes));
            set(CURLOPT_POSTFIELDS, upload);
            set(CURLOPT_CUSTOMREQUEST, "PUT");
        } else set(CURLOPT_HTTPGET, 1L);
        set(CURLOPT_CONNECTTIMEOUT_MS,
            long(options->connect_timeout_ms > 0 ? options->connect_timeout_ms : 10000));
        const long transferTimeoutMs = long(options->transfer_timeout_ms > 0
                                         ? options->transfer_timeout_ms
                                         : (options->max_bytes > 64ULL * 1024 * 1024 ? 600000 : 120000));
        set(CURLOPT_TIMEOUT_MS, transferTimeoutMs);
        if (retryDNS) {
            // A fresh easy handle avoids the failed DNS cache. Preserve the
            // signed URL, Host, TLS name, trust roots and application timeout.
            set(CURLOPT_DOH_URL, "https://223.5.5.5/dns-query");
            set(CURLOPT_DOH_SSL_VERIFYPEER, 1L);
            set(CURLOPT_DOH_SSL_VERIFYHOST, 2L);
        }
        set(CURLOPT_LOW_SPEED_LIMIT, 1024L);
        set(CURLOPT_LOW_SPEED_TIME, 30L);
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef _WIN32
        if (options->ca_pem_length == 0 &&
            (!options->ca_path_utf8 || !*options->ca_path_utf8))
            set(CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
#endif
        set(CURLOPT_NETRC, long(CURL_NETRC_IGNORED));
        set(CURLOPT_NOSIGNAL, 1L);
        set(CURLOPT_MAXFILESIZE_LARGE, curl_off_t(options->max_bytes));
        set(CURLOPT_ACCEPT_ENCODING, "identity");
        set(CURLOPT_WRITEFUNCTION, writeBytes);
        set(CURLOPT_WRITEDATA, &transfer);
        set(CURLOPT_HEADERFUNCTION, receiveHeader);
        set(CURLOPT_HEADERDATA, &headers);
        set(CURLOPT_NOPROGRESS, 0L);
        set(CURLOPT_XFERINFOFUNCTION, checkCanceled);
        set(CURLOPT_XFERINFODATA, &transfer);
        if (hasProxy) {
            set(CURLOPT_PROXY, proxy.c_str());
            if (!proxy.empty()) set(CURLOPT_NOPROXY, "");
        }
        if (hasUser) set(CURLOPT_PROXYUSERNAME, user.c_str());
        if (hasPassword) set(CURLOPT_PROXYPASSWORD, password.c_str());
        curl_blob caBlob{const_cast<char*>(options->ca_pem), options->ca_pem_length, CURL_BLOB_COPY};
        if (options->ca_pem_length > 0) set(CURLOPT_CAINFO_BLOB, &caBlob);
        if (options->ca_path_utf8 && *options->ca_path_utf8)
            set(CURLOPT_CAINFO, options->ca_path_utf8);

        const auto routingStarted = sessionRead ? startedAt : std::chrono::steady_clock::now();
        MaiCurlNetworkRoute networkRoute;
        if (setup == CURLE_OK)
            setup = static_cast<CURLcode>(networkRoute.prepare(curl, currentUrl, !proxy.empty(),
                options->connect_timeout_ms > 0 ? options->connect_timeout_ms : 10000,
                [&] { return wasCanceled(cancel); }));
        if (setup == CURLE_OK) {
            const auto remaining = transferTimeoutMs - std::chrono::duration_cast<
                std::chrono::milliseconds>(std::chrono::steady_clock::now() - routingStarted).count();
            if (remaining <= 0) setup = CURLE_OPERATION_TIMEDOUT;
            else set(CURLOPT_TIMEOUT_MS, static_cast<long>(remaining));
        }
        CURLcode code = setup;
        long httpStatus = 0;
        if (setup == CURLE_OK && !wasCanceled(cancel)) {
            code = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
        }
        curl_easy_cleanup(curl);
        curl_slist_free_all(requestHeaders);
        result->http_status = httpStatus;
        result->curl_code = int(code);
        result->bytes = transfer.bytes;
        if (wasCanceled(cancel)) {
            result->status = MAI_DOWNLOAD_CANCELED;
            break;
        }
        if (sessionRead && !retryDNS && redirects == 0 && setup == CURLE_OK &&
            !httpStatus && !transfer.bytes && !transfer.redirecting &&
            canRetrySessionRead(*options, code)) {
            retryDNS = true;
            continue;
        }
        if (!studio && transfer.redirecting && !headers.location.empty()) {
            const std::string nextUrl = redirectedUrl(currentUrl, headers.location);
            if (nextUrl.empty() || redirects == 3) {
                result->status = MAI_DOWNLOAD_HTTP_ERROR;
                break;
            }
            ++redirects;
            retryDNS = false;
            currentUrl = nextUrl;
            continue;
        }
        if (transfer.writeFailed) {
            result->status = MAI_DOWNLOAD_WRITE_ERROR;
        } else if (transfer.tooLarge || code == CURLE_FILESIZE_EXCEEDED) {
            result->status = MAI_DOWNLOAD_TOO_LARGE;
            result->curl_code = CURLE_FILESIZE_EXCEEDED;
        } else if (code != CURLE_OK && httpStatus == 0) {
            result->status = MAI_DOWNLOAD_NETWORK_ERROR;
        } else if (httpStatus != 200) {
            result->status = MAI_DOWNLOAD_HTTP_ERROR;
        } else if (code != CURLE_OK) {
            result->status = MAI_DOWNLOAD_NETWORK_ERROR;
        } else if (upload) {
            result->bytes = options->max_bytes;
            result->status = MAI_DOWNLOAD_OK;
        } else if (transfer.bytes == 0) {
            result->status = MAI_DOWNLOAD_EMPTY_BODY;
        } else if (expectedBytes && transfer.bytes != expectedBytes) {
            result->status = MAI_DOWNLOAD_SIZE_MISMATCH;
        } else if (!output->commit(replaceExisting)) {
            result->status = MAI_DOWNLOAD_WRITE_ERROR;
        } else {
            result->status = MAI_DOWNLOAD_OK;
        }
        break;
    }
}

extern "C" void mai_download_file(const MaiDownloadOptions* options,
                                   const MaiDownloadCancel* cancel,
                                   MaiDownloadResult* result) {
    downloadFile(options, cancel, result, 0, true);
}

extern "C" void mai_download_session_file(const MaiDownloadOptions* options,
                                          const MaiDownloadCancel* cancel,
                                          MaiDownloadResult* result) {
    downloadFile(options, cancel, result, 0, true, false, nullptr, false, true);
}

extern "C" void mai_download_new_file(const MaiDownloadOptions* options,
                                       uint64_t expectedBytes,
                                       const MaiDownloadCancel* cancel,
                                       MaiDownloadResult* result) {
    downloadFile(options, cancel, result, expectedBytes, false);
}

// Signed resource links can only point to the configured test loopback or a
// private Studio object. Never let an attachment select an arbitrary URL.
extern "C" void mai_studio_transfer(const MaiDownloadOptions* options, const void* upload,
                                     uint16_t loopbackPort, MaiDownloadResult* result) {
    if (!result) return;
    *result = {MAI_DOWNLOAD_INVALID_ARGUMENT, 0, 0, 0};
    if (!options || !options->url_utf8 || options->max_bytes > 100 * 1024 * 1024 ||
        std::strlen(options->url_utf8) > 16384) return;
    const std::string url(options->url_utf8);
    if (loopbackPort) {
        const auto prefix = "http://127.0.0.1:" + std::to_string(loopbackPort) + "/__test/object/";
        if (url.compare(0, prefix.size(), prefix) ||
            !std::regex_match(url.substr(prefix.size()), std::regex("[A-Za-z0-9_-]{43}"))) return;
    } else {
        static const std::regex object(
            R"(^https://[a-z0-9-]{3,63}\.oss-[a-z0-9-]{1,48}\.aliyuncs\.com/studio-mail/[a-z0-9_-]{3,32}/[0-9a-f-]{36}\.bin\?)");
        if (!std::regex_search(url, object)) return;
    }
    downloadFile(options, nullptr, result, options->max_bytes, true, true, upload, loopbackPort != 0);
}
