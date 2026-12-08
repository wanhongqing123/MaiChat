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
            const int before = bar->value();
            if (bar->sliderPosition() > before) stop();
            const quint64 generation = generation_;
            QTimer::singleShot(0, this, [this, before, generation] {
                if (area_ && generation == generation_ && area_->verticalScrollBar()->value() < before) queue();
            });
        });
    }

    // A→B→A is a new page instance even when the identity string returns to A.
    void reset() { ++generation_; thumbHeld_ = false; }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Wheel) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            if (wheel->angleDelta().y() < 0 || wheel->pixelDelta().y() < 0) stop();
            else if (wheel->angleDelta().y() > 0 || wheel->pixelDelta().y() > 0) queue();
        }
        return false;
    }

private:
    void stop() { reset(); if (cancel_) cancel_(); }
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
};
