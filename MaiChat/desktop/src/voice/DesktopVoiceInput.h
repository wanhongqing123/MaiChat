#pragma once
#include "platform/DesktopMicrophone.h"
#include "voice/DesktopSpeech.h"
#include <QElapsedTimer>
#include <QTextCursor>
#include <QWidget>

class ComposerTextEdit;
class QPushButton;
class QLabel;
class QTimer;
class VoiceWave;
struct DesktopRecording;

// A single capture owns both choices. All editor and transport callbacks run
// on the GUI thread. Capture, conversion, file writes and ASR run elsewhere.
class DesktopVoiceInput final : public QWidget {
public:
    struct Actions {
        std::function<QString()> scope;
        // Omit send for dictation-only targets that accept text, not audio.
        std::function<QString(const QString&, int)> send;
        DesktopSpeech::Recognize recognize;
        std::function<void(const QString&)> notice;
        std::function<std::unique_ptr<DesktopMicrophone>()> microphone = makeDesktopMicrophone;
    };

    DesktopVoiceInput(ComposerTextEdit*, QPushButton* command, QPushButton* send, Actions);
    ~DesktopVoiceInput() override;
    void cancel();
    bool active() const { return bool(cancelled_); }
    void refresh();
    void setDictationTarget(const QString& key, QPushButton* stop);
    void updateMetrics();

protected:
    bool eventFilter(QObject*, QEvent*) override;

private:
    enum class Phase { Idle, Starting, Recording, Ready, Encoding, Recognizing, Retry };
    void begin();
    void tick();
    void finish(bool asText);
    void stopCapture();
    void setPhase(Phase);
    bool valid() const;

    ComposerTextEdit* editor_;
    QPushButton *command_, *send_, *mic_, *cancel_, *text_, *voice_;
    QLabel* status_;
    VoiceWave* wave_;
    QTimer* timer_;
    QElapsedTimer lastAudio_;
    Actions actions_;
    Phase phase_ = Phase::Idle;
    std::shared_ptr<DesktopRecording> recording_;
    DesktopSpeech::Cancel cancelled_;
    QString scope_, dictationTarget_;
    bool commandWasHidden_ = false;
    QTextCursor cursor_;
    QByteArray pcm_;
    int received_ = 0;
    bool wasReadOnly_ = false;
};
