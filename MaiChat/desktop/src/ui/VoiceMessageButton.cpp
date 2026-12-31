#include "ui/VoiceMessageButton.h"

#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPolygonF>
#include <iterator>

VoiceMessageButton::VoiceMessageButton(QWidget* parent)
    : QPushButton(parent), audio_(new DesktopAudioPlayback(this)), duration_(new QLabel(this)) {
    setObjectName(QStringLiteral("messageVoiceButton"));
    setAutoDefault(false);
    setFlat(true);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    audio_->setObjectName(QStringLiteral("messageAudioPlayback"));
    duration_->setObjectName(QStringLiteral("messageVoiceDuration"));
    duration_->setAttribute(Qt::WA_TransparentForMouseEvents);
    UiZoom::setStyle(duration_, QStringLiteral("color:#596579; background:transparent; font-size:@metadata;"));
    auto* line = new QHBoxLayout(this);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(0);
    line->addStretch();
    line->addWidget(duration_, 0, Qt::AlignVCenter);
    connect(audio_, &DesktopAudioPlayback::stateChanged, this, [this] { refresh(); });
    connect(audio_, &DesktopAudioPlayback::durationChanged, this, [this] { refresh(); });
    // Progress changes only the painted bars, never the message geometry.
    connect(audio_, &DesktopAudioPlayback::positionChanged, this, [this] { update(); });
}

void VoiceMessageButton::setRecording(const QString& path, int seconds, Availability availability) {
    availability_ = availability;
    setCursor(availability == Availability::Ready || availability == Availability::Retry
                  ? Qt::PointingHandCursor : Qt::ArrowCursor);
    seconds_ = qMax(0, seconds);
    const QString source = availability == Availability::Ready ? path : QString();
    if (source != audio_->source()) audio_->setSource(source);
    refresh();
    updateGeometry();
}

bool VoiceMessageButton::playing() const {
    return audio_->state() == DesktopAudioPlayback::State::Playing ||
           audio_->state() == DesktopAudioPlayback::State::Starting;
}

void VoiceMessageButton::togglePlayback() {
    if (availability_ != Availability::Ready) return;
    if (playing()) audio_->pause();
    else audio_->play();
}

void VoiceMessageButton::hideEvent(QHideEvent* event) {
    if (playing()) audio_->pause();
    QPushButton::hideEvent(event);
}

void VoiceMessageButton::refresh() {
    using State = DesktopAudioPlayback::State;
    QString action;
    if (availability_ == Availability::Loading) action = tr("正在加载语音");
    else if (availability_ == Availability::Retry) action = tr("语音加载失败，点击重试");
    else if (availability_ == Availability::Unavailable) action = tr("语音加载失败");
    else if (audio_->state() == State::Error) action = tr("重试播放语音");
    else if (playing()) action = tr("暂停语音");
    else if (audio_->state() == State::Paused) action = tr("继续播放语音");
    else action = tr("播放语音");
    setAccessibleName(action);
    setToolTip(availability_ == Availability::Ready && audio_->state() == State::Error
                   ? action + QStringLiteral(" · ") + audio_->errorString() : action);
    const qint64 duration = audio_->durationUs() > 0 ? qMax<qint64>(1, audio_->durationUs() / 1000000) : seconds_;
    duration_->setText(QStringLiteral("%1:%2").arg(duration / 60).arg(duration % 60, 2, 10, QLatin1Char('0')));
    setAccessibleDescription(duration_->text());
    update();
}

QSize VoiceMessageButton::sizeHint() const {
    // Use the message duration for the width. Probing and playback never
    // stretch the waveform or move the surrounding time label.
    return QSize(UiZoom::s(110 + 2 * qBound(0, seconds_ - 1, 30)) + duration_->sizeHint().width(),
                 qMax(UiZoom::s(32), duration_->sizeHint().height()));
}

QSize VoiceMessageButton::minimumSizeHint() const {
    return QSize(UiZoom::s(64) + duration_->sizeHint().width(), sizeHint().height());
}

void VoiceMessageButton::paintEvent(QPaintEvent*) {
    using State = DesktopAudioPlayback::State;
    const bool loading = availability_ == Availability::Loading;
    const bool unavailable = availability_ == Availability::Unavailable;
    const bool failed = unavailable || availability_ == Availability::Retry || audio_->state() == State::Error;
    QColor accent = UiPalette::resolveColor(QColor(failed ? "#d54141" : loading ? "#8896a7" : "#1378df"));
    if (!loading && !unavailable) {
        if (isDown()) accent = accent.darker(122);
        else if (underMouse()) accent = accent.darker(108);
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal cy = height() / 2.;
    const qreal unit = UiZoom::s(32) / 32.;
    painter.save();
    painter.translate(16 * unit, cy);
    painter.scale(unit, unit);
    painter.setPen(Qt::NoPen);
    painter.setBrush(accent);
    painter.drawEllipse(QPointF(), 14, 14);
    if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
        painter.setPen(QPen(accent, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(), 15.5, 15.5);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    if (loading) {
        for (int x : {-5, 0, 5}) painter.drawEllipse(QPointF(x, 0), 1.4, 1.4);
    } else if (unavailable) {
        painter.drawRoundedRect(QRectF(-1.2, -6, 2.4, 8), 1.2, 1.2);
        painter.drawEllipse(QPointF(0, 5), 1.4, 1.4);
    } else if (failed) {
        painter.setPen(QPen(Qt::white, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(-6, -6, 12, 12), 160 * 16, -292 * 16);
        painter.drawPolyline(QPolygonF{{-6.5, -6}, {-6, -1.5}, {-2, -2.5}});
    } else if (playing()) {
        for (int x : {-5, 2}) painter.drawRoundedRect(QRectF(x, -5.5, 3, 11), 1, 1);
    } else {
        painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolygon(QPolygonF{{-3.2, -5.2}, {5.3, 0}, {-3.2, 5.2}});
    }
    painter.restore();

    // This stylized sound mark uses the existing playback clock for its
    // highlighted length. No additional audio decoding or timer is needed.
    static constexpr int bars[] = {5, 9, 15, 10, 6, 12, 21, 16, 10, 14, 7, 5, 10, 17, 12, 7, 4};
    const qreal left = 41 * unit;
    const qreal span = duration_->x() - 10 * unit - left;
    if (span < 3 * unit) return;
    const int count = qMax(1, qRound(span / (4.2 * unit)));
    const qint64 total = audio_->durationUs() > 0 ? audio_->durationUs() : qint64(seconds_) * 1000000;
    const qreal progress = total > 0 && (playing() || audio_->state() == State::Paused)
        ? qBound(0., double(audio_->positionUs()) / total, 1.) : 0.;
    const QColor muted = UiPalette::resolveColor(QColor(loading || failed ? "#adb6c2" : "#8098b0"));
    for (int i = 0; i < count; ++i) {
        const qreal x = left + (i + .5) * span / count;
        const int edge = qMin(i, count - 1 - i);
        const qreal half = qMin(bars[i % std::size(bars)], 4 + edge * 5) * unit / 2;
        painter.setPen(QPen(i < progress * count ? accent : muted, 2.4 * unit, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(x, cy - half), QPointF(x, cy + half));
    }
}
