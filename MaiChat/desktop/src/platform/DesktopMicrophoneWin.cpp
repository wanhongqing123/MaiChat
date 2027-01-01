// Windows 普通语音采集。设备和 COM 接口都由采集线程持有，调用方只负责启停。
// 编码、发送和转写由共用录音流程处理，采集层不写文件。
#include "platform/DesktopMicrophone.h"

#include <QScopeGuard>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>

#include <system_error>
#include <thread>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
using ActivateInput = std::function<HRESULT(IAudioClient**)>;
using PcmCallback = std::function<void(QByteArray)>;
using ErrorCallback = std::function<void(QString)>;

HRESULT activateDefaultInput(IAudioClient** client) {
    ComPtr<IMMDeviceEnumerator> devices;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(devices.GetAddressOf()));
    if (FAILED(hr)) return hr;
    ComPtr<IMMDevice> input;
    hr = devices->GetDefaultAudioEndpoint(eCapture, eConsole, input.GetAddressOf());
    if (FAILED(hr)) return hr;
    return input->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client));
}

QString captureError(HRESULT hr) {
    switch (hr) {
    case E_ACCESSDENIED:
        return QStringLiteral("无法访问麦克风，请在 Windows 隐私设置中允许桌面应用访问麦克风。");
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
        return QStringLiteral("未找到麦克风，请连接麦克风并设置默认输入设备。");
    case AUDCLNT_E_DEVICE_IN_USE:
        return QStringLiteral("麦克风正被其他应用独占，请关闭占用它的应用后重试。");
    case AUDCLNT_E_DEVICE_INVALIDATED:
    case AUDCLNT_E_RESOURCES_INVALIDATED:
        return QStringLiteral("麦克风连接已中断，请检查输入设备后重新录音。");
    case AUDCLNT_E_SERVICE_NOT_RUNNING:
        return QStringLiteral("Windows 音频服务未运行，请启动服务后重试。");
    case AUDCLNT_E_UNSUPPORTED_FORMAT:
        return QStringLiteral("当前麦克风不支持所需的录音格式，请切换输入设备。");
    case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
        return QStringLiteral("麦克风未返回音频，请检查输入设备后重试。");
    default:
        return QStringLiteral("麦克风录音失败（0x%1），请检查输入设备后重试。")
            .arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
    }
}

bool stopped(HANDLE stopEvent) {
    return WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0;
}

HRESULT capture(const ActivateInput& activate, HANDLE stopEvent, const PcmCallback& pcm) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init)) return init;
    const auto uninitialize = qScopeGuard([] { CoUninitialize(); });

    // The event must outlive the client that signals it. A separate stop event
    // interrupts the wait even when an unplugged endpoint stops delivering data.
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ready) return HRESULT_FROM_WIN32(GetLastError());
    const auto closeReady = qScopeGuard([ready] { CloseHandle(ready); });
    if (stopped(stopEvent)) return S_OK;
    ComPtr<IAudioClient> client;
    HRESULT hr = activate(client.GetAddressOf());
    if (FAILED(hr)) return hr;
    // Activation can block on the endpoint. A canceled take must not open
    // a stream when the device finally becomes available.
    if (stopped(stopEvent)) return S_OK;

    // Request the wire format directly. Shared-mode WASAPI performs channel
    // mixing and sample-rate conversion from the endpoint's native format.
    constexpr WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    constexpr DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr);
    if (FAILED(hr)) return hr;
    hr = client->SetEventHandle(ready);
    if (FAILED(hr)) return hr;
    ComPtr<IAudioCaptureClient> reader;
    hr = client->GetService(IID_PPV_ARGS(reader.GetAddressOf()));
    if (FAILED(hr)) return hr;
    if (stopped(stopEvent)) return S_OK;
    hr = client->Start();
    if (FAILED(hr)) return hr;
    const auto stopClient = qScopeGuard([&] { client->Stop(); });

    const HANDLE events[] = {stopEvent, ready};
    constexpr DWORD timeoutMs = 5000;
    ULONGLONG lastPacket = GetTickCount64();
    for (;;) {
        const auto elapsed = GetTickCount64() - lastPacket;
        if (elapsed >= timeoutMs) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        const DWORD wake = WaitForMultipleObjects(2, events, FALSE, timeoutMs - static_cast<DWORD>(elapsed));
        if (wake == WAIT_OBJECT_0) return S_OK;
        if (wake == WAIT_TIMEOUT) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        if (wake != WAIT_OBJECT_0 + 1) return HRESULT_FROM_WIN32(GetLastError());

        // One wake-up may cover more than one packet. Never expose the driver's
        // memory to the encoder, or hold a WASAPI buffer across a callback.
        while (!stopped(stopEvent)) {
            UINT32 frames = 0;
            hr = reader->GetNextPacketSize(&frames);
            if (FAILED(hr)) return hr;
            if (!frames) break;
            BYTE* data = nullptr;
            DWORD packetFlags = 0;
            hr = reader->GetBuffer(&data, &frames, &packetFlags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
            if (FAILED(hr)) return hr;
            const qsizetype bytes = qsizetype(frames) * format.nBlockAlign;
            QByteArray packet;
            if (packetFlags & AUDCLNT_BUFFERFLAGS_SILENT) packet = QByteArray(bytes, '\0');
            else if (data) packet = QByteArray(reinterpret_cast<const char*>(data), bytes);
            hr = reader->ReleaseBuffer(frames);
            if (FAILED(hr)) return hr;
            if (packet.isEmpty()) return AUDCLNT_E_BUFFER_ERROR;
            if (stopped(stopEvent)) return S_OK;
            lastPacket = GetTickCount64();
            pcm(std::move(packet));
        }
    }
}

class WindowsMicrophone final : public DesktopMicrophone {
public:
    explicit WindowsMicrophone(ActivateInput activate) : activate_(std::move(activate)) {}
    ~WindowsMicrophone() override { stop(); }

    void start(PcmCallback pcm, ErrorCallback error) override {
        stop();
        if (!pcm) {
            if (error) error(QStringLiteral("无法接收录音数据。"));
            return;
        }
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_) {
            if (error) error(captureError(HRESULT_FROM_WIN32(GetLastError())));
            return;
        }
        try {
            worker_ = std::thread([this, pcm = std::move(pcm), error] {
                const HRESULT hr = capture(activate_, stopEvent_, pcm);
                if (FAILED(hr) && !stopped(stopEvent_) && error) error(captureError(hr));
            });
        } catch (const std::system_error&) {
            stop();
            if (error) error(QStringLiteral("无法启动麦克风采集线程，请重试。"));
        }
    }

    void stop() override {
        // start/stop/destruction are serialized by the owner. Joining here
        // also fences an in-flight PCM or error callback before the next take.
        if (!stopEvent_) return;
        SetEvent(stopEvent_);
        if (worker_.joinable()) worker_.join();
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }

private:
    ActivateInput activate_;
    HANDLE stopEvent_ = nullptr;
    std::thread worker_;
};
} // namespace

std::unique_ptr<DesktopMicrophone> makeDesktopMicrophone() {
    return std::make_unique<WindowsMicrophone>(activateDefaultInput);
}
