#include "voice/DesktopSpeech.h"
#include "voice/DesktopVoiceAudio.h"
#include <QStringList>
#include <QtEndian>
#include <algorithm>
#include <limits>

DesktopSpeech::Result DesktopSpeech::recognize(const QByteArray& pcm, const Cancel& cancelled, const Post& post) {
    constexpr int second = DesktopVoiceAudio::bytesPerSecond;
    constexpr int limit = 60 * second;
    if (!post || !cancelled || pcm.size() % 2 || pcm.size() < DesktopVoiceAudio::minimumBytes ||
        pcm.size() > second * DesktopVoiceAudio::maxSeconds) return {{}, QStringLiteral("录音数据不完整")};
    QStringList parts;
    for (int start = 0; start < pcm.size();) {
        if (cancelled->load()) return {};
        int end = int(pcm.size());
        // Match the mobile single-sentence API. Split near a quiet 20 ms
        // frame and leave at least two seconds for the final request.
        if (end - start > limit) {
            const int last = std::min(start + limit, end - 2 * second);
            int best = std::numeric_limits<int>::max();
            for (int i = last; i >= last - 2 * second; i -= 640) {
                int energy = 0;
                for (int j = i - 640; j < i; j += 2)
                    energy += qAbs(int(qFromLittleEndian<qint16>(pcm.constData() + j)));
                if (energy < best) { best = energy; end = i; }
                if (!energy) break;
            }
        }
        const auto result = post(pcm.mid(start, end - start));
        if (cancelled->load()) return {};
        if (!result.error.isEmpty()) return {{}, result.error};
        const QString text = result.text.trimmed();
        if (!text.isEmpty()) parts.append(text);
        start = end;
    }
    return {parts.join('\n'), parts.isEmpty() ? QStringLiteral("未识别到文字") : QString()};
}
