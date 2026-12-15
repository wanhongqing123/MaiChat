// 文件作用：连接 FFplay 播放内核与 iOS 图像、音频和控制事件的 C 接口。
// 连接 Swift 播放视图与 C++ FFplay 图形／音频引擎。
// 桥接函数负责播放命令、帧呈现和句柄生命周期，不持久化用户媒体。
#include "MaiFfplayIosBridge.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <strings.h>
#include <thread>

#include <os/log.h>

#include "../../../../Media/FfplayCompat/MaiFfplayEntry.h"
#include "../../../../Media/MaiGraphicsPresenter.h"
#include "../../../../Network/MaiCloudVod.h"

struct MaiFfplayIosSession {
    uint64_t viewId = 0;
    std::string path;
    MaiCloudVod* vod = nullptr; // Borrowed until the player worker has stopped.
    double speed = 1.0;
    int64_t startPositionUs = 0;
    MaiFfplayHost host{};
    std::thread worker;
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> finished{false};
    std::atomic<int> result{0};
    std::atomic<bool> firstFrameLogged{false};
    std::atomic<bool> firstFramePresented{false};
    std::atomic<uint64_t> presentedFrames{0};
    std::atomic<bool> hlgOutputRequested{false};
    MaiFfplayHdrSourceInfo sourceInfo{};
};

namespace {

bool presentVideo(void* user, const MaiVideoFrame* frame,
                  const MaiVideoSubtitle* subtitle) {
    auto* session = static_cast<MaiFfplayIosSession*>(user);
    const bool hlgFrame = frame && session->sourceInfo.hlg &&
        frame->format == MAI_VIDEO_PIXEL_P010 &&
        frame->color_space == MAI_VIDEO_COLOR_BT2020 &&
        frame->color_transfer == MAI_VIDEO_TRANSFER_HLG;
    if (hlgFrame && !session->hlgOutputRequested.exchange(true)) {
        const uint8_t* ambient = session->sourceInfo.has_ambient
                                     ? session->sourceInfo.ambient : nullptr;
        const uint32_t ambientSize = session->sourceInfo.has_ambient ? 8 : 0;
        if (!maiGraphicsPresenterSetHlgOutput(session->viewId, true, ambient, ambientSize))
            session->hlgOutputRequested = false;
    } else if (!hlgFrame && session->hlgOutputRequested.exchange(false)) {
        maiGraphicsPresenterSetHlgOutput(session->viewId, false, nullptr, 0);
    }
    const bool shown = maiGraphicsPresenterShowVideoFrameWithSubtitle(
        session->viewId, frame, subtitle, false);
    if (!shown) return false;
    if (frame) session->firstFramePresented.store(true, std::memory_order_release);
    const uint64_t count = ++session->presentedFrames;
#if !defined(NDEBUG)
    if (count % 100 == 0)
        std::fprintf(stderr, "[FFplayFrame] presented=%llu\n",
                     static_cast<unsigned long long>(count));
    if (frame && !session->firstFrameLogged.exchange(true)) {
        std::fprintf(stderr, "[FFplayFrame] %ux%u format=%d colorspace=%d range=%d\n",
                     frame->width, frame->height, static_cast<int>(frame->format),
                     static_cast<int>(frame->color_space), static_cast<int>(frame->color_range));
    }
#endif
    return true;
}

bool presentRgba(void* user, const uint8_t* pixels,
                 uint32_t width, uint32_t height, uint32_t stride) {
    auto* session = static_cast<MaiFfplayIosSession*>(user);
    if (session->hlgOutputRequested.exchange(false))
        maiGraphicsPresenterSetHlgOutput(session->viewId, false, nullptr, 0);
    const bool shown = maiGraphicsPresenterShowFrame(session->viewId, pixels,
                                                      width, height, stride, false);
    if (!shown) return false;
    session->firstFramePresented.store(true, std::memory_order_release);
    ++session->presentedFrames;
#if !defined(NDEBUG)
    if (!session->firstFrameLogged.exchange(true))
        std::fprintf(stderr, "[FFplayFrame] %ux%u format=RGBA8 stride=%u\n",
                     width, height, stride);
#endif
    return true;
}

int readVodAt(void* user, uint64_t offset, uint8_t* output, int capacity) {
    auto* session = static_cast<MaiFfplayIosSession*>(user);
    if (!session || !session->vod || !output || capacity <= 0) return -1;
    size_t bytes = 0;
    MaiCloudVodResult result{};
    return mai_cloud_vod_read_at(session->vod, offset, output,
                                static_cast<size_t>(capacity), &bytes, &result)
        ? static_cast<int>(bytes) : -1;
}

bool isWebInput(const std::string& input) {
    return !strncasecmp(input.c_str(), "http://", 7) ||
           !strncasecmp(input.c_str(), "https://", 8);
}

// Limit nested protocols to the transports used by the selected input.
// RTSP is a demuxer and negotiates RTP over TCP or UDP with the server.
std::string streamProtocols(const std::string& input) {
    if (isWebInput(input)) return "crypto,data,http,https,tls,tcp";
    if (!strncasecmp(input.c_str(), "rtsp://", 7)) return "rtsp,rtp,tcp,udp";
    if (!strncasecmp(input.c_str(), "rtmp://", 7)) return "rtmp,tcp";
    if (!strncasecmp(input.c_str(), "udp://", 6)) return "udp";
    if (!strncasecmp(input.c_str(), "ftp://", 6)) return "ftp,tcp";
    return {};
}

bool isPlaylist(const std::string& path) {
    const char* extension = std::strrchr(path.c_str(), '.');
    return extension && (!strcasecmp(extension, ".m3u8") || !strcasecmp(extension, ".m3u"));
}

// A local shortcut may point at a remote master. HLS expects each variant
// to be a media playlist, so opening that extra layer would reject the
// remote master. Only unwrap a single web playlist, never segments, keys,
// alternate audio tracks or multiple variants. FFplay still reads all media.
std::string singleWebPlaylist(const std::string& path) {
    std::ifstream file(path);
    std::string line, target;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line == "#EXTM3U" || line == "#EXT-X-ENDLIST" ||
            line.rfind("#EXT-X-STREAM-INF:", 0) == 0 || line.rfind("#EXTINF:", 0) == 0 ||
            line.rfind("#EXT-X-VERSION:", 0) == 0) continue;
        if (!target.empty() || !isWebInput(line) || line.find('\0') != std::string::npos ||
            !isPlaylist(line.substr(0, line.find_first_of("?#")))) return {};
        target = line;
    }
    return file.eof() ? target : std::string{};
}

MaiFfplayIosSession* startSession(uint64_t viewId, const char* path,
                                  MaiCloudVod* vod, double speed,
                                  int64_t startPositionUs) {
    if (!viewId || (!vod && (!path || !*path))) return nullptr;
    auto* session = new MaiFfplayIosSession;
    session->viewId = viewId;
    session->path = vod ? "maicloud-vod.mp4" : path;
    session->vod = vod;
    session->speed = speed;
    session->startPositionUs = startPositionUs;
    session->host.user_data = session;
    session->host.graphics_view_id = viewId;
    session->host.present_video = presentVideo;
    session->host.present_rgba = presentRgba;
    if (vod) {
        session->host.read_input_at = readVodAt;
        session->host.input_size_bytes = mai_cloud_vod_size(vod);
        if (session->host.input_size_bytes == 0) {
            delete session;
            return nullptr;
        }
    }
    try {
        session->worker = std::thread([session] {
            char name[] = "ffplay";
            char nativeRenderer[] = "-enable_vulkan";
            char hardwareDecode[] = "-hwaccel";
            char videoToolbox[] = "videotoolbox";
            std::string input = session->path;
            // Avoid duplicate playlist fetches and the non-interruptible
            // local HDR probe. Network streams use the ordinary FFplay path.
            auto protocols = session->vod ? std::string{} : streamProtocols(input);
            const bool playlist = !session->vod && input.find("://") == std::string::npos &&
                                  isPlaylist(input);
            if (playlist) {
                auto target = singleWebPlaylist(input);
                if (!target.empty()) {
                    input = std::move(target);
                    protocols = streamProtocols(input);
                } else {
                    // Only a local playlist can reference local segments.
                    protocols = "file,crypto,data,http,https,tls,tcp";
                }
            }
            const bool hdrProbed = session->vod
                ? maiFfplayProbeHdrSourceFromHost(&session->host, &session->sourceInfo)
                : (!playlist && input.find("://") == std::string::npos &&
                   maiFfplayProbeHdrSource(input.c_str(), &session->sourceInfo));
            if (session->stopRequested) {
                session->finished = true;
                return;
            }
            session->host.present_native_frames = hdrProbed &&
                session->sourceInfo.native_frame_eligible ? 1 : 0;
            if (session->vod) {
                os_log_info(OS_LOG_DEFAULT,
                            "[CloudVODHDR] native=%d hlg=%d ambient=%d",
                            session->host.present_native_frames,
                            session->sourceInfo.hlg, session->sourceInfo.has_ambient);
            }
            if (!protocols.empty()) {
                char option[] = "-protocol_whitelist";
                char rtspFlags[] = "-rtsp_flags";
                char preferTcp[] = "prefer_tcp";
                char* arguments[] = {name, option, &protocols[0], nullptr, nullptr, nullptr};
                int count = 3;
                // Prefer interleaved RTP, retaining UDP negotiation for cameras
                // which reject TCP. Never pass RTSP options to other demuxers.
                if (!strncasecmp(input.c_str(), "rtsp://", 7)) {
                    arguments[count++] = rtspFlags;
                    arguments[count++] = preferTcp;
                }
                arguments[count++] = &input[0];
                session->result = maiFfplayRunAtSpeed(&session->host, count, arguments,
                                                       session->speed, session->startPositionUs);
            } else if (session->host.present_native_frames) {
                char* arguments[] = {name, nativeRenderer, hardwareDecode,
                                     videoToolbox, &input[0]};
                session->result = maiFfplayRunAtSpeed(&session->host, 5, arguments,
                                                       session->speed,
                                                       session->startPositionUs);
                if (!session->stopRequested && session->presentedFrames == 0) {
                    if (session->hlgOutputRequested.exchange(false))
                        maiGraphicsPresenterSetHlgOutput(session->viewId, false, nullptr, 0);
                    session->host.present_native_frames = 0;
                    char* fallback[] = {name, &input[0]};
                    session->result = maiFfplayRunAtSpeed(&session->host, 2, fallback,
                                                           session->speed,
                                                           session->startPositionUs);
                }
            } else {
                char* arguments[] = {name, &input[0]};
                session->result = maiFfplayRunAtSpeed(&session->host, 2, arguments,
                                                       session->speed,
                                                       session->startPositionUs);
            }
            if (!session->stopRequested && session->presentedFrames == 0)
                session->result = -1;
            session->finished = true;
        });
    } catch (...) {
        delete session;
        return nullptr;
    }
    return session;
}

}  // namespace

extern "C" MaiFfplayIosSession* maiFfplayIosStartAtSpeed(uint64_t viewId, const char* path,
                                                             double speed,
                                                             int64_t startPositionUs) {
    return startSession(viewId, path, nullptr, speed, startPositionUs);
}

extern "C" MaiFfplayIosSession* maiFfplayIosStartVodAtSpeed(
    uint64_t viewId, MaiCloudVod* source, double speed,
    int64_t startPositionUs) {
    return startSession(viewId, nullptr, source, speed, startPositionUs);
}

extern "C" MaiFfplayIosSession* maiFfplayIosStart(uint64_t viewId, const char* path) {
    return maiFfplayIosStartAtSpeed(viewId, path, 1.0, 0);
}

extern "C" int maiFfplayIosCommand(MaiFfplayIosSession* session,
                                     const char* command) {
    if (!session || !command) return 0;
    if (std::strcmp(command, "close") == 0) session->stopRequested = true;
    return maiFfplaySendCommand(command);
}

extern "C" int maiFfplayIosSeekPercent(MaiFfplayIosSession* session,
                                         double fraction) {
    return session ? maiFfplaySeekPercent(fraction) : 0;
}

extern "C" int maiFfplayIosSeekAbsoluteUs(MaiFfplayIosSession* session,
                                             int64_t positionUs) {
    return session ? maiFfplaySeekAbsoluteUs(positionUs) : 0;
}

extern "C" int maiFfplayIosHasFinished(const MaiFfplayIosSession* session) {
    return session && session->finished ? 1 : 0;
}

extern "C" int maiFfplayIosExitCode(const MaiFfplayIosSession* session) {
    return session ? session->result.load() : -1;
}

extern "C" int maiFfplayIosHasFirstFrame(const MaiFfplayIosSession* session) {
    return session && session->firstFramePresented.load(std::memory_order_acquire) ? 1 : 0;
}

extern "C" void maiFfplayIosStop(MaiFfplayIosSession* session) {
    if (!session) return;
    session->stopRequested = true;
    if (session->vod) mai_cloud_vod_interrupt_read(session->vod);
    // A close may land between the hardware attempt and its software retry,
    // when SDL has already cleared the old event queue. Keep asking until the
    // worker exits so the retry cannot outlive its view.
    while (!session->finished) {
        maiFfplaySendCommand("close");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (session->worker.joinable()) session->worker.join();
    if (session->hlgOutputRequested.exchange(false))
        maiGraphicsPresenterSetHlgOutput(session->viewId, false, nullptr, 0);
    delete session;
}
