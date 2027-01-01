// 独立 Win64 验收：单独编译本文件，不链接产品采集对象。注入模拟的
// IAudioClient，任何用例都不枚举、不激活系统麦克风。只用合成 PCM。
#include "../src/platform/DesktopMicrophoneWin.cpp"

#include <wrl/implements.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

// A single event can cover multiple packets. Releasing a packet invalidates
// its storage immediately, as a real driver is allowed to do.
class TestInput final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IAudioClient, IAudioCaptureClient> {
public:
    HANDLE ready = nullptr;
    bool validFormat = false;
    bool running = false;
    bool signal = true;
    std::promise<void> started;
    int available = 2;
    int released = 0;
    int stops = 0;
    HRESULT terminal = S_OK;
    HRESULT startResult = S_OK;
    BYTE data[8]{0x00, 0x80, 0xff, 0xff, 0x00, 0x00, 0xff, 0x7f};

    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME duration,
        REFERENCE_TIME period, const WAVEFORMATEX* format, LPCGUID) override {
        validFormat = mode == AUDCLNT_SHAREMODE_SHARED && !duration && !period &&
            (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) && (flags & AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM) &&
            !(flags & AUDCLNT_STREAMFLAGS_LOOPBACK) && format && format->wFormatTag == WAVE_FORMAT_PCM &&
            format->nSamplesPerSec == 16000 && format->nChannels == 1 && format->wBitsPerSample == 16 &&
            format->nBlockAlign == 2 && format->nAvgBytesPerSec == 32000 && format->cbSize == 0;
        return validFormat ? S_OK : AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE event) override { ready = event; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetService(REFIID iid, void** out) override { return QueryInterface(iid, out); }
    HRESULT STDMETHODCALLTYPE Start() override {
        if (FAILED(startResult)) return startResult;
        running = true;
        started.set_value();
        if (signal) SetEvent(ready);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override { ++stops; running = false; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetNextPacketSize(UINT32* size) override {
        *size = released < available ? 4 : 0;
        return *size ? S_OK : terminal;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(BYTE** bytes, UINT32* frames, DWORD* flags, UINT64*, UINT64*) override {
        if (!running || released >= available) return AUDCLNT_S_BUFFER_EMPTY;
        *frames = 4;
        *bytes = released ? nullptr : data;
        *flags = released ? AUDCLNT_BUFFERFLAGS_SILENT : 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames) override {
        if (frames != 4) return E_INVALIDARG;
        ++released;
        std::memset(data, 0x55, sizeof(data));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE, const WAVEFORMATEX*, WAVEFORMATEX**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME*, REFERENCE_TIME*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Reset() override { return E_NOTIMPL; }
};

void packetsAndRestart() {
    auto device = Microsoft::WRL::Make<TestInput>();
    WindowsMicrophone mic([&](IAudioClient** out) { return device.CopyTo(out); });
    mic.stop();
    std::vector<QByteArray> packets;
    std::promise<void> delivered;
    auto done = delivered.get_future();
    int errors = 0;
    mic.start([&](QByteArray bytes) {
        packets.push_back(std::move(bytes));
        if (packets.size() == 2) delivered.set_value();
    }, [&](QString) { ++errors; });
    check(done.wait_for(std::chrono::seconds(2)) == std::future_status::ready, "drain both packets");
    mic.stop();
    mic.stop();
    check(device->validFormat && device->released == 2 && device->stops == 1, "PCM format and release");
    check(packets.size() == 2 && packets[0] == QByteArray::fromHex("0080ffff0000ff7f")
        && packets[1] == QByteArray(8, '\0'), "owned little-endian samples and silence");
    check(!errors, "manual stop is not an error");

    device = Microsoft::WRL::Make<TestInput>();
    device->terminal = AUDCLNT_E_DEVICE_INVALIDATED;
    std::promise<QString> lost;
    auto result = lost.get_future();
    mic.start([&](QByteArray data) { packets.push_back(std::move(data)); },
              [&](QString error) { if (++errors == 1) lost.set_value(error); });
    check(result.wait_for(std::chrono::seconds(2)) == std::future_status::ready &&
          !result.get().isEmpty(), "disconnected device reports an error");
    mic.stop();
    check(errors == 1 && packets.size() == 4 && device->stops == 1, "restart and one terminal error");
}

void failure(HRESULT reason) {
    int packets = 0, errors = 0;
    std::promise<QString> promise;
    auto result = promise.get_future();
    auto device = Microsoft::WRL::Make<TestInput>();
    device->startResult = reason;
    WindowsMicrophone mic([&](IAudioClient** out) {
        return reason == E_ACCESSDENIED ? reason : device.CopyTo(out);
    });
    mic.start([&](QByteArray) { ++packets; }, [&](QString error) {
        if (++errors == 1) promise.set_value(error);
    });
    check(result.wait_for(std::chrono::seconds(2)) == std::future_status::ready &&
          !result.get().isEmpty(), "open/start failure");
    mic.stop();
    check(errors == 1 && packets == 0 && !device->running, "failure never signals readiness");
}

void idleAndTimeout() {
    auto device = Microsoft::WRL::Make<TestInput>();
    device->signal = false;
    int packets = 0, errors = 0;
    WindowsMicrophone mic([&](IAudioClient** out) { return device.CopyTo(out); });
    mic.start([&](QByteArray) { ++packets; }, [&](QString) { ++errors; });
    check(device->started.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready,
          "idle device started");
    auto before = std::chrono::steady_clock::now();
    mic.stop();
    check(std::chrono::steady_clock::now() - before < std::chrono::seconds(2),
          "stop wakes a stalled stream");
    check(device->stops == 1 && !errors && !packets, "idle stop is clean");

    device = Microsoft::WRL::Make<TestInput>();
    device->available = 0;
    std::promise<void> timedOut;
    auto timeout = timedOut.get_future();
    mic.start([&](QByteArray) { ++packets; }, [&](QString message) {
        if (++errors == 1 && !message.isEmpty()) timedOut.set_value();
    });
    check(timeout.wait_for(std::chrono::seconds(8)) == std::future_status::ready, "no data timeout");
    mic.stop();
    check(device->stops == 1 && errors == 1 && !packets, "empty wake never signals readiness");
}

void cancelDuringOpen(bool denied) {
    auto device = Microsoft::WRL::Make<TestInput>();
    std::promise<void> opening, release;
    auto gate = release.get_future();
    std::atomic<int> callbacks{0};
    WindowsMicrophone mic([&](IAudioClient** out) {
        opening.set_value();
        gate.wait();
        return denied ? E_ACCESSDENIED : device.CopyTo(out);
    });
    mic.start([&](QByteArray) { ++callbacks; }, [&](QString) { ++callbacks; });
    check(opening.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready,
          "entered activation");
    auto unblock = std::async(std::launch::async, [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        release.set_value();
    });
    mic.stop();
    unblock.get();
    check(!callbacks, "cancel suppresses late activation callbacks");
    check(!device->validFormat, "canceled activation must not initialize an audio stream");
}

void lifetime() {
    // Ensure destruction waits for a running consumer and prevents another
    // packet even if that packet was already queued when stop began.
    auto device = Microsoft::WRL::Make<TestInput>();
    std::promise<void> entered, unblock, destroying;
    auto inCallback = entered.get_future();
    auto release = unblock.get_future();
    std::atomic<int> packets{0}, errors{0};
    auto finished = std::async(std::launch::async, [&] {
        WindowsMicrophone mic([&](IAudioClient** out) { return device.CopyTo(out); });
        mic.start([&](QByteArray) {
            if (++packets == 1) { entered.set_value(); release.wait(); }
        }, [&](QString) { ++errors; });
        inCallback.wait_for(std::chrono::seconds(2));
        destroying.set_value();
    });
    destroying.get_future().wait();
    check(finished.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout, "destructor joins");
    unblock.set_value();
    finished.get();
    check(packets == 1 && errors == 0 && device->stops == 1, "no queued callback after stop");
}
}

int main() {
    packetsAndRestart();
    failure(E_ACCESSDENIED);
    failure(AUDCLNT_E_DEVICE_IN_USE);
    cancelDuringOpen(true);
    cancelDuringOpen(false);
    idleAndTimeout();
    lifetime();
    std::printf("Synthetic Windows capture: %d failures\n", failures);
    return failures != 0;
}
