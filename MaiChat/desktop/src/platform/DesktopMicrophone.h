#pragma once

#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>

// One capture per instance. Start, stop and destruction run on the same
// serial worker. Callbacks may come from audio threads and must never wait
// for the UI. stop() is idempotent, including during permission requests.
class DesktopMicrophone {
public:
    virtual ~DesktopMicrophone() = default;
    // Signed 16-bit little-endian PCM at 16 kHz, mono. The first non-empty
    // buffer signals readiness. Report a terminal error at most once.
    virtual void start(std::function<void(QByteArray)> pcm, std::function<void(QString)> error) = 0;
    virtual void stop() = 0;
};

std::unique_ptr<DesktopMicrophone> makeDesktopMicrophone();
