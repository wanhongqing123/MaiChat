#pragma once

#include <QByteArray>
#include <atomic>

// All desktop recordings share the format accepted by the mobile speech API.
namespace DesktopVoiceAudio {
constexpr int rate = 16000;
constexpr int bytesPerSecond = rate * 2;
constexpr int maxSeconds = 1200;
constexpr int minimumBytes = bytesPerSecond / 4;
constexpr int seconds(qsizetype bytes) { return int((bytes + bytesPerSecond - 1) / bytesPerSecond); }

// Worker-only. Returns a complete M4A, never a partial or raw file.
QByteArray encode(const QByteArray& pcm, const std::atomic_bool& cancelled);
}
