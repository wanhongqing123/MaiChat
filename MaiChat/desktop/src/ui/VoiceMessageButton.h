#pragma once

#include "ui/DesktopAudioPlayback.h"
#include <QPushButton>

class QLabel;

// Shared by IM, groups and Creator. The source owns availability and retry
// policy. The entire strip is one keyboard and pointer target.
class VoiceMessageButton final : public QPushButton {
public:
    enum class Availability { Ready, Loading, Retry, Unavailable };

    explicit VoiceMessageButton(QWidget* parent);
    void setRecording(const QString& path, int seconds, Availability availability = Availability::Ready);
    DesktopAudioPlayback* playback() const { return audio_; }
    bool playing() const;
    void togglePlayback();
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    void refresh();
    DesktopAudioPlayback* audio_;
    QLabel* duration_;
    Availability availability_ = Availability::Loading;
    int seconds_ = 0;
};
