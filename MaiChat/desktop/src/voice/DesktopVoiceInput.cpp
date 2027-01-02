#include "voice/DesktopVoiceInput.h"
#include "voice/DesktopVoiceAudio.h"
#include "ui/ComposerTextEdit.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QApplication>
#include <QDir>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// Serial device ownership avoids racing a previous asynchronous teardown.
// The queue outlives any editor. No worker holds or touches a Qt widget.
QThreadPool& deviceQueue() {
    static QThreadPool queue;
    static const bool configured = [] { queue.setMaxThreadCount(1); return true; }();
    Q_UNUSED(configured);
    return queue;
}

class MicButton final : public QPushButton {
public:
    using QPushButton::QPushButton;
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(width()/30., height()/30.);
        const auto hot = underMouse() || hasFocus();
        if (hot) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(19,120,223,25));
            p.drawRoundedRect(QRectF(0,0,30,30),8,8);
        }
        p.setPen(QPen(hot ? QColor("#1378df") : UiPalette::resolveColor(QColor("#171717")),
                      1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(12,6.8,6,10),3,3);
        p.drawArc(QRectF(9,8,12,12),180*16,180*16);
        p.drawLine(QPointF(15,20),QPointF(15,23));
        p.drawLine(QPointF(12.5,23),QPointF(17.5,23));
    }
};

// Remove abandoned recordings even when an editor dies during encoding.
// Studio copies the file into its own room. Only direct IM retains our file.
struct VoiceFile {
    QString path;
    bool retained = false;
    ~VoiceFile() {
        if (!path.isEmpty() && !retained) {
            QFile::remove(path);
            QDir().rmdir(QFileInfo(path).absolutePath());
        }
    }
};

std::shared_ptr<VoiceFile> save(const QByteArray& pcm, const DesktopSpeech::Cancel& cancelled) {
    const auto bytes = DesktopVoiceAudio::encode(pcm, *cancelled);
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (bytes.isEmpty() || cancelled->load() || root.isEmpty()) return {};
    const auto dir = QDir(root).filePath("remote-im-voice/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QDir().mkpath(dir)) return {};
    auto file = std::make_shared<VoiceFile>();
    file->path = dir + QStringLiteral("/studio-voice-%1s.m4a").arg(DesktopVoiceAudio::seconds(pcm.size()));
    QSaveFile out(file->path);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || cancelled->load() || !out.commit())
        return {};
    return file;
}
}

struct DesktopRecording {
    QMutex lock;
    QByteArray pcm;
    QString error;
    bool accepting = true;
    int peak = 0;
    // Only touched by deviceQueue. Buffers never keep the device alive.
    std::unique_ptr<DesktopMicrophone> microphone;

    void append(const QByteArray& input) {
        constexpr int cap = DesktopVoiceAudio::maxSeconds * DesktopVoiceAudio::bytesPerSecond;
        if (input.isEmpty() || input.size() % 2) return;
        int level = 0;
        for (qsizetype i = 0; i < input.size(); i += 2)
            level = std::max(level, qAbs(int(qFromLittleEndian<qint16>(input.constData() + i))));
        QMutexLocker guard(&lock);
        if (!accepting || !error.isEmpty()) return;
        pcm.append(input.constData(), qMin<qsizetype>(cap - pcm.size(), input.size()));
        peak = std::max(peak, level);
        if (pcm.size() >= cap) accepting = false;
    }
};

class VoiceWave final : public QWidget {
    QList<int> peaks_;
public:
    using QWidget::QWidget;
    void sample(int peak) {
        peaks_.append(peak);
        if (peaks_.size() > 256) peaks_.removeFirst();
        update();
    }
    void clear() { peaks_.clear(); update(); }
    void paintEvent(QPaintEvent*) override {
        const int stride = UiZoom::s(6), count = width()/stride;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#1378df"), UiZoom::s(3), Qt::SolidLine, Qt::RoundCap));
        for (int i = 0; i < count; ++i) {
            const auto index = peaks_.size() - count + i;
            const auto level = index < 0 ? 0 : peaks_[index];
            const auto half = 0.5 + std::sqrt(level / 32768.) * height() * 0.38;
            const auto x = i*stride + stride/2.;
            painter.drawLine(QPointF(x,height()/2.-half),QPointF(x,height()/2.+half));
        }
    }
};

DesktopVoiceInput::DesktopVoiceInput(ComposerTextEdit* editor, QPushButton* command, QPushButton* send, Actions actions)
    : QWidget(editor), editor_(editor), command_(command), send_(send), actions_(std::move(actions)) {
    setObjectName("desktopVoiceInput");
    hide();
    mic_ = new MicButton(editor);
    mic_->setAutoDefault(false);
    mic_->setObjectName("voiceInputButton");
    mic_->setAccessibleName(tr("语音输入"));
    mic_->setToolTip(tr("语音输入"));
    mic_->setCursor(Qt::PointingHandCursor);
    mic_->setAttribute(Qt::WA_Hover);
    editor_->setSecondaryLeadingAction(mic_);
    auto* line = new QHBoxLayout(this);
    auto button = [&](const char* name, const QString& label) {
        auto* result = new QPushButton(label, this);
        result->setObjectName(name);
        result->setAccessibleName(label);
        result->setCursor(Qt::PointingHandCursor);
        result->setAutoDefault(false);
        return result;
    };
    cancel_ = button("voiceCancel", QString::fromUtf8("×"));
    cancel_->setAccessibleName(tr("取消录音"));
    cancel_->setToolTip(tr("取消 (Esc)"));
    status_ = new QLabel(this);
    status_->setObjectName("voiceElapsed");
    wave_ = new VoiceWave(this);
    wave_->setObjectName("voiceWave");
    text_ = button("voiceToText", tr("转文字"));
    voice_ = button("voiceSend", tr("发语音"));
    line->addWidget(cancel_);
    line->addWidget(status_);
    line->addWidget(wave_,1);
    line->addWidget(text_);
    line->addWidget(voice_);
    UiZoom::setStyle(this, QStringLiteral(
        "#desktopVoiceInput {background:transparent;}"
        "#voiceElapsed {background:transparent;color:#171717;font-size:@detail;}"
        "#voiceCancel {border:0;color:#737373;background:transparent;font-size:23px;}"
        "#voiceCancel:hover {color:#da4141;}"
        "#voiceToText, #voiceSend {border:0;border-radius:18px;padding:0 14px;font-size:@detail;font-weight:600;}"
        "#voiceToText {color:#171717;background:#efefef;}"
        "#voiceToText:hover {color:#1378df;background:#e6f2ff;}"
        "#voiceSend {color:white;background:#171717;}"
        "#voiceSend:hover {background:#383838;}"
        "#voiceToText:disabled,#voiceSend:disabled {color:#aaa;background:#eee;}"));
    timer_ = new QTimer(this);
    timer_->setInterval(50);
    connect(timer_, &QTimer::timeout, this, &DesktopVoiceInput::tick);
    connect(mic_, &QPushButton::clicked, this, &DesktopVoiceInput::begin);
    connect(cancel_, &QPushButton::clicked, this, &DesktopVoiceInput::cancel);
    connect(voice_, &QPushButton::clicked, this, [this] { finish(false); });
    connect(text_, &QPushButton::clicked, this, [this] { finish(true); });
    connect(editor_, &QTextEdit::textChanged, this, [this] { if (active()) cancel(); });
    editor_->installEventFilter(this);
    updateMetrics();
}

DesktopVoiceInput::~DesktopVoiceInput() {
    if (cancelled_) cancelled_->store(true);
    stopCapture();
}

void DesktopVoiceInput::updateMetrics() {
    mic_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    cancel_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    layout()->setContentsMargins(0,0,0,0);
    layout()->setSpacing(UiZoom::s(8));
    for (auto* b : {voice_, text_}) b->setFixedHeight(UiZoom::s(36));
    setGeometry(UiZoom::s(12), editor_->height()-UiZoom::s(43),
                qMax(0,editor_->width()-UiZoom::s(19)), UiZoom::s(36));
    editor_->positionCornerAction();
}

bool DesktopVoiceInput::eventFilter(QObject* object, QEvent* event) {
    if (object == editor_) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) updateMetrics();
        if (active() && (event->type() == QEvent::Hide ||
            (event->type() == QEvent::EnabledChange && !editor_->isEnabled()))) cancel();
    }
    // Connector editors handle Return themselves, even in read-only mode.
    if (active() && object == editor_ && event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) return true;
    }
    if (active() && event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape &&
        (object == editor_->window() || editor_->window()->isAncestorOf(qobject_cast<QWidget*>(object)))) {
        cancel();
        return true;
    }
    return false;
}

void DesktopVoiceInput::setDictationTarget(const QString& key, QPushButton* stop) {
    if (actions_.send || key == dictationTarget_) return;
    cancel();
    dictationTarget_ = key;
    // Stop occupies this slot during execution on some backends. Restore
    // it when dictation is unavailable, including on a changed session.
    mic_->setVisible(!key.isEmpty());
    editor_->setSecondaryLeadingAction(key.isEmpty() ? stop : mic_);
}

void DesktopVoiceInput::refresh() {
    if (active() && !valid()) cancel();
}

bool DesktopVoiceInput::valid() const {
    return active() && scope_ == actions_.scope() && editor_->isVisible() && editor_->isEnabled();
}

void DesktopVoiceInput::setPhase(Phase phase) {
    phase_ = phase;
    const bool idle = phase == Phase::Idle;
    command_->setVisible(idle && !commandWasHidden_);
    mic_->setVisible(idle);
    send_->setVisible(idle);
    setVisible(!idle);
    if (idle) { editor_->positionCornerAction(); return; }
    raise();
    const bool blocked = phase == Phase::Encoding || phase == Phase::Recognizing;
    text_->setVisible(!blocked);
    voice_->setVisible(!blocked && bool(actions_.send));
    text_->setText(phase == Phase::Retry ? tr("重试") : tr("转文字"));
    text_->setEnabled(phase != Phase::Starting);
    voice_->setEnabled(phase != Phase::Starting);
    if (phase == Phase::Starting) status_->setText(tr("正在打开麦克风…"));
    if (phase == Phase::Encoding) status_->setText(tr("正在保存录音…"));
    if (phase == Phase::Recognizing) status_->setText(tr("正在转写…"));
    if (phase == Phase::Retry) status_->setText(tr("转写失败"));
    if (phase == Phase::Ready) status_->setText(tr("录音已停止"));
}

void DesktopVoiceInput::begin() {
    if (active() || !editor_->isEnabled() || !editor_->isVisible() || editor_->isReadOnly()) return;
    if (!actions_.send && dictationTarget_.isEmpty()) return;
    commandWasHidden_ = command_->isHidden();
    scope_ = actions_.scope();
    if (scope_.isEmpty()) return;
    cancelled_ = std::make_shared<std::atomic_bool>(false);
    cursor_ = editor_->textCursor();
    wasReadOnly_ = editor_->isReadOnly();
    editor_->setReadOnly(true);
    editor_->setFocus();
    qApp->installEventFilter(this);
    wave_->clear();
    setPhase(Phase::Starting);
    received_ = 0;
    lastAudio_.start();
    timer_->start();
    recording_ = std::make_shared<DesktopRecording>();
    deviceQueue().start([recording=recording_, factory=actions_.microphone, cancel=cancelled_] {
        if (cancel->load()) return;
        recording->microphone = factory();
        std::weak_ptr<DesktopRecording> weak = recording;
        auto failure = [weak](QString message) {
            if (auto r = weak.lock()) {
                QMutexLocker guard(&r->lock);
                if (r->accepting) r->error = message.isEmpty() ? QStringLiteral("麦克风不可用") : message;
            }
        };
        if (!recording->microphone) return failure(QStringLiteral("当前设备没有可用的麦克风"));
        recording->microphone->start([weak](QByteArray bytes) {
            if (auto r = weak.lock()) r->append(bytes);
        }, failure);
    });
}

void DesktopVoiceInput::tick() {
    if (!valid()) return cancel();
    if (!recording_) return;
    int size, peak;
    QString error;
    bool stopped;
    {
        QMutexLocker guard(&recording_->lock);
        size = int(recording_->pcm.size());
        peak = std::exchange(recording_->peak, 0);
        error = recording_->error;
        stopped = !recording_->accepting;
    }
    if (!error.isEmpty()) {
        cancel();
        return actions_.notice(error);
    }
    if (size == received_) {
        if (lastAudio_.elapsed() > (size ? 3500 : 30000)) {
            cancel();
            actions_.notice(tr("未收到麦克风数据，请检查设备和权限"));
        }
        return;
    }
    lastAudio_.restart();
    received_ = size;
    if (phase_ == Phase::Starting) setPhase(Phase::Recording);
    const int seconds = size / DesktopVoiceAudio::bytesPerSecond;
    status_->setText(QStringLiteral("<font color='#e44042'>●</font> %1:%2")
        .arg(seconds/60,2,10,QLatin1Char('0')).arg(seconds%60,2,10,QLatin1Char('0')));
    wave_->sample(peak);
    if (stopped) {
        stopCapture();
        setPhase(Phase::Ready);
    }
}

void DesktopVoiceInput::stopCapture() {
    auto recording = std::move(recording_);
    if (!recording) return;
    {
        QMutexLocker guard(&recording->lock);
        recording->accepting = false;
        pcm_ = std::move(recording->pcm);
    }
    // Seal the buffer now. Never wait for the device driver on the UI thread.
    deviceQueue().start([recording] {
        if (recording->microphone) recording->microphone->stop();
        recording->microphone.reset();
    });
}

void DesktopVoiceInput::cancel() {
    if (!active()) return;
    cancelled_->store(true);
    cancelled_.reset();
    qApp->removeEventFilter(this);
    timer_->stop();
    stopCapture();
    pcm_.clear();
    editor_->setReadOnly(wasReadOnly_);
    cursor_ = {};
    scope_.clear();
    setPhase(Phase::Idle);
}

void DesktopVoiceInput::finish(bool asText) {
    if (!valid() || (!asText && !actions_.send)) return cancel();
    if (phase_ != Phase::Recording && phase_ != Phase::Retry && phase_ != Phase::Ready) return;
    stopCapture();
    if (pcm_.size() < DesktopVoiceAudio::minimumBytes) {
        cancel();
        return actions_.notice(tr("录音时间太短"));
    }
    auto token = cancelled_;
    if (asText) {
        setPhase(Phase::Recognizing);
        actions_.recognize(pcm_, token, [self=QPointer<DesktopVoiceInput>(this),token](QString text, QString error) {
            if (!self || self->cancelled_ != token || self->phase_ != Phase::Recognizing) return;
            if (!self->valid()) return self->cancel();
            if (!error.isEmpty() || text.trimmed().isEmpty()) {
                self->setPhase(Phase::Retry);
                return self->actions_.notice(error.isEmpty() ? tr("未识别到文字") : error);
            }
            auto cursor = self->cursor_;
            self->cancel();
            cursor.insertText(text, QTextCharFormat());
            self->editor_->setTextCursor(cursor);
            self->editor_->setFocus();
        });
        return;
    }
    setPhase(Phase::Encoding);
    auto* watcher = new QFutureWatcher<std::shared_ptr<VoiceFile>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this,watcher,token] {
        const auto file = watcher->result();
        watcher->deleteLater();
        if (cancelled_ != token) return;
        if (!valid()) return cancel();
        if (!file) {
            setPhase(Phase::Ready);
            return actions_.notice(tr("录音编码失败，请重试或转文字"));
        }
        const auto seconds = DesktopVoiceAudio::seconds(pcm_.size());
        const bool studio = scope_.startsWith("studio/");
        const QPointer<DesktopVoiceInput> guard(this);
        const auto error = actions_.send(file->path, seconds);
        if (error.isEmpty()) file->retained = !studio;
        if (!guard || cancelled_ != token) return;
        if (!error.isEmpty()) {
            setPhase(Phase::Ready);
            return actions_.notice(error);
        }
        cancel();
    });
    watcher->setFuture(QtConcurrent::run([pcm=pcm_,token] { return save(pcm, token); }));
}
