#pragma once

#include <QAbstractScrollArea>
#include <QPointer>
#include <QScrollBar>
#include <QTimer>
#include <QWheelEvent>
#include <functional>

// One scroll-intent policy for IM and local/remote creation conversations.
// Layout/range changes never request a page. Hosts supply their authoritative
// availability/loading state and asynchronous read adapter; no storage runs here.
class ConversationHistoryTrigger final : public QObject {
public:
    ConversationHistoryTrigger(QAbstractScrollArea* area, QObject* owner,
                               std::function<bool()> available, std::function<void()> load,
                               std::function<void()> cancel = {})
        : QObject(owner), area_(area), available_(std::move(available)), load_(std::move(load)),
          cancel_(std::move(cancel)) {
        area->viewport()->installEventFilter(this);
        auto* bar = area->verticalScrollBar();
        connect(bar, &QAbstractSlider::sliderPressed, this, [this, bar] {
            ++userRevision_;
            stop();
            thumbHeld_ = true;
            thumbStart_ = bar->value();
        });
        connect(bar, &QAbstractSlider::sliderReleased, this, [this, bar] {
            const bool movedOlder = thumbHeld_ && bar->value() < thumbStart_;
            thumbHeld_ = false;
            if (movedOlder) queue();
        });
        connect(bar, &QAbstractSlider::actionTriggered, this, [this, bar](int) {
            // ScrollArea may also translate a wheel into a scrollbar action.
            // Classify that event once below; it must not bypass its modifiers
            // or horizontal axis policy through this keyboard/scrollbar path.
            if (wheelActionsSuppressed_) return;
            const int before = bar->value();
            if (bar->sliderPosition() != before) ++userRevision_;
            // A direction reversal while holding the thumb cancels prefetch,
            // but retains the original press position until release. Explicit
            // owner reset still removes that drag's qualification entirely.
            if (bar->sliderPosition() > before) cancelPrefetch();
            const quint64 generation = generation_;
            QTimer::singleShot(0, this, [this, before, generation] {
                if (area_ && generation == generation_ && area_->verticalScrollBar()->value() < before) queue();
            });
        });
    }

    // A→B→A is a new page instance even when the identity string returns to A.
    void reset() { ++generation_; thumbHeld_ = false; }
    // User intent only: hosts can reject a deferred viewport restore after a
    // newer gesture without duplicating wheel/modifier/axis policy.
    quint64 userRevision() const {
        return userRevision_;
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Wheel) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            wheelActionsSuppressed_ = true;
            const quint64 wheelEvent = ++wheelEvent_;
            QTimer::singleShot(0, this, [this, wheelEvent] {
                if (wheelEvent == wheelEvent_) wheelActionsSuppressed_ = false;
            });
            // Pixel deltas are authoritative on trackpads. Modified gestures
            // belong to zoom/code horizontal scrolling, never history paging.
            const QPoint delta = wheel->pixelDelta().isNull() ? wheel->angleDelta() : wheel->pixelDelta();
            if (wheel->modifiers() != Qt::NoModifier || qAbs(delta.y()) <= qAbs(delta.x())) return false;
            ++userRevision_;
            if (delta.y() < 0)
                stop();
            else if (delta.y() > 0)
                queue();
        }
        return false;
    }

private:
    void cancelPrefetch() { ++generation_; if (cancel_) cancel_(); }
    void stop() { thumbHeld_ = false; cancelPrefetch(); }
    void queue() {
        const quint64 generation = generation_;
        QTimer::singleShot(0, this, [this, generation] {
            if (!area_ || generation != generation_) return;
            auto* bar = area_->verticalScrollBar();
            if (!bar->isSliderDown() && bar->value() <= qMax(160, bar->pageStep()) && available_()) load_();
        });
    }
    QPointer<QAbstractScrollArea> area_;
    std::function<bool()> available_;
    std::function<void()> load_;
    std::function<void()> cancel_;
    quint64 generation_ = 0;
    bool thumbHeld_ = false;
    int thumbStart_ = 0;
    bool wheelActionsSuppressed_ = false;
    quint64 wheelEvent_ = 0;
    quint64 userRevision_ = 0;
};
