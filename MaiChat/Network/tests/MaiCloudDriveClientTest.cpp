#include "MaiCloudDriveClient.h"
#include "MaiCurlDownload.h"
#include "MaiFirstPartyRouteInternal.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint64_t kPartBytes = 8 * 1024 * 1024;

int rejectFirstPartyRoute(const char*, const char*, void* context) {
    ++*static_cast<int*>(context);
    return MAI_FIRST_PARTY_ROUTE_UNAVAILABLE;
}

void require(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

bool exists(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return input.good();
}

std::string readFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

struct Call {
    MaiCloudDriveStatus status{};
    long httpStatus{};
    std::string body;
};

Call take(MaiCloudDriveResult* raw) {
    Call result{raw->status, raw->http_status,
                raw->response_json_utf8
                    ? std::string(raw->response_json_utf8, raw->response_bytes)
                    : std::string()};
    mai_cloud_drive_result_free(raw);
    return result;
}

Call request(const MaiCloudDriveOptions& options, MaiCloudDriveAction action,
             const char* payload = nullptr) {
    MaiCloudDriveResult raw{};
    mai_cloud_drive_request(&options, action, payload, nullptr, &raw);
    return take(&raw);
}

Call upload(const MaiCloudDriveOptions& options, const std::string& path,
            const std::string& checkpoint, MaiCloudDriveProgress progress = nullptr,
            void* context = nullptr) {
    MaiCloudDriveResult raw{};
    mai_cloud_drive_upload_resumable(&options, path.c_str(), checkpoint.c_str(),
                                     "Holiday.MOV", "video/quicktime", nullptr,
                                     progress, context, &raw);
    return take(&raw);
}

int cancelOnSecondPart(uint64_t uploaded, uint64_t, void*) {
    return uploaded > kPartBytes ? 1 : 0;
}

int reportProgress(uint64_t uploaded, uint64_t total, void* opaque) {
    auto* values = static_cast<std::vector<uint64_t>*>(opaque);
    require(uploaded <= total, "upload progress exceeded file length");
    values->push_back(uploaded);
    return 0;
}

size_t collect(char* bytes, size_t size, size_t count, void* context) {
    static_cast<std::string*>(context)->append(bytes, size * count);
    return size * count;
}

std::string getState(const std::string& base, const std::string& caPath,
                     const char* route = "/test/state") {
    CURL* curl = curl_easy_init();
    require(curl != nullptr, "could not allocate control request");
    std::string response;
    const std::string url = base + route;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CAINFO, caPath.c_str());
    curl_easy_setopt(curl, CURLOPT_PROXY, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    const CURLcode code = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    require(code == CURLE_OK, "control request failed");
    return response;
}

void replaceByte(const std::string& path, char value, long offset = 111) {
    FILE* file = std::fopen(path.c_str(), "r+b");
    require(file != nullptr, "could not change fixture file");
    require(std::fseek(file, offset, SEEK_SET) == 0 &&
            std::fwrite(&value, 1, 1, file) == 1, "could not write fixture byte");
    std::fclose(file);
}

int readMemoryAt(void* context, uint64_t offset,
                 unsigned char* output, size_t requested) {
    const auto* content = static_cast<const std::string*>(context);
    if (offset > content->size() || requested > content->size() - offset) return 0;
    std::memcpy(output, content->data() + offset, requested);
    return 1;
}

int nonSeekableRead(void* context, uint64_t, unsigned char*, size_t) {
    if (context) ++*static_cast<unsigned*>(context);
    return -1;
}

int cancelBeforeOriginalPart(uint64_t, uint64_t, void*) {
    return 1;
}

struct SequentialSource {
    const std::string* contents = nullptr;
    size_t offset = 0;
};

int readSequential(void* context, unsigned char* output,
                   size_t capacity, size_t* readBytes) {
    auto* source = static_cast<SequentialSource*>(context);
    *readBytes = (std::min)(capacity, source->contents->size() - source->offset);
    if (*readBytes)
        std::memcpy(output, source->contents->data() + source->offset, *readBytes);
    source->offset += *readBytes;
    return 1;
}

int cancelStage(uint64_t bytes, uint64_t, void*) {
    return bytes > 1024 * 1024 ? 1 : 0;
}

Call uploadSource(const MaiCloudDriveOptions& options,
                  const MaiCloudDriveSource& source,
                  const std::string& checkpoint,
                  MaiCloudDriveProgress progress = nullptr,
                  void* context = nullptr,
                  const MaiCloudDriveCancel* cancel = nullptr) {
    MaiCloudDriveResult raw{};
    mai_cloud_drive_upload_resumable_source(&options, &source,
        checkpoint.c_str(), "Holiday.MOV", "video/quicktime", cancel,
        progress, context, &raw);
    return take(&raw);
}

unsigned completeCalls(const std::string& state) {
    constexpr char key[] = "\"complete_calls\":";
    const size_t marker = state.find(key);
    require(marker != std::string::npos, "fixture state omitted completion count");
    return unsigned(std::strtoul(state.c_str() + marker + sizeof(key) - 1,
                                 nullptr, 10));
}

void temporaryImages(MaiCloudDriveOptions options, const std::string& endpoint,
                     const std::string& caPath, const std::string& directory, bool latency) {
    options.owner_device_slot_utf8 = "mac";
    options.owner_login_session_id_utf8 = "login_a";
    options.session_id_utf8 = "session_a";
    options.temporary_session_image = 1;
    options.message_id_utf8 = "message_a";
    options.part_id_utf8 = "part_a";
    options.retain_completed_checkpoint = 1;
    const std::string source = directory + "/screen.png";
    const std::string checkpoint = directory + "/temporary.maicloud.json";
    { std::ofstream image(source, std::ios::binary); image << "temporary image bytes"; }
    auto publish = [&] {
        MaiCloudDriveResult raw{};
        mai_cloud_drive_upload_resumable(&options, source.c_str(), checkpoint.c_str(),
            "screen.png", "image/png", nullptr, nullptr, nullptr, &raw);
        return take(&raw);
    };
    const Call uploaded = publish();
    require(uploaded.status == MAI_CLOUD_DRIVE_OK, "temporary image did not upload with its publication identity");
    const auto ready = nlohmann::json::parse(uploaded.body);
    require(ready["retention"] == "temporary" && ready["message_id"] == "message_a" &&
            ready["part_id"] == "part_a" && ready["expires_at"].is_number_unsigned(),
            "temporary upload lost its immutable receipt");
    const auto state = nlohmann::json::parse(getState(endpoint, caPath));
    options.part_id_utf8 = "part_b";
    require(publish().status == MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH,
            "temporary checkpoint crossed a publication identity");
    options.part_id_utf8 = "part_a";
    options.owner_login_session_id_utf8 = "replacement_login";
    require(publish().status == MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH,
            "temporary checkpoint crossed an original owner login");
    options.owner_login_session_id_utf8 = "login_a";
    nlohmann::json read{{"attachment_id", ready["attachment_id"]}, {"name", "screen.png"},
        {"content_type", "image/png"}, {"media_type", "image"},
        {"size_bytes", ready["size_bytes"]}, {"expires_at", ready["expires_at"]},
        {"output_path", directory + "/download.png"}};
    const auto downloaded = request(options, MAI_SESSION_IMAGE_DOWNLOAD, read.dump().c_str());
    require(downloaded.status == MAI_CLOUD_DRIVE_OK &&
            readFile(directory + "/download.png") == readFile(source) &&
            downloaded.body.find("read_url") == std::string::npos,
            "temporary download did not validate and commit complete image bytes");
    if (latency) {
        std::cout << "near-expiry temporary signed read survived control-response latency\n";
        return;
    }
    read["expires_at"] = 1;
    require(request(options, MAI_SESSION_IMAGE_DOWNLOAD, read.dump().c_str()).httpStatus == 410,
            "expired local image receipt did not stop before HTTP");
    const auto afterExpired = nlohmann::json::parse(getState(endpoint, caPath));
    require(afterExpired["read_requests"] == 1, "expired local image attempted a read request");
    read["expires_at"] = ready["expires_at"];
    read["output_path"] = directory + "/mismatch.png";
    for (const char* invalid : {"wrong_part", "wrong_login", "wrong_room", "wrong_expiry", "wrong_size", "short_bytes"}) {
        getState(endpoint, caPath, (std::string("/test/temporary-case?case=") + invalid).c_str());
        require(request(options, MAI_SESSION_IMAGE_DOWNLOAD, read.dump().c_str()).status ==
                    MAI_CLOUD_DRIVE_INVALID_RESPONSE && !exists(directory + "/mismatch.png"),
                "temporary image accepted a mismatched receipt or incomplete file");
    }
    getState(endpoint, caPath, "/test/temporary-case?case=normal");
    const auto beforeCancel = nlohmann::json::parse(getState(endpoint, caPath));
    auto* cancel = mai_cloud_drive_cancel_create();
    mai_cloud_drive_cancel_request(cancel);
    MaiCloudDriveResult canceled{};
    mai_cloud_drive_request(&options, MAI_SESSION_IMAGE_DOWNLOAD, read.dump().c_str(), cancel, &canceled);
    require(take(&canceled).status == MAI_CLOUD_DRIVE_CANCELED &&
            nlohmann::json::parse(getState(endpoint, caPath))["read_requests"] == beforeCancel["read_requests"],
            "canceled temporary image started a control request");
    mai_cloud_drive_cancel_destroy(cancel);
    getState(endpoint, caPath, "/test/temporary-case?case=expired");
    require(publish().httpStatus == 410 && exists(checkpoint),
            "expired temporary upload discarded its terminal identity");
    require(nlohmann::json::parse(getState(endpoint, caPath))["sessions"] == state["sessions"],
            "expired temporary upload allocated a replacement object");
    std::cout << "temporary Session image binding/expiry/checkpoint/download/cancellation passed\n";
}

void associatedThumbnailCases(MaiCloudDriveOptions author, const std::string& endpoint,
                              const std::string& caPath, const std::string& directory) {
    const std::string thumbnailPath = directory + "/cloud-drive-thumbnail.jpg";
    const std::string jpeg = readFile(thumbnailPath);
    require(jpeg.size() > 32, "runner did not provide the owned valid JPEG asset");
    author.cloud_drive_thumbnail_path_utf8 = thumbnailPath.c_str();
    std::string originalBytes(20'000'001, 'i');
    MaiCloudDriveSource original{"content://owned/large-original.heic",
        uint64_t(originalBytes.size()), readMemoryAt, &originalBytes};
    auto state = [&] { return nlohmann::json::parse(getState(endpoint, caPath)); };
    auto setCase = [&](const char* value) {
        const std::string route = std::string("/test/thumbnail-case?case=") + value;
        getState(endpoint, caPath, route.c_str());
    };
    auto writeJpeg = [&](const std::string& bytes) {
        std::ofstream output(thumbnailPath, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), std::streamsize(bytes.size()));
        require(output.good(), "could not write owned JPEG fixture");
    };
    auto publish = [&](const MaiCloudDriveOptions& options, const std::string& checkpoint,
                       MaiCloudDriveProgress progress = nullptr) {
        MaiCloudDriveResult result{};
        mai_cloud_drive_upload_resumable_source(&options, &original, checkpoint.c_str(),
            "Large.HEIC", "image/heic", nullptr, progress, nullptr, &result);
        return take(&result);
    };

    setCase("");
    const std::string pausedCheckpoint = directory + "/thumbnail-pause.maicloud.json";
    const Call paused = publish(author, pausedCheckpoint, cancelOnSecondPart);
    require(paused.status == MAI_CLOUD_DRIVE_CANCELED && exists(pausedCheckpoint),
            "large image pause did not retain its composite checkpoint");
    auto observed = state();
    require(observed["thumbnail_status"] == "ready" && observed["thumbnail_puts"] == 1 &&
            observed["parts"].size() == 1,
            "associated JPEG was not completed before original partial upload");
    const auto events = observed["thumbnail_events"].get<std::vector<std::string>>();
    const auto completedAt = std::find(events.begin(), events.end(), "thumbnail_complete");
    const auto originalAt = std::find(events.begin(), events.end(), "original_put");
    require(completedAt != events.end() && originalAt != events.end() && completedAt < originalAt,
            "original bytes reached OSS before the thumbnail completion");
    const unsigned sessionsBeforeResume = observed["sessions"].get<unsigned>();
    require(std::remove(thumbnailPath.c_str()) == 0, "could not remove owned ready JPEG fixture");
    require(publish(author, pausedCheckpoint).status == MAI_CLOUD_DRIVE_OK && !exists(pausedCheckpoint),
            "authoritative thumbnail-ready resume required a missing local JPEG");
    observed = state();
    require(observed["sessions"] == sessionsBeforeResume && observed["thumbnail_puts"] == 1 &&
            observed["parts"].size() == 3 && observed["original_bytes_match"] == true,
            "large original resumed with duplicate thumbnail or changed original bytes");
    const Call link = request(author, MAI_CLOUD_DRIVE_THUMBNAIL_LINK,
        R"({"video_id":"123e4567-e89b-42d3-a456-426614174000"})");
    require(link.status == MAI_CLOUD_DRIVE_OK && link.body.find("x-oss-process") == std::string::npos,
            "associated JPEG read reused the oversized-original OSS processing URL");
    writeJpeg(jpeg);

    setCase("lose_complete_reply");
    const std::string lostCheckpoint = directory + "/thumbnail-lost-complete.maicloud.json";
    const Call lost = publish(author, lostCheckpoint);
    require(lost.status == MAI_CLOUD_DRIVE_NETWORK_ERROR && exists(lostCheckpoint),
            "lost thumbnail completion did not retain resumable state");
    observed = state();
    require(observed["thumbnail_status"] == "ready" && observed["parts"].empty(),
            "lost thumbnail response sent original bytes before a durable receipt");
    const unsigned lostSessions = observed["sessions"].get<unsigned>();
    require(std::remove(thumbnailPath.c_str()) == 0, "could not remove owned committed JPEG");
    require(publish(author, lostCheckpoint).status == MAI_CLOUD_DRIVE_OK && !exists(lostCheckpoint),
            "lost completion did not recover from server ready without its local JPEG");
    observed = state();
    require(observed["sessions"] == lostSessions && observed["thumbnail_puts"] == 1,
            "lost thumbnail completion created a duplicate upload");
    writeJpeg(jpeg);

    setCase("fail_complete_before");
    const std::string changedCheckpoint = directory + "/thumbnail-fingerprint.maicloud.json";
    require(publish(author, changedCheckpoint).status == MAI_CLOUD_DRIVE_HTTP_ERROR &&
            exists(changedCheckpoint), "thumbnail retry fixture failed before its checkpoint");
    observed = state();
    const unsigned fingerprintSessions = observed["sessions"].get<unsigned>();
    require(observed["thumbnail_status"] == "uploading" && observed["thumbnail_puts"] == 1,
            "fingerprint fixture was not paused at uncommitted thumbnail state");
    // Byte 24 is inside this owned JPEG's COM payload; changing it preserves
    // encoded geometry and length while changing the bound content fingerprint.
    require(static_cast<unsigned char>(jpeg[20]) == 0xff &&
            static_cast<unsigned char>(jpeg[21]) == 0xfe,
            "owned JPEG comment fixture layout changed");
    replaceByte(thumbnailPath, char(jpeg[24] ^ 1), 24);
    require(publish(author, changedCheckpoint).status == MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH,
            "changed JPEG content reused the bound thumbnail checkpoint");
    require(state()["sessions"] == fingerprintSessions && state()["parts"].empty(),
            "thumbnail fingerprint mismatch initialized or uploaded an original");
    writeJpeg(jpeg);
    setCase("");
    require(publish(author, changedCheckpoint).status == MAI_CLOUD_DRIVE_OK,
            "original JPEG could not resume its existing multipart identity");

    for (const char* bad : {"bad_geometry", "bad_size"}) {
        setCase(bad);
        const std::string checkpoint = directory + "/" + bad + ".maicloud.json";
        require(publish(author, checkpoint).status == MAI_CLOUD_DRIVE_INVALID_RESPONSE &&
                !exists(checkpoint), "wrong thumbnail init geometry was accepted");
        observed = state();
        require(observed["status"] == "deleted" && observed["thumbnail_puts"] == 0,
                "malformed thumbnail receipt left a remote reservation or sent bytes");
    }
    setCase("");
    const unsigned beforeInvalid = state()["sessions"].get<unsigned>();
    const std::string invalidCheckpoint = directory + "/invalid-jpeg.maicloud.json";
    writeJpeg(std::string(2'000'001, 'x'));
    require(publish(author, invalidCheckpoint).status == MAI_CLOUD_DRIVE_FILE_ERROR &&
            !exists(invalidCheckpoint), "oversized JPEG reached remote initialization");
    std::string tooWide = jpeg;
    const size_t frame = tooWide.find(std::string("\xff\xc0", 2));
    require(frame != std::string::npos && frame + 8 < tooWide.size(), "owned JPEG lost its SOF");
    tooWide[frame + 7] = 1;
    tooWide[frame + 8] = 65;  // Width 321, above the host thumbnail contract.
    writeJpeg(tooWide);
    require(publish(author, invalidCheckpoint).status == MAI_CLOUD_DRIVE_FILE_ERROR &&
            state()["sessions"] == beforeInvalid, "over-width JPEG reached remote initialization");
    writeJpeg(jpeg);

    MaiCloudDriveOptions legacyOptions = author;
    legacyOptions.cloud_drive_thumbnail_path_utf8 = nullptr;
    std::string legacyBytes = "owned legacy small image";
    MaiCloudDriveSource legacy{"content://owned/legacy.heic", uint64_t(legacyBytes.size()),
        readMemoryAt, &legacyBytes};
    const std::string legacyCheckpoint = directory + "/legacy-image.maicloud.json";
    auto legacyPublish = [&](const MaiCloudDriveOptions& options, MaiCloudDriveProgress progress) {
        MaiCloudDriveResult raw{};
        mai_cloud_drive_upload_resumable_source(&options, &legacy, legacyCheckpoint.c_str(),
            "legacy.heic", "image/heic", nullptr, progress, nullptr, &raw);
        return take(&raw);
    };
    require(legacyPublish(legacyOptions, cancelBeforeOriginalPart).status == MAI_CLOUD_DRIVE_CANCELED &&
            !nlohmann::json::parse(readFile(legacyCheckpoint)).contains("thumbnail"),
            "legacy image did not keep a version-1 checkpoint without a thumbnail");
    require(legacyPublish(author, nullptr).status == MAI_CLOUD_DRIVE_OK &&
            state()["thumbnail_size"] == 0,
            "new host option changed the geometry of a legacy thumbnail-free checkpoint");

    setCase("unexpected_thumbnail");
    const std::string unexpectedCheckpoint = directory + "/unexpected-thumbnail.maicloud.json";
    MaiCloudDriveResult unexpectedRaw{};
    mai_cloud_drive_upload_resumable_source(&legacyOptions, &legacy, unexpectedCheckpoint.c_str(),
        "legacy.heic", "image/heic", nullptr, nullptr, nullptr, &unexpectedRaw);
    const Call unexpected = take(&unexpectedRaw);
    require(unexpected.status == MAI_CLOUD_DRIVE_INVALID_RESPONSE && !exists(unexpectedCheckpoint),
            "unexpected companion response was accepted or wrote an unrelated checkpoint");
    require(state()["status"] == "deleted" && state()["parts"].empty(),
            "unexpected companion response leaked its newly created main reservation");
    setCase("original_fits");
    writeJpeg(jpeg);
    const auto fits = publish(author, directory + "/original-fits.maicloud.json");
    require(fits.status == MAI_CLOUD_DRIVE_OK && state()["status"] == "ready",
            "optional thumbnail consumed space needed for the original");
    std::cout << "cloud thumbnail init/first/cancel/resume/identity/legacy passed\n";
}

}  // namespace

int main(int argc, char** argv) {
    require(argc == 5 || argc == 6, "expected endpoint, certificate, unrelated certificate, directory");
    require(mai_cloud_drive_folder_name_valid("Travel") == 1 &&
            mai_cloud_drive_folder_name_valid("\xe6\x97\x85\xe8\xa1\x8c \xf0\x9f\x8c\x8d") == 1,
            "folder validation rejected a valid Unicode name");
    for (const char* invalid : {"\xc2\xa0" "Travel", "Travel\xe3\x80\x80",
            "Travel\xef\xbb\xbf", "Trip\xc2\x85" "File", "Trip\xe2\x80\xa8" "File",
            "Trip\xe2\x80\xa9" "File", "bad\xc0\xaf", "bad\xed\xa0\x80",
            "bad\xf4\x90\x80\x80", "bad\xf0\x9f\x8c"})
        require(mai_cloud_drive_folder_name_valid(invalid) == 0,
                "folder validation accepted Unicode controls, edge spaces or invalid UTF-8");
    MaiCloudDriveMediaInfo media{};
    require(mai_cloud_drive_media_info("Holiday.MOV", &media) == 1 &&
            std::strcmp(media.content_type_utf8, "video/quicktime") == 0 &&
            std::strcmp(media.media_type_utf8, "video") == 0 &&
            media.max_size_bytes > 20'000'000'000,
            "cloud video policy should use account quota");
    for (const auto& fixture : {
             std::pair<const char*, const char*>{"a.jpg", "image/jpeg"},
             {"a.JPEG", "image/jpeg"}, {"a.png", "image/png"},
             {"a.WEBP", "image/webp"}, {"a.heic", "image/heic"}}) {
        require(mai_cloud_drive_media_info(fixture.first, &media) == 1 &&
                std::strcmp(media.content_type_utf8, fixture.second) == 0 &&
                std::strcmp(media.media_type_utf8, "image") == 0 &&
                media.max_size_bytes > 20'000'000'000,
                "private image policy should use cloud quota");
    }
    for (const char* invalid : {".png", "../a.png", "dir/a.jpg", "a.gif", " a.png"})
        require(mai_cloud_drive_media_info(invalid, &media) == 0,
                "shared image classifier accepted an invalid name");
    for (const auto& fixture : {
             std::pair<const char*, const char*>{"voice.m4a", "audio/mp4"},
             {"sample.gif", "image/gif"},
             {"report.pdf", "application/octet-stream"}}) {
        require(mai_session_attachment_media_info(fixture.first, &media) == 1 &&
                std::strcmp(media.content_type_utf8, fixture.second) == 0,
                "Session attachment classifier returned wrong MIME");
    }
    require(mai_session_attachment_media_info("../report.pdf", &media) == 0 &&
            mai_session_attachment_media_info("CON.pdf", &media) == 0 &&
            mai_session_attachment_media_info("bad?.jpg", &media) == 0 &&
            mai_cloud_drive_media_info("report.pdf", &media) == 0,
            "Session files leaked into personal cloud drive formats");
    require(mai_session_attachment_media_info("clip.mov", &media) == 1 &&
                media.max_size_bytes == 2'000'000'000,
            "cloud video expansion must preserve the Session video limit");
    require(mai_session_attachment_media_info("photo.png", &media) == 1 &&
                media.max_size_bytes == 20'000'000,
            "cloud image expansion must preserve the Session image limit");
    const std::string endpoint = argv[1];
    const std::string ca = readFile(argv[2]);
    const std::string unrelatedCa = readFile(argv[3]);
    const std::string filePath = std::string(argv[4]) + "/holiday.mov";
    const std::string checkpoint = std::string(argv[4]) + "/holiday.maicloud.json";
    std::string contents(size_t(kPartBytes * 2 + 4096), 'v');
    {
        std::ofstream file(filePath, std::ios::binary);
        file.write(contents.data(), std::streamsize(contents.size()));
    }
    require(readFile(filePath) == contents, "test video was not created");

    const std::string authBase = endpoint + "/auth";
    MaiCloudDriveOptions author{};
    author.auth_base_url_utf8 = authBase.c_str();
    author.account_token_utf8 = "author-token";
    author.ca_pem = ca.data();
    author.ca_pem_length = ca.size();
    author.proxy_url_utf8 = "";
    author.signed_upload_host_suffix_utf8 = "localhost";
    author.connect_timeout_ms = 2000;
    author.transfer_timeout_ms = 5000;
    int selectedRoutes = 0;
    author.first_party_route_selector = rejectFirstPartyRoute;
    author.first_party_route_context = &selectedRoutes;
    MaiCloudDriveOptions viewer = author;
    viewer.account_token_utf8 = "viewer-token";
    if (argc == 6) {
        const std::string mode = argv[5];
        if (mode == "--thumbnail")
            associatedThumbnailCases(author, endpoint, argv[2], argv[4]);
        else {
            require(mode == "--temporary" || mode == "--temporary-latency", "unknown fixture mode");
            temporaryImages(author, endpoint, argv[2], argv[4], mode == "--temporary-latency");
        }
        return 0;
    }

    // Thumbnail options belong only to personal cloud images. Reject before
    // even reading a video/Session source, not after a remote reservation.
    MaiCloudDriveOptions wrongThumbnail = author;
    wrongThumbnail.cloud_drive_thumbnail_path_utf8 = "invalid-thumbnail.jpg";
    MaiCloudDriveSource neverRead{"thumbnail-guard", 1, nonSeekableRead, nullptr};
    require(uploadSource(wrongThumbnail, neverRead, checkpoint).status ==
                MAI_CLOUD_DRIVE_INVALID_ARGUMENT,
            "video accepted the cloud-image thumbnail option before source read");

    require(request(viewer, MAI_CLOUD_DRIVE_LIST_VIDEOS).body.find("\"videos\":[]") !=
            std::string::npos, "other account saw an unuploaded video");
    require(selectedRoutes == 0, "local endpoint inherited first-party routing");
    require(!maiFirstPartyRoute::eligible("https://ichat.life.evil/api", true) &&
            !maiFirstPartyRoute::eligible("https://ichat.life/api", false),
            "third-party upload or deceptive hostname inherited account routing");
    MaiCloudDriveOptions blocked = author;
    blocked.auth_base_url_utf8 = "https://ichat.life/api";
    require(request(blocked, MAI_CLOUD_DRIVE_CREATE_FOLDER,
                    R"({"name":"route-test"})").status == MAI_CLOUD_DRIVE_NETWORK_ERROR &&
            selectedRoutes == 1,
            "unavailable route must block account writes before network transmission");
    require(request(author, MAI_CLOUD_DRIVE_LIST_VIDEOS,
                    R"({"before":"bad cursor!"})").status ==
                    MAI_CLOUD_DRIVE_INVALID_ARGUMENT,
            "unsafe cursor was sent to account service");
    MaiCloudDriveOptions insecure = author;
    insecure.auth_base_url_utf8 = "http://localhost:1234";
    require(request(insecure, MAI_CLOUD_DRIVE_LIST_VIDEOS).status ==
            MAI_CLOUD_DRIVE_INVALID_ARGUMENT,
            "insecure account URL was accepted");
    MaiCloudDriveOptions wrongCa = author;
    wrongCa.ca_pem = unrelatedCa.data();
    wrongCa.ca_pem_length = unrelatedCa.size();
    require(request(wrongCa, MAI_CLOUD_DRIVE_LIST_VIDEOS).status ==
            MAI_CLOUD_DRIVE_NETWORK_ERROR,
            "TLS request accepted unrelated certificate");

    const Call canceled = upload(author, filePath, checkpoint, cancelOnSecondPart);
    require(canceled.status == MAI_CLOUD_DRIVE_CANCELED,
            "second-part cancellation did not stop upload");
    require(exists(checkpoint), "cancellation discarded resumable checkpoint");
    MaiCloudDriveResult localTasks{};
    mai_cloud_drive_list_local_checkpoints(argv[4], &localTasks);
    const Call taskList = take(&localTasks);
    const auto listed = nlohmann::json::parse(taskList.body, nullptr, false);
    require(taskList.status == MAI_CLOUD_DRIVE_OK &&
            listed.is_object() && listed.contains("uploads") &&
            listed["uploads"].is_array() && listed["uploads"].size() == 1 &&
            listed["uploads"][0].value("name", std::string()) == "Holiday.MOV" &&
            listed["uploads"][0].value("source_id", std::string()) == filePath &&
            taskList.body.find("author-token") == std::string::npos &&
            taskList.body.find("upload_url") == std::string::npos,
            "restart task list lost source or exposed a credential");
    const std::string afterCancel = getState(endpoint, argv[2]);
    require(afterCancel.find("\"sessions\":1") != std::string::npos &&
            afterCancel.find("\"parts\":[1]") != std::string::npos,
            "first OSS part was not retained for resume");

    replaceByte(filePath, 'x');
    require(upload(author, filePath, checkpoint).status ==
            MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH,
            "changed file reused an unrelated multipart session");
    replaceByte(filePath, 'v');
    std::vector<uint64_t> progress;
    MaiCloudDriveOptions completionDefaults = author;
    completionDefaults.transfer_timeout_ms = 0;
    const Call completed = upload(completionDefaults, filePath, checkpoint,
                                  reportProgress, &progress);
    require(completed.status == MAI_CLOUD_DRIVE_OK && completed.httpStatus == 200 &&
            completed.body.find("\"status\":\"ready\"") != std::string::npos,
            "resume did not finish the video");
    require(!progress.empty() && progress.front() == kPartBytes &&
            progress.back() == contents.size(),
            "resumed progress did not include completed first part");
    require(!exists(checkpoint), "successful completion retained checkpoint");
    mai_cloud_drive_list_local_checkpoints(argv[4], &localTasks);
    require(take(&localTasks).body.find("\"uploads\":[]") != std::string::npos,
            "finished upload remained in restart task list");
    require(readFile(filePath) == contents, "upload modified the local source");
    const std::string finalState = getState(endpoint, argv[2]);
    require(finalState.find("\"sessions\":1") != std::string::npos &&
            finalState.find("\"oss_authorization\":0") != std::string::npos &&
            finalState.find("\"parts\":[1,2,3]") != std::string::npos,
            "resume created extra session, leaked token, or omitted a part");

    const std::string id = "123e4567-e89b-42d3-a456-426614174000";
    const std::string target = "{\"video_id\":\"" + id + "\"}";
    require(request(author, MAI_CLOUD_DRIVE_LIST_VIDEOS).body.find("Holiday.MOV") !=
            std::string::npos, "owner list omitted uploaded MOV");
    require(request(viewer, MAI_CLOUD_DRIVE_LIST_VIDEOS).body.find(id) ==
            std::string::npos, "private video appeared in another account");
    require(request(viewer, MAI_CLOUD_DRIVE_PLAY_LINK, target.c_str()).httpStatus == 404,
            "viewer obtained another account's play URL");
    require(request(author, MAI_CLOUD_DRIVE_PLAY_LINK, target.c_str()).body.find(
            "https://localhost:") != std::string::npos,
            "owner did not receive short-lived HTTPS play URL");
    const std::string originalPath = std::string(argv[4]) + "/downloaded-original.mov";
    const std::string downloadArguments = nlohmann::json{
        {"media_id", id}, {"output_path", originalPath}}.dump();
    require(request(viewer, MAI_CLOUD_DRIVE_DOWNLOAD_MEDIA, downloadArguments.c_str()).httpStatus == 404 &&
            !exists(originalPath), "download crossed the account boundary");
    const Call downloaded = request(author, MAI_CLOUD_DRIVE_DOWNLOAD_MEDIA, downloadArguments.c_str());
    require(downloaded.status == MAI_CLOUD_DRIVE_OK && readFile(originalPath) == contents,
            "downloaded cloud original differs from uploaded bytes");
    const auto receipt = nlohmann::json::parse(downloaded.body);
    require(receipt["downloaded"] == true && receipt["path"] == originalPath &&
            receipt["size_bytes"] == readFile(originalPath).size() &&
            !receipt.contains("read_url") && downloaded.body.find("signature") == std::string::npos &&
            downloaded.body.find("author-token") == std::string::npos,
            "download receipt leaked access details or reported incorrect bytes");
    require(request(author, MAI_CLOUD_DRIVE_DOWNLOAD_MEDIA, downloadArguments.c_str()).status ==
                MAI_CLOUD_DRIVE_FILE_ERROR && readFile(originalPath) == contents,
            "download replaced an existing local original");
    require(request(author, MAI_CLOUD_DRIVE_DOWNLOAD_MEDIA,
        R"({"media_id":"123e4567-e89b-42d3-a456-426614174000","output_path":"relative.mov"})").status ==
                MAI_CLOUD_DRIVE_INVALID_ARGUMENT, "ordinary download accepted an unbound relative path");
    require(request(author, MAI_CLOUD_DRIVE_CREATE_FOLDER,
                    R"({"name":"../bad"})").status == MAI_CLOUD_DRIVE_INVALID_ARGUMENT,
            "unsafe folder name was sent over the network");
    const Call folderCreated = request(author, MAI_CLOUD_DRIVE_CREATE_FOLDER,
                                       R"({"name":"Trips"})");
    require(folderCreated.status == MAI_CLOUD_DRIVE_OK && folderCreated.httpStatus == 201,
            "folder creation failed");
    const std::string folderId = nlohmann::json::parse(folderCreated.body).at("id");
    const std::string folderTarget = nlohmann::json{{"folder_id", folderId}}.dump();
    for (const char* fault : {"missing_created", "string_created", "negative_updated"}) {
        getState(endpoint, argv[2], (std::string("/test/folder-response?case=") + fault).c_str());
        require(request(author, MAI_CLOUD_DRIVE_LIST_FOLDERS).status == MAI_CLOUD_DRIVE_INVALID_RESPONSE,
                "folder tree accepted invalid timestamp metadata");
        const std::string update = nlohmann::json{{"folder_id", folderId}, {"name", "Trips"}}.dump();
        require(request(author, MAI_CLOUD_DRIVE_UPDATE_FOLDER, update.c_str()).status ==
                    MAI_CLOUD_DRIVE_INVALID_RESPONSE,
                "folder update accepted invalid timestamp metadata");
    }
    getState(endpoint, argv[2], "/test/folder-response");
    const std::string childInput = nlohmann::json{{"name", "Camera"}, {"parent_id", folderId}}.dump();
    const Call childCreated = request(author, MAI_CLOUD_DRIVE_CREATE_FOLDER, childInput.c_str());
    require(childCreated.status == MAI_CLOUD_DRIVE_OK, "nested folder creation failed");
    const std::string childId = nlohmann::json::parse(childCreated.body).at("id");
    require(nlohmann::json::parse(request(author, MAI_CLOUD_DRIVE_LIST_FOLDERS).body)["folders"].size() == 2 &&
            nlohmann::json::parse(request(viewer, MAI_CLOUD_DRIVE_LIST_FOLDERS).body)["folders"].empty(),
            "folder tree lost nodes or leaked another account's metadata");
    const std::string rename = nlohmann::json{{"folder_id", folderId}, {"name", "Travel"}}.dump();
    require(request(author, MAI_CLOUD_DRIVE_UPDATE_FOLDER, rename.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "folder rename failed");
    require(request(viewer, MAI_CLOUD_DRIVE_DELETE_FOLDER, folderTarget.c_str()).httpStatus == 404,
            "other account deleted private folder");
    require(request(author, MAI_CLOUD_DRIVE_DELETE_FOLDER, folderTarget.c_str()).httpStatus == 409,
            "folder containing a child folder was deleted");
    const std::string move = nlohmann::json{{"media_id", id}, {"folder_id", childId}}.dump();
    for (const char* fault : {"missing_status", "wrong_status", "missing_name", "negative_size",
                             "wrong_content_type", "wrong_media_type", "missing_created"}) {
        getState(endpoint, argv[2], (std::string("/test/folder-response?case=") + fault).c_str());
        require(request(author, MAI_CLOUD_DRIVE_MOVE_MEDIA, move.c_str()).status ==
                    MAI_CLOUD_DRIVE_INVALID_RESPONSE,
                "media move accepted incomplete or invalid ready media metadata");
    }
    getState(endpoint, argv[2], "/test/folder-response");
    require(request(author, MAI_CLOUD_DRIVE_MOVE_MEDIA, move.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "media move into folder failed");
    const auto rootPage = nlohmann::json::parse(request(author, MAI_CLOUD_DRIVE_LIST_MEDIA,
                                                       R"({"folder_id":""})").body);
    const std::string childFilter = nlohmann::json{{"folder_id", childId}}.dump();
    const auto childPage = nlohmann::json::parse(request(author, MAI_CLOUD_DRIVE_LIST_MEDIA,
                                                        childFilter.c_str()).body);
    require(rootPage["videos"].empty() && childPage["videos"].size() == 1 &&
            rootPage["quota"]["used_bytes"] == contents.size() &&
            childPage["videos"][0]["folder_id"] == childId &&
            nlohmann::json::parse(request(author, MAI_CLOUD_DRIVE_LIST_MEDIA).body)["videos"].size() == 1,
            "folder filter lost root distinction, total quota or unfiltered compatibility");
    require(request(author, MAI_CLOUD_DRIVE_DELETE_FOLDER, childFilter.c_str()).httpStatus == 409,
            "nonempty media folder was deleted");
    const std::string renameInput = nlohmann::json{{"media_id", id}, {"name", "Renamed.mov"}}.dump();
    const auto renamed = request(author, MAI_CLOUD_DRIVE_RENAME_MEDIA, renameInput.c_str());
    require(renamed.status == MAI_CLOUD_DRIVE_OK, "file rename failed");
    const auto renamedBody = nlohmann::json::parse(renamed.body);
    require(renamedBody["name"] == "Renamed.mov" && renamedBody["folder_id"] == childId &&
            renamedBody["video_id"] == id && renamedBody["size_bytes"] == contents.size(),
            "rename changed media identity, placement or size");
    const auto renamedPage = nlohmann::json::parse(request(author, MAI_CLOUD_DRIVE_LIST_MEDIA,
                                                          childFilter.c_str()).body);
    require(renamedPage["videos"][0]["name"] == "Renamed.mov" &&
            renamedPage["quota"] == childPage["quota"] &&
            request(author, MAI_CLOUD_DRIVE_PLAY_LINK, target.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "renamed media was not listed or playable with unchanged quota");

    // Real ordinary search: nested path, name/type matching and owner isolation.
    const auto search = [&](const nlohmann::json& input, const MaiCloudDriveOptions& options) {
        const std::string arguments = input.dump();
        const Call found = request(options, MAI_CLOUD_DRIVE_SEARCH_MEDIA, arguments.c_str());
        require(found.status == MAI_CLOUD_DRIVE_OK, "cloud metadata search failed");
        return nlohmann::json::parse(found.body);
    };
    const auto named = search({{"query", "RENAMED.MOV"}, {"exact_name", true}}, author);
    require(named["search_complete"] == true && named["has_more"] == false &&
            named["matches"].size() == 1 && named["matches"][0]["media_id"] == id &&
            named["matches"][0]["cloud_path"] == "/Travel/Camera/Renamed.mov" &&
            named["matches"][0]["size_bytes"] == contents.size(),
            "search lost the candidate ID, nested path, size or case-insensitive exact match");
    require(search({{"query", "Renamed"}, {"exact_name", true}}, author)["matches"].empty() &&
            search({{"query", "renamed"}, {"media_type", "image"}}, author)["matches"].empty() &&
            search({{"query", "renamed"}, {"folder_id", ""}}, author)["matches"].empty() &&
            search({{"query", "renamed"}}, viewer)["matches"].empty(),
            "search ignored exact name, type, root scope or account isolation");
    require(request(author, MAI_CLOUD_DRIVE_SEARCH_MEDIA, R"({"query":" "})").status ==
                MAI_CLOUD_DRIVE_INVALID_ARGUMENT &&
            request(author, MAI_CLOUD_DRIVE_SEARCH_MEDIA, R"({"query":"x","owner":"other"})").status ==
                MAI_CLOUD_DRIVE_INVALID_ARGUMENT,
            "ordinary search accepted an invalid query or cross-account selector");
    auto* queryCancel = mai_cloud_drive_cancel_create();
    mai_cloud_drive_cancel_request(queryCancel);
    MaiCloudDriveResult canceledQuery{};
    mai_cloud_drive_request(&author, MAI_CLOUD_DRIVE_SEARCH_MEDIA, R"({"query":"renamed"})",
                            queryCancel, &canceledQuery);
    require(canceledQuery.status == MAI_CLOUD_DRIVE_CANCELED, "canceled search returned candidates");
    mai_cloud_drive_result_free(&canceledQuery);
    mai_cloud_drive_cancel_destroy(queryCancel);

    // A target beyond page one must be found, and duplicate names keep distinct IDs/paths.
    getState(endpoint, argv[2], "/test/search?case=duplicates");
    const auto duplicates = search({{"query", "草棚"}, {"media_type", "video"}}, author);
    require(duplicates["search_complete"] == true && duplicates["scanned_count"] == 52 &&
            duplicates["matches"].size() == 2 &&
            duplicates["matches"][0]["media_id"] != duplicates["matches"][1]["media_id"] &&
            duplicates["matches"][0]["folder_path"] == "/Travel/Camera" &&
            duplicates["matches"][1]["folder_path"] == "/",
            "search missed an older page or arbitrarily collapsed duplicate filenames");
    require(search({{"query", "草棚"}, {"folder_id", childId}}, author)["matches"].size() == 1,
            "search ignored the requested folder");
    getState(endpoint, argv[2], "/test/search?case=many");
    const auto firstMatches = search({{"query", "candidate"}}, author);
    const auto laterMatches = search({{"query", "candidate"}, {"before", firstMatches["next_cursor"]}}, author);
    require(firstMatches["has_more"] == true && firstMatches["matches"].size() == 99 &&
            laterMatches["search_complete"] == true && laterMatches["matches"].size() == 5 &&
            firstMatches["matches"].back()["media_id"] != laterMatches["matches"].front()["media_id"],
            "search continuation lost or repeated a partially consumed source page");
    getState(endpoint, argv[2], "/test/search?case=nohit");
    const auto partialEmpty = search({{"query", "last-page-match"}}, author);
    require(partialEmpty["matches"].empty() && partialEmpty["has_more"] == true &&
            partialEmpty["search_complete"] == false && partialEmpty["scanned_count"] == 1000 &&
            search({{"query", "last-page-match"}, {"before", partialEmpty["next_cursor"]}}, author)
                ["matches"].size() == 1,
            "an empty bounded search incorrectly claimed no file exists");
    getState(endpoint, argv[2], "/test/search?case=leak");
    const std::string safeSearch = search({{"query", "safe"}}, author).dump();
    require(safeSearch.find("read_url") == std::string::npos &&
            safeSearch.find("object_key") == std::string::npos && safeSearch.find("signature") == std::string::npos,
            "search leaked internal storage information");
    for (const char* fault : {"cycle", "malformed"}) {
        getState(endpoint, argv[2], (std::string("/test/search?case=") + fault).c_str());
        require(request(author, MAI_CLOUD_DRIVE_SEARCH_MEDIA, R"({"query":"x"})").status ==
                    MAI_CLOUD_DRIVE_INVALID_RESPONSE,
                "search accepted a repeated cursor or malformed media metadata");
    }
    getState(endpoint, argv[2], "/test/search");
    require(request(viewer, MAI_CLOUD_DRIVE_RENAME_MEDIA, renameInput.c_str()).httpStatus == 404,
            "another account renamed private media");
    const std::string changedExtension = nlohmann::json{{"media_id", id}, {"name", "Renamed.mp4"}}.dump();
    require(request(author, MAI_CLOUD_DRIVE_RENAME_MEDIA, changedExtension.c_str()).httpStatus == 400 &&
            request(author, MAI_CLOUD_DRIVE_LIST_MEDIA).body.find("Renamed.mov") != std::string::npos,
            "rename converted the extension or partially changed a rejected name");
    require(request(author, MAI_CLOUD_DRIVE_RENAME_MEDIA,
                    R"({"media_id":"123e4567-e89b-42d3-a456-426614174000","name":"../unsafe.mov"})").status ==
                MAI_CLOUD_DRIVE_INVALID_ARGUMENT, "unsafe rename filename reached account API");
    const std::string moveRoot = nlohmann::json{{"media_id", id}, {"folder_id", ""}}.dump();
    require(request(author, MAI_CLOUD_DRIVE_MOVE_MEDIA, moveRoot.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "media move to root failed");
    const std::string reparent = nlohmann::json{{"folder_id", childId}, {"parent_id", ""}}.dump();
    require(request(author, MAI_CLOUD_DRIVE_UPDATE_FOLDER, reparent.c_str()).status == MAI_CLOUD_DRIVE_OK &&
            request(author, MAI_CLOUD_DRIVE_DELETE_FOLDER, childFilter.c_str()).status == MAI_CLOUD_DRIVE_OK &&
            request(author, MAI_CLOUD_DRIVE_DELETE_FOLDER, folderTarget.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "folder reparent or empty folder deletion failed");
    require(request(viewer, MAI_CLOUD_DRIVE_DELETE_VIDEO, target.c_str()).httpStatus == 404,
            "viewer deleted another account's video");
    require(request(author, MAI_CLOUD_DRIVE_DELETE_VIDEO, target.c_str()).status ==
            MAI_CLOUD_DRIVE_OK, "owner could not delete private video");
    require(request(author, MAI_CLOUD_DRIVE_LIST_VIDEOS).body.find(id) ==
            std::string::npos, "deleted video remained in owner list");

    const auto beforeOversize = nlohmann::json::parse(getState(endpoint, argv[2]));
    unsigned oversizedReads = 0;
    MaiCloudDriveSource oversizedVideo{"content://owned/too-large.mov",UINT64_MAX,
        nonSeekableRead,&oversizedReads};
    require(uploadSource(author, oversizedVideo, checkpoint).status == MAI_CLOUD_DRIVE_INVALID_ARGUMENT &&
            oversizedReads == 0 && !exists(checkpoint),
            "video beyond OSS capacity was read or initialized before policy rejection");
    require(nlohmann::json::parse(getState(endpoint, argv[2]))["sessions"] == beforeOversize["sessions"],
            "oversized virtual video reached the upload service");

    const std::string uriCheckpoint = std::string(argv[4]) + "/uri.maicloud.json";
    MaiCloudDriveSource nonSeekable{
        "content://test.provider/Holiday.MOV", uint64_t(contents.size()),
        nonSeekableRead, nullptr};
    require(uploadSource(author, nonSeekable, uriCheckpoint).status ==
            MAI_CLOUD_DRIVE_SOURCE_NOT_SEEKABLE && !exists(uriCheckpoint),
            "non-seekable source started a cloud session instead of requesting staging");
    MaiCloudDriveSource uriSource{
        "content://test.provider/Holiday.MOV", uint64_t(contents.size()),
        readMemoryAt, &contents};
    require(uploadSource(author, uriSource, uriCheckpoint, cancelOnSecondPart).status ==
            MAI_CLOUD_DRIVE_CANCELED && exists(uriCheckpoint),
            "direct random-access source did not retain checkpoint on pause");
    mai_cloud_drive_list_local_checkpoints(argv[4], &localTasks);
    require(take(&localTasks).body.find("content://test.provider/Holiday.MOV") !=
            std::string::npos, "restart task lost durable provider source ID");
    MaiCloudDriveOptions retained = author;
    retained.retain_completed_checkpoint = 1;
    retained.transfer_timeout_ms = 1000;
    require(uploadSource(retained, uriSource, uriCheckpoint).status ==
            MAI_CLOUD_DRIVE_NETWORK_ERROR && exists(uriCheckpoint),
            "explicit one-second completion timeout did not retain checkpoint");
    retained.transfer_timeout_ms = 5000;
    require(uploadSource(retained, uriSource, uriCheckpoint).status ==
            MAI_CLOUD_DRIVE_OK && exists(uriCheckpoint) &&
            readFile(uriCheckpoint).find("\"completed\":true") != std::string::npos,
            "host-owned completion did not persist its checkpoint receipt");
    const std::string afterRetained = getState(endpoint, argv[2]);
    // Simulate a kill after the account service committed the video but before
    // the local completion bit was persisted. The same checkpoint must settle
    // that upload, never reserve a second video.
    std::string interruptedReceipt = readFile(uriCheckpoint);
    const std::string marker = "\"completed\":true";
    const size_t markerAt = interruptedReceipt.find(marker);
    require(markerAt != std::string::npos, "missing durable completion marker");
    interruptedReceipt.replace(markerAt, marker.size(), "\"completed\":false");
    {
        std::ofstream interrupted(uriCheckpoint, std::ios::binary | std::ios::trunc);
        interrupted << interruptedReceipt;
    }
    require(uploadSource(retained, uriSource, uriCheckpoint).status ==
            MAI_CLOUD_DRIVE_OK &&
            readFile(uriCheckpoint).find(marker) != std::string::npos &&
            getState(endpoint, argv[2]) == afterRetained,
            "restart from completed checkpoint created a duplicate session");
    require(std::remove(uriCheckpoint.c_str()) == 0,
            "host could not acknowledge its durable completion receipt");

    const std::string staged = std::string(argv[4]) + "/staged.mov";
    SequentialSource stream{&contents, 0};
    MaiCloudDriveResult stageResult{};
    mai_cloud_drive_stage_stream(staged.c_str(), contents.size(), readSequential,
        &stream, nullptr, cancelStage, nullptr, &stageResult);
    require(stageResult.status == MAI_CLOUD_DRIVE_CANCELED && !exists(staged) &&
            !exists(staged + ".maicloud-part"),
            "canceled stream staging left partial media on disk");
    mai_cloud_drive_result_free(&stageResult);
    stream.offset = 0;
    mai_cloud_drive_stage_stream(staged.c_str(), contents.size(), readSequential,
        &stream, nullptr, nullptr, nullptr, &stageResult);
    require(stageResult.status == MAI_CLOUD_DRIVE_OK &&
            readFile(staged) == contents,
            "non-seekable fallback did not atomically stage exact media bytes");
    mai_cloud_drive_result_free(&stageResult);

    const std::string cancelCompleteCheckpoint =
        std::string(argv[4]) + "/cancel-complete.maicloud.json";
    const unsigned priorCompletes = completeCalls(
        getState(endpoint, argv[2], "/test/complete-calls"));
    MaiCloudDriveCancel* completeCancel = mai_cloud_drive_cancel_create();
    require(completeCancel != nullptr, "could not allocate completion cancel token");
    std::atomic_bool sawComplete{false};
    std::thread cancelWhenCompleting([&] {
        for (unsigned attempt = 0; attempt < 200; ++attempt) {
            if (completeCalls(getState(endpoint, argv[2],
                                       "/test/complete-calls")) > priorCompletes) {
                sawComplete.store(true);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        mai_cloud_drive_cancel_request(completeCancel);
    });
    const Call canceledComplete = uploadSource(author, uriSource,
        cancelCompleteCheckpoint, nullptr, nullptr, completeCancel);
    cancelWhenCompleting.join();
    mai_cloud_drive_cancel_destroy(completeCancel);
    require(sawComplete.load() &&
            canceledComplete.status == MAI_CLOUD_DRIVE_CANCELED &&
            exists(cancelCompleteCheckpoint),
            "cancel during completion did not keep a resumable checkpoint");
    require(uploadSource(author, uriSource, cancelCompleteCheckpoint).status ==
            MAI_CLOUD_DRIVE_OK && !exists(cancelCompleteCheckpoint),
            "canceled completion could not settle on restart");

    require(upload(author, filePath, checkpoint, cancelOnSecondPart).status ==
            MAI_CLOUD_DRIVE_CANCELED && exists(checkpoint),
            "second unfinished session did not retain checkpoint");
    MaiCloudDriveResult aborted{};
    mai_cloud_drive_abort_resumable(&author, checkpoint.c_str(), nullptr, &aborted);
    require(aborted.status == MAI_CLOUD_DRIVE_OK &&
            !exists(checkpoint) &&
            std::string(aborted.response_json_utf8).find("\"status\":\"deleted\"") !=
                std::string::npos,
            "explicit discard did not remove both session and local checkpoint");
    mai_cloud_drive_result_free(&aborted);

    const std::string imagePath = std::string(argv[4]) + "/cover.png";
    const std::string imageCheckpoint =
        std::string(argv[4]) + "/cover.maicloud.json";
    {
        std::ofstream image(imagePath, std::ios::binary);
        image << "image bytes for resumable transport";
    }
    MaiCloudDriveResult imageResult{};
    mai_cloud_drive_upload_resumable(&author, imagePath.c_str(),
        imageCheckpoint.c_str(), "Cover.PNG", "image/png", nullptr,
        nullptr, nullptr, &imageResult);
    const Call uploadedImage = take(&imageResult);
    require(uploadedImage.status == MAI_CLOUD_DRIVE_OK &&
            uploadedImage.body.find("\"media_type\":\"image\"") !=
                std::string::npos && !exists(imageCheckpoint),
            "image did not use the shared resumable upload path");
    require(request(author, MAI_CLOUD_DRIVE_LIST_MEDIA).body.find(
            "\"media_type\":\"image\"") != std::string::npos,
            "owner image was missing from media list");
    require(request(viewer, MAI_CLOUD_DRIVE_THUMBNAIL_LINK,
                    target.c_str()).httpStatus == 404,
            "other account obtained a private thumbnail URL");
    const Call thumbnail = request(author, MAI_CLOUD_DRIVE_THUMBNAIL_LINK,
                                   target.c_str());
    require(thumbnail.status == MAI_CLOUD_DRIVE_OK &&
            thumbnail.body.find("x-oss-process=image/resize") !=
                std::string::npos,
            "owner did not receive a short-lived thumbnail URL");
    require(request(author, MAI_CLOUD_DRIVE_DELETE_MEDIA,
                    target.c_str()).status == MAI_CLOUD_DRIVE_OK,
            "owner could not delete private image");

    const auto beforeOversizedImage = nlohmann::json::parse(getState(endpoint, argv[2]));
    unsigned oversizedImageReads = 0;
    MaiCloudDriveSource oversizedImage{"content://owned/too-large.png",UINT64_MAX,
        nonSeekableRead,&oversizedImageReads};
    mai_cloud_drive_upload_resumable_source(&author, &oversizedImage,
        imageCheckpoint.c_str(), "too-large.png", "image/png", nullptr,
        nullptr, nullptr, &imageResult);
    require(imageResult.status == MAI_CLOUD_DRIVE_INVALID_ARGUMENT && oversizedImageReads == 0 &&
            !exists(imageCheckpoint), "image beyond OSS capacity was read before policy rejection");
    require(nlohmann::json::parse(getState(endpoint, argv[2]))["sessions"] == beforeOversizedImage["sessions"],
            "oversized virtual image reached the upload service");
    mai_cloud_drive_result_free(&imageResult);

    const std::string documentPath = std::string(argv[4]) + "/notes.pdf";
    const std::string documentCheckpoint = std::string(argv[4]) +
        "/notes.maicloud.json";
    {
        std::ofstream document(documentPath, std::ios::binary);
        // Two complete parts plus a distinct short tail catch reordered or
        // truncated Session transfers independently of personal drive tests.
        document << std::string(kPartBytes, 'a') << std::string(kPartBytes, 'b')
                 << "Session attachment transport fixture";
    }
    MaiCloudDriveOptions session = author;
    session.owner_device_slot_utf8 = "mac";
    session.owner_login_session_id_utf8 = "login_a";
    session.session_id_utf8 = "session_a";
    MaiCloudDriveResult documentResult{};
    mai_cloud_drive_upload_resumable(&session, documentPath.c_str(),
        documentCheckpoint.c_str(), "notes.pdf", "application/octet-stream",
        nullptr, nullptr, nullptr, &documentResult);
    const Call uploadedDocument = take(&documentResult);
    require(uploadedDocument.status == MAI_CLOUD_DRIVE_OK &&
            uploadedDocument.body.find("\"room_key\":\"mac:session_a\"") !=
                std::string::npos && !exists(documentCheckpoint),
            "Session file did not upload through its separate route");
    const Call documentLink = request(session, MAI_CLOUD_DRIVE_PLAY_LINK,
                                      target.c_str());
    require(documentLink.status == MAI_CLOUD_DRIVE_OK &&
            documentLink.body.find("mac:session_a") != std::string::npos,
            "Session file could not refresh its signed read link");
    const auto link = nlohmann::json::parse(documentLink.body);
    const auto signedUrl = link.at("read_url").get<std::string>();
    const auto destination = std::string(argv[4]) + "/received-notes.pdf";
    MaiDownloadOptions receive{};
    receive.url_utf8 = signedUrl.c_str();
    receive.target_path_utf8 = destination.c_str();
    receive.ca_path_utf8 = argv[2];
    receive.proxy_url_utf8 = "";
    receive.max_bytes = link.at("size_bytes").get<uint64_t>();
    MaiDownloadResult received{};
    mai_download_file(&receive, nullptr, &received);
    require(received.status == MAI_DOWNLOAD_OK && received.bytes == receive.max_bytes &&
            received.bytes > 2 * kPartBytes && readFile(destination) == readFile(documentPath),
            "Session multipart attachment did not round-trip through its signed OSS link");
    require(request(session, MAI_SESSION_ATTACHMENT_CLEANUP_ROOM).status ==
            MAI_CLOUD_DRIVE_OK,
            "Session room cleanup did not reach the separate API");
    require(selectedRoutes == 1,
            "local cloud/OSS upload or download selected the first-party route");

    std::cout << "cloud drive local TLS media upload/cancel/resume/privacy passed\n";
    return 0;
}
