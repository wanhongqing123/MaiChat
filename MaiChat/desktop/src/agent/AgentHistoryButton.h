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
            "QPushButton{background:#fafafa;color:#525252;border:1px solid #dedede;"
            "border-radius:15px;padding:6px 12px;margin:8px 0;font-weight:500;}"
            "QPushButton:hover{background:#f0f0f0;color:#171717;border-color:#d4d4d4;}"
            "QPushButton:pressed{background:#ededed;border-color:#d4d4d4;}"
            "QPushButton:focus{border-color:#171717;}"
            "QPushButton:disabled{background:#fafafa;color:#a3a3a3;border-color:#ededed;}"));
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
