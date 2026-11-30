// Shared local/remote history action. This only presents the panel's existing
// enabled state; requests, cursors and retry/error handling stay in the panel.
#pragma once

#include "ui/UiZoom.h"

#include <QEvent>
#include <QIcon>
#include <QPushButton>
#include <QSizePolicy>
#include <QStyle>

class AgentHistoryButton final : public QPushButton {
public:
    explicit AgentHistoryButton(const QString& idleText, QWidget* parent, bool disabledMeansLoading = false)
        : QPushButton(idleText, parent), idleText_(idleText), disabledMeansLoading_(disabledMeansLoading) {
        setFlat(false);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setMinimumWidth(UiZoom::s(168));
        setMinimumHeight(UiZoom::s(44));
        setIconSize(QSize(UiZoom::s(16), UiZoom::s(16)));
        const QIcon arrow(QStringLiteral(":/maichat/icons/arrow-up.svg"));
        setIcon(arrow.isNull() ? style()->standardIcon(QStyle::SP_ArrowUp) : arrow);
        setToolTip(QStringLiteral("按页查看会话中更早的消息"));
        UiZoom::setFont(this, UiZoom::TextRole::Metadata, font());
        UiZoom::setStyle(this, QStringLiteral(
            "QPushButton{background:#f8fafc;color:#526273;border:1px solid #dbe5ef;"
            "border-radius:15px;padding:6px 12px;margin:8px 0;font-weight:500;}"
            "QPushButton:hover{background:#eef6fd;color:#0b67b7;border-color:#c6dcef;}"
            "QPushButton:pressed{background:#e2effb;border-color:#a8cce8;}"
            "QPushButton:focus{border-color:#7cb3e3;}"
            "QPushButton:disabled{background:#f7f9fb;color:#98a2b3;border-color:#e8edf3;}"));
    }

protected:
    void changeEvent(QEvent* event) override {
        QPushButton::changeEvent(event);
        // Only the remote panel disables this control during its existing read.
        // Do not invent asynchronous loading or an error state for local reads.
        if (disabledMeansLoading_ && event->type() == QEvent::EnabledChange)
            setText(isEnabled() ? idleText_ : QStringLiteral("正在加载…"));
    }

private:
    QString idleText_;
    bool disabledMeansLoading_;
};
