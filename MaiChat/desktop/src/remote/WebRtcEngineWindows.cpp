// Qt owns the native surface and the session. The peer only sees TURN
// credentials and opaque buffers, never account tokens or an input injector.
#include "remote/WebRtcEngine.h"
#include "remote/WindowsPeer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QtCore/qt_windows.h>
#include <commctrl.h>
#include <atomic>
#include <algorithm>

namespace RemoteDesktop {
namespace {
BITMAPINFO bitmap(const QSize& size) {
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = size.width();
    h.biHeight = -size.height();
    h.biPlanes = 1;
    h.biBitCount = 32;
    h.biCompression = BI_RGB;
    return info;
}

QSize primarySize() { return {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)}; }

class WindowsEngine final : public QObject, public IWebRtcEngine {
public:
    WindowsEngine() {
        connect(&capture_, &QTimer::timeout, this, &WindowsEngine::capture);
    }
    ~WindowsEngine() override { stop(); }
    QString sdkVersion() const override { return QStringLiteral("Google WebRTC " MAICHAT_WEBRTC_SOURCE_REVISION); }
    void setDescriptionHandler(std::function<void(const QString&)> cb) override { description_ = std::move(cb); }
    void setRemoteVideoCallback(RemoteVideoCallback cb) override { video_ = std::move(cb); }
    void setRemoteVideoSizeCallback(RemoteVideoSizeCallback cb) override { size_ = std::move(cb); }
    void setCustomMessageCallback(CustomMessageCallback cb) override { input_ = std::move(cb); }
    void setErrorCallback(ErrorCallback cb) override { error_ = std::move(cb); }
    bool isActive() const override { return peer_ != nullptr; }
    std::optional<CaptureGeometry> localCaptureGeometry() const override { return geometry_; }

    bool startScreenShare(const WebRtcSessionParams& params) override {
        const auto size = primarySize();
        if (size.isEmpty() || !start(params, true)) return false;
        geometry_ = CaptureGeometry{size, QRect(QPoint(), size), CaptureContentMode::Fit, 1};
        const auto scale = std::min({1.0, 1920.0 / size.width(), 1080.0 / size.height()});
        output_ = {2*qRound(size.width()*scale/2), 2*qRound(size.height()*scale/2)};
        return true;
    }
    bool startViewing(const WebRtcSessionParams& params, void* window) override {
        if (!start(params, false)) return false;
        if (window) bindRemoteView(remote_, window);
        return true;
    }
    void bindRemoteView(const QString& user, void* window) override {
        if (!peer_ || geometry_ || remote_ != user) return;
        unbind();
        if (!window) return;
        auto hwnd = static_cast<HWND>(window);
        if (GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId() ||
            !SetWindowSubclass(hwnd, surfaceProc, reinterpret_cast<UINT_PTR>(this),
                               reinterpret_cast<DWORD_PTR>(this))) return fail();
        surface_ = hwnd;
        paint();
    }
    void receiveDescription(const QString& sdp) override {
        if (!peer_) return;
        auto bytes = sdp.toUtf8();
        if (bytes.size() > 32768 || bytes.contains('\0')) return fail();
        mcDescription(peer_, bytes.constData());
    }
    bool sendCustomMessage(int id, const QByteArray& bytes, bool reliable, bool ordered) override {
        return peer_ && !geometry_ && reliable == (id == Input) && ordered == reliable &&
               bytes.size() <= 65536 && mcSend(peer_, id, bytes.constData(), int(bytes.size()));
    }
    void stop() override {
        capture_.stop();
        unbind();
        mcStop(std::exchange(peer_, nullptr)); // joins all callback sources first
        ++generation_;
        pending_ = false;
        frame_.clear();
        frameSize_ = {};
        geometry_.reset();
        remote_.clear();
    }

private:
    bool start(const WebRtcSessionParams& params, bool host) {
        if (peer_ || params.userId.isEmpty() || params.peerUserId.isEmpty() ||
            params.userId == params.peerUserId || params.roomId.isEmpty()) return false;
        QList<QByteArray> values;
        const auto servers = QJsonDocument::fromJson(params.iceServers.toUtf8()).array();
        for (const auto& value : servers) {
            const auto obj = value.toObject();
            const auto urls = obj.value(QStringLiteral("urls"));
            const auto list = urls.isString() ? QJsonArray{urls} : urls.toArray();
            if (list.isEmpty()) return false;
            for (const auto& url : list) {
                values << url.toString().toUtf8() << obj.value(QStringLiteral("username")).toString().toUtf8()
                       << obj.value(QStringLiteral("credential")).toString().toUtf8();
            }
        }
        for (const auto& v : values) if (v.isEmpty() || v.contains('\0')) return false;
        QList<McTurn> nodes;
        for (qsizetype i = 0; i < values.size(); i += 3)
            nodes.append(McTurn{values.at(i).constData(), values.at(i+1).constData(), values.at(i+2).constData()});
        if (nodes.isEmpty() || nodes.size() > 32) return false;
        remote_ = params.peerUserId;
        peer_ = mcStart(host, nodes.constData(), int(nodes.size()), notify, this);
        if (!peer_) { stop(); return false; }
        return true;
    }
    void fail() {
        stop();
        if (error_) error_(-1, QStringLiteral("WebRTC connection or screen capture failed"));
    }
    static void notify(void* ptr, int type, const void* data, int a, int b) {
        auto self = static_cast<WindowsEngine*>(ptr);
        // Bound queued decoded frames when the UI stalls. Never coalesce input.
        if (type == Video && self->pending_.exchange(true)) return;
        QByteArray bytes(static_cast<const char*>(data), type == Video ? a*b*4 : a);
        QMetaObject::invokeMethod(self, [self, type, bytes, a, b, generation = self->generation_] {
            if (!self->peer_ || generation != self->generation_) return;
            self->handle(type, bytes, a, b);
        }, Qt::QueuedConnection);
    }
    void handle(int type, const QByteArray& bytes, int a, int b) {
        switch (type) {
        case Description:
            if (!description_) return fail();
            description_(QString::fromUtf8(bytes));
            break;
        case Ready:
            // Re-sample even unchanged pixels. The encoder can discard frames
            // during ICE setup and a still desktop may never produce a delta.
            if (geometry_) capture_.start(100);
            break;
        case Video: {
            pending_ = false;
            const bool first = frame_.isEmpty();
            const bool changed = frameSize_ != QSize(a,b);
            frameSize_ = {a,b};
            frame_ = bytes;
            paint();
            if (changed && size_) size_(remote_, a, b);
            if (first && peer_ && video_) video_(remote_, true);
            break;
        }
        case Motion: case Input:
            if (geometry_ && input_) input_(remote_, type, bytes);
            break;
        default: fail(); break;
        }
    }
    void capture() {
        if (!geometry_ || primarySize() != geometry_->sourceSize) return fail();
        const QSize size = geometry_->sourceSize;
        auto info = bitmap(output_);
        HDC desktop = GetDC(nullptr);
        HDC dc = desktop ? CreateCompatibleDC(desktop) : nullptr;
        void* pixels = nullptr;
        HBITMAP image = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
        auto old = image ? SelectObject(dc, image) : nullptr;
        bool ok = false;
        if (old && pixels) {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            // Avoid forcing a layered-window pass on every tick. CAPTUREBLT can
            // make the local pointer blink even when the viewer sends no input.
            ok = StretchBlt(dc, 0, 0, output_.width(), output_.height(), desktop,
                            0, 0, size.width(), size.height(), SRCCOPY);
            GdiFlush();
            if (ok) mcFrame(peer_, static_cast<unsigned char*>(pixels), output_.width(), output_.height());
            SelectObject(dc, old);
        }
        if (image) DeleteObject(image);
        if (dc) DeleteDC(dc);
        if (desktop) ReleaseDC(nullptr, desktop);
        if (!ok) fail();
    }
    static LRESULT CALLBACK surfaceProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l,
                                         UINT_PTR, DWORD_PTR data) {
        auto self = reinterpret_cast<WindowsEngine*>(data);
        if (msg == WM_NCDESTROY) self->unbind();
        if (msg == WM_PAINT && !self->frame_.isEmpty()) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(hwnd, &ps);
            self->draw(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefSubclassProc(hwnd, msg, w, l);
    }
    void unbind() {
        if (!surface_) return;
        RemoveWindowSubclass(surface_, surfaceProc, reinterpret_cast<UINT_PTR>(this));
        InvalidateRect(surface_, nullptr, TRUE);
        surface_ = nullptr;
    }
    void paint() {
        if (!surface_ || frame_.isEmpty()) return;
        auto dc = GetDC(surface_);
        if (dc) { draw(dc); ReleaseDC(surface_, dc); }
    }
    void draw(HDC dc) {
        RECT rect{};
        if (!dc || !GetClientRect(surface_, &rect) || !rect.right || !rect.bottom) return;
        const auto fit = frameSize_.scaled(rect.right, rect.bottom, Qt::KeepAspectRatio);
        auto info = bitmap(frameSize_);
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, (rect.right-fit.width())/2, (rect.bottom-fit.height())/2,
                      fit.width(), fit.height(), 0, 0, frameSize_.width(), frameSize_.height(),
                      frame_.constData(), &info, DIB_RGB_COLORS, SRCCOPY);
    }

    McPeer* peer_ = nullptr;
    HWND surface_ = nullptr;
    quint64 generation_ = 0;
    std::atomic<bool> pending_{false};
    QString remote_;
    std::optional<CaptureGeometry> geometry_;
    QSize output_, frameSize_;
    QByteArray frame_;
    QTimer capture_;
    std::function<void(const QString&)> description_;
    RemoteVideoCallback video_;
    RemoteVideoSizeCallback size_;
    CustomMessageCallback input_;
    ErrorCallback error_;
};
} // namespace

IWebRtcEngine* createWebRtcEngineWindows() { return new WindowsEngine; }
} // namespace RemoteDesktop
