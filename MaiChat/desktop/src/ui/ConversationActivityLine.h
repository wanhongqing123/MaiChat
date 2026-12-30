#pragma once

#include "ui/UiPalette.h"
#include "ui/UiZoom.h"

#include <QDateTime>
#include <QLabel>
#include <QPainter>
#include <QTimer>
#include <QtMath>

// IM and Creator share presentation only. A row observes its owner's clock,
// never posts an IM signal or advances the underlying task.
class ConversationActivityLine final : public QLabel {
public:
    explicit ConversationActivityLine(qint64 started, qint64 taskStarted = 0,
                                      QString title = QStringLiteral("正在执行"), QWidget* parent = nullptr)
        : QLabel(parent), title_(title) {
        setTextFormat(Qt::PlainText);
        setAttribute(Qt::WA_TranslucentBackground);
        setAutoFillBackground(false);
        setContentsMargins(UiZoom::s(29), 0, UiZoom::s(8), 0);
        setMinimumHeight(UiZoom::s(38));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto body = font();
        body.setWeight(QFont::DemiBold);
        UiZoom::setFont(this, UiZoom::TextRole::Metadata, body);
        UiZoom::setStyle(this, QStringLiteral("QLabel{color:#171717;background:transparent;border:0;}"));
        ticker_.setInterval(90);
        connect(&ticker_, &QTimer::timeout, this, [this] {
            phase_ = (phase_ + 1) % 12;
            refresh();
            update(0, 0, UiZoom::s(22), height());
        });
        setStart(started, taskStarted);
    }

    void setStart(qint64 started, qint64 taskStarted = 0) {
        started_ = started > 0 ? started : QDateTime::currentMSecsSinceEpoch();
        taskStarted_ = taskStarted > 0 ? qMin(started_, taskStarted) : started_;
        refresh();
    }

    // IM and workstations supply their own phase timestamp. Reuse the
    // animation and fixed row geometry when a tool starts or finishes.
    void setPhase(const QString& title, qint64 started, qint64 taskStarted) {
        title_ = title;
        elapsed_ = -1;
        setStart(started, taskStarted);
    }

    // A tool transition starts a new phase, while total elapsed time
    // continues to use the original turn clock.
    void setActivity(const QString& title, qint64 taskStarted) {
        if (title_ != title) {
            setPhase(title, QDateTime::currentMSecsSinceEpoch(), taskStarted);
        } else if (taskStarted > 0 && taskStarted_ != taskStarted) {
            setStart(started_,taskStarted);
        }
    }

    // Network/retry details take precedence without losing the task clock.
    void setCaption(const QString& caption) {
        caption_ = caption;
        setWordWrap(!caption.isEmpty());
        refresh();
    }

protected:
    void showEvent(QShowEvent* event) override {
        QLabel::showEvent(event);
        refresh();
        ticker_.start();
    }

    void hideEvent(QHideEvent* event) override {
        ticker_.stop();
        QLabel::hideEvent(event);
    }

    void paintEvent(QPaintEvent* event) override {
        QLabel::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        // 行布局已经与接收正文左边界对齐；转圈的外沿（含线宽）从这里开始，
        // 不再叠加旧气泡的13px内边距，后方状态文字一起平移以保持原有间隔。
        const QPointF center(UiZoom::s(10), height() / 2.0);
        const qreal innerRadius = UiZoom::s(4);
        const qreal outerRadius = UiZoom::s(9);
        const int activeSpoke = phase_ % 12;
        for (int index = 0; index < 12; ++index) {
          const int trail = (index - activeSpoke + 12) % 12;
          QColor color = UiPalette::resolveColor(QColor(QStringLiteral("#171717")));
          color.setAlpha(255 - trail * 16);
          painter.setPen(
              QPen(color, 2.0 * UiZoom::factor(), Qt::SolidLine, Qt::RoundCap));
          const qreal angle =
              qDegreesToRadians(static_cast<qreal>(index * 30 - 90));
          const QPointF direction(qCos(angle), qSin(angle));
          painter.drawLine(center + direction * innerRadius,
                           center + direction * outerRadius);
        }
    }

private:
    static QString duration(qint64 seconds) {
        if (seconds < 60) return QStringLiteral("%1秒").arg(seconds);
        return QStringLiteral("%1分%2秒").arg(seconds / 60).arg(seconds % 60);
    }

    void refresh() {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        const auto elapsed = qMax<qint64>(0, (now - started_) / 1000);
        const auto total = qMax<qint64>(0, (now - taskStarted_) / 1000);
        if (elapsed == elapsed_ && total == total_ && caption_ == paintedCaption_) return;
        elapsed_ = elapsed;
        total_ = total;
        paintedCaption_ = caption_;
        const QString value = caption_.isEmpty()
            ? QStringLiteral("%1%2，任务总耗时%3").arg(title_, duration(elapsed), duration(total))
            : caption_;
        if (value == text()) return;
        setText(value);
        setAccessibleName(value);
    }

    QString title_;
    QString caption_;
    QString paintedCaption_;
    qint64 elapsed_ = -1;
    qint64 total_ = -1;
    QTimer ticker_;
    int phase_ = 0;
    qint64 started_ = 0;
    qint64 taskStarted_ = 0;
};
