// Real MaiIM clients, desktop controllers and native WebRTC peers. Replace
// screen capture and OS input only. Never request access to the user's desktop.
#import "../../RemoteDesktop/MCRemotePeer.h"
#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QTest>
#include "agent/DesktopSessionSyncChannel.h"
#include "remote/RemoteDesktopController.h"

namespace {
using namespace RemoteDesktop;

class RecordingSink final : public RemoteInput::IRemoteInputSink {
public:
    bool moved = false;
    int presses = 0, releases = 0;
    void moveTo(double x, double y) override {
        if (qAbs(x - 0.25) < .01 && qAbs(y - 0.75) < .01) moved = true;
    }
    void mouseButton(RemoteInput::MouseButton, bool, double, double) override {}
    void wheel(int, double, double) override {}
    void key(quint32 key, bool down) override {
        if (key == 0x41) ++(down ? presses : releases);
    }
    void text(const QString&) override {}
};

class SyntheticHost final : public ITrtcEngine {
public:
    ~SyntheticHost() override { stop(); }
    bool usesWebRtc() const override { return true; }
    QString sdkVersion() const override { return "synthetic-frame"; }
    void setRemoteVideoCallback(RemoteVideoCallback) override {}
    void setRemoteVideoSizeCallback(RemoteVideoSizeCallback) override {}
    void setErrorCallback(ErrorCallback callback) override { failed_ = std::move(callback); }
    void setCustomMessageCallback(CustomMessageCallback callback) override { input_ = std::move(callback); }
    void setDescriptionHandler(std::function<void(const QString&)> callback) override { send_ = std::move(callback); }
    void receiveDescription(const QString& sdp) override { [peer_ receiveDescription:sdp.toNSString()]; }
    bool sendCustomMessage(int, const QByteArray&, bool, bool) override { return false; }
    bool startViewing(const TrtcRoomParams&, void*) override { return false; }
    void bindRemoteView(const QString&, void*) override {}
    bool isActive() const override { return peer_ != nil; }
    std::optional<CaptureGeometry> localCaptureGeometry() const override {
        return CaptureGeometry{QSize(640, 360), QRect(0, 0, 640, 360), CaptureContentMode::Fit, 1};
    }
    bool startScreenShare(const TrtcRoomParams& params) override {
        id servers = [NSJSONSerialization JSONObjectWithData:params.iceServers.toUtf8().toNSData()
                                                       options:0 error:nullptr];
        peer_ = [[MCRemotePeer alloc] initWithServers:servers sharing:YES];
        if (!peer_) return false;
        const QString viewer = params.peerUserId;
        peer_.sendDescription = ^(NSString *sdp) { send_(QString::fromNSString(sdp)); };
        peer_.failed = ^(NSString *) { failed_(-1, QStringLiteral("Host connection failed")); };
        peer_.receivedInput = ^(int cmd, NSData* packet) {
            input_(viewer, cmd, QByteArray::fromNSData(packet));
        };
        return emitSample();
    }
    bool ready() const { return peer_.inputReady; }
    bool emitSample() {
        CVPixelBufferRef pixels = nullptr;
        if (CVPixelBufferCreate(nullptr, 640, 360, kCVPixelFormatType_32BGRA, nullptr, &pixels)) return false;
        CVPixelBufferLockBaseAddress(pixels, 0);
        memset(CVPixelBufferGetBaseAddress(pixels), 0x88, CVPixelBufferGetDataSize(pixels));
        CVPixelBufferUnlockBaseAddress(pixels, 0);
        RTCCVPixelBuffer *source = [[RTCCVPixelBuffer alloc] initWithPixelBuffer:pixels];
        CVPixelBufferRelease(pixels);
        [peer_ pushFrame:[[RTCVideoFrame alloc] initWithBuffer:source rotation:RTCVideoRotation_0
            timeStampNs:static_cast<int64_t>(NSProcessInfo.processInfo.systemUptime * 1e9)]];
        return true;
    }
    void stop() override { [peer_ close]; peer_ = nil; }
private:
    MCRemotePeer *peer_ = nil;
    CustomMessageCallback input_;
    ErrorCallback failed_;
    std::function<void(const QString&)> send_;
};

struct Endpoint {
    const QString id;
    bool announced = false, failed = false, mediaFailed = false;
    SyntheticHost* capture = nullptr;
    int descriptions = 0;
    DesktopSessionSyncChannel channel;
    std::unique_ptr<RemoteDesktopController> controller;
    RecordingSink* sink = nullptr;
    Endpoint(const QJsonObject& fixture, bool sharing)
        : id(sharing ? "owned-installation-mac" : "owned-installation-phone"),
          channel(QUrl(fixture["url"].toString()), [token = fixture[sharing ? "mac" : "phone"].toString()] {
              return token;
          }, nullptr, fixture["ca"].toString().toUtf8()) {
        RemoteDesktopController::Config config;
        config.localDeviceId = id;
        config.localUserId = "owned_account";
        config.localDeviceName = "Fixture";
        config.platform = sharing ? "macOS" : "iOS";
        RemoteDesktopSettings settings;
        settings.mode = HostMode::Attended;
        settings.allowRemoteControl = sharing;
        std::unique_ptr<ITrtcEngine> engine(sharing ? new SyntheticHost() : createTrtcEngine());
        if (sharing) capture = static_cast<SyntheticHost*>(engine.get());
        controller = std::make_unique<RemoteDesktopController>(config, settings, std::move(engine),
            [this](const QString& peer, const QString& text, RemoteDesktopController::SignalSendCompletion done) {
                const auto packet = QJsonDocument::fromJson(
                    text.mid(RemoteDesktopSignals::signalPrefix().size()).toUtf8()).object();
                if (packet.contains("sdp")) ++descriptions;
                channel.request("session-sync/desktop.signal", "POST", {{"peer", peer}, {"signal", packet}},
                    [this, done](const QJsonObject&, const QString& error) {
                        if (!error.isEmpty()) failed = true;
                        if (done) done();
                    });
            });
        auto recorder = std::make_unique<RecordingSink>();
        sink = recorder.get();
        controller->setInputSink(std::move(recorder));
        controller->setErrorHandler([this](int, const QString&) { mediaFailed = true; });
        controller->setMediaCredential(RemoteDesktopSignals::mediaUserId(config.localUserId, id),
            QString::fromUtf8(QJsonDocument(fixture["servers"].toArray()).toJson(QJsonDocument::Compact)),
            QDateTime::currentSecsSinceEpoch() + 120);
        channel.setDesktopHandler([this](const QString& from, const QJsonObject& packet) {
            controller->handleIncomingText(from, RemoteDesktopSignals::signalPrefix() +
                QString::fromUtf8(QJsonDocument(packet).toJson(QJsonDocument::Compact)));
        });
        channel.setConnectedHandler([this] {
            channel.request("session-sync/presence", "POST",
                {{"device_id", id}, {"name", "Fixture"}, {"sessions", QJsonArray{}}},
                [this](const QJsonObject& body, const QString& error) {
                    announced = error.isEmpty() && body["remote_desktop"].toInt() == 1;
                    failed = !announced;
                });
        });
        channel.start();
    }
};

bool waitFor(const char* stage, const std::function<bool()>& condition, int ms = 8000) {
    const bool ok = QTest::qWaitFor(condition, ms);
    fprintf(stderr, "%s: %s\n", stage, ok ? "ok" : "FAILED");
    return ok;
}
int run() {
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly)) return 2;
    const auto fixture = QJsonDocument::fromJson(input.readAll()).object();
    if (fixture["servers"].toArray().isEmpty() || QUrl(fixture["url"].toString()).host() != "127.0.0.1") return 2;
    Endpoint mac(fixture, true), phone(fixture, false);
    auto& host = *mac.controller;
    auto& viewer = *phone.controller;
    QSize video;
    auto *capture = mac.capture;
    viewer.setRemoteVideoSizeHandler([&](const QString&, int width, int height) { video = QSize(width, height); });
    if (!waitFor("MaiIM presence", [&] { return mac.announced && phone.announced; })) return 3;
    viewer.discoverDevices(host.localUserId());
    if (!waitFor("discovery", [&] { return viewer.discoveredDevices().size() == 1; })) return 4;
    const auto device = viewer.discoveredDevices().first();
    if (device.sourceDeviceId != mac.id || !device.available) return 5;
    auto request = [&] {
        viewer.requestView(host.localUserId(), {}, mac.id);
        return waitFor("invite", [&] { return host.hostState() == HostState::AwaitingConsent; });
    };
    if (!request()) return 6;
    host.resolveConsent(false);
    if (!waitFor("denied", [&] { return host.hostState() == HostState::Idle &&
            viewer.viewerState() == ViewerState::Failed; })) return 7;
    if (!request() || phone.descriptions || mac.descriptions || capture->isActive()) return 13;
    QElapsedTimer elapsed;
    elapsed.start();
    host.resolveConsent(true);
    if (fixture["noRelay"].toBool()) {
        if (!waitFor("no direct fallback", [&] { return phone.mediaFailed && !capture->isActive() &&
            host.hostState() == HostState::Idle && viewer.viewerState() == ViewerState::Idle; })) return 14;
        return video.isValid() || mac.descriptions || phone.descriptions || mac.failed || phone.failed ? 17 : 0;
    }
    if (!waitFor("SDP exchange", [&] { return phone.descriptions == 1 && mac.descriptions == 1; }, 13000)) return 15;
    if (!waitFor("input channels", [&] { return capture->ready(); }, 10000)) return 16;
    if (fixture["moving"].toBool()) {
        for (int i = 0; i < 20 && !video.isValid(); ++i) {
            QTest::qWait(120);
            capture->emitSample();
        }
    }
    if (!waitFor("relayed first frame", [&] { return viewer.viewerState() == ViewerState::Viewing &&
            video == QSize(640, 360); }, 4500)) return 8;
    fprintf(stderr, "consent to first frame: %lld ms\n", static_cast<long long>(elapsed.elapsed()));
    if (phone.descriptions != 1 || mac.descriptions != 1) return 9;
    viewer.inputSender().queueMouseMove(.25, .75);
    viewer.inputSender().queueKey(0x41, true);
    if (!waitFor("move and key down", [&] { return mac.sink->moved && mac.sink->presses == 1; })) return 10;
    if (mac.sink->releases != 0) return 18;
    viewer.stopSession();
    if (!waitFor("stop and key up", [&] { return host.hostState() == HostState::Idle &&
            mac.sink->releases == 1 && viewer.viewerState() == ViewerState::Idle; }, 3000)) return 11;
    // Do not let delayed video or an old transport callback revive the session.
    QTest::qWait(2000);
    if (capture->isActive() || host.hostState() != HostState::Idle ||
        viewer.viewerState() != ViewerState::Idle || mac.sink->releases != 1) return 19;
    return mac.failed || phone.failed || mac.mediaFailed || phone.mediaFailed ? 12 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    return run();
}
