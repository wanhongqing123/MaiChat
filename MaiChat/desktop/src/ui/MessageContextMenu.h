// Shared IM/creation-center menu presentation. Action behavior stays with the
// owning view; UiZoom remains in the UI layer, outside maichat_markdown.
#pragma once

#include "ui/UiPalette.h"
#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QGraphicsDropShadowEffect>

#include "ui/UiZoom.h"
#include "ui/CopyIcon.h"
#include "widgets/ActionPopup.h"

namespace MessageContextMenu {

enum class Icon { Copy, SelectAll, Quote };

// Keep the same 48px source geometry as the existing IM line icons.
inline QIcon icon(Icon kind, const QColor& color = UiPalette::resolveColor(QColor(QStringLiteral("#525252")))) {
    if (kind == Icon::Copy) return makeCopyIcon(color);
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    if (kind == Icon::SelectAll) {
        QPen pen(color, 4, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
        pen.setDashPattern({2.4, 2.4});
        painter.setPen(pen);
        painter.drawRoundedRect(QRectF(11, 11, 26, 26), 6, 6);
    } else {
        // Match the block-quote symbol in the Studio message menu.
        painter.drawLine(QPointF(7, 9), QPointF(36, 9));
        painter.drawLine(QPointF(7, 21), QPointF(7, 39));
        painter.drawLine(QPointF(18, 22), QPointF(40, 22));
        painter.drawLine(QPointF(18, 35), QPointF(34, 35));
    }
    painter.end();
    return QIcon(pixmap);
}

// Frameless/translucent together prevent a rectangular native background from
// showing outside the existing IM rounded card. Resolve zoom at each opening.
inline void applyStyle(QMenu& menu) {
  if (menu.objectName().isEmpty()) menu.setObjectName(QStringLiteral("messageActionMenu"));
  menu.setProperty("maichatPopupSurface", true);
  menu.setProperty("maichatPopupRole", QStringLiteral("message"));
  menu.setWindowFlags(menu.windowFlags() | Qt::FramelessWindowHint |
                      Qt::NoDropShadowWindowHint);
  menu.setAttribute(Qt::WA_TranslucentBackground);
  UiZoom::setStyle(&menu, QStringLiteral(R"(
        QMenu {
            background: #ffffff;
            border: 1px solid #dedede;
            border-radius: 10px;
            padding: 6px;
        }
        QMenu::item {
            background: transparent;
            color: #262626;
            font-size: @detail;
            padding: 8px 36px 8px 10px;
            border-radius: 6px;
        }
        QMenu::item:selected {
            background: #f5f5f5;
            color: #262626;
        }
        /* Explicit item colors otherwise mask the disabled palette. */
        QMenu#composerCommandMenu::item:disabled {
            background: transparent;
            color: #999999;
        }
        QMenu::icon {
            padding-left: 8px;
        }
        QMenu::separator {
            height: 1px;
            background: #f0f0f0;
            margin: 5px 6px;
        }
    )"));
}

// The same IM visual language on ordinary widgets, with explicit disabled
// feedback and keyboard focus. No QMenu or platform menu participates here.
inline void applyStyle(ActionPopup& menu) {
    menu.setProperty("maichatPopupSurface", false);
    menu.surface()->setProperty("maichatPopupSurface", true);
    menu.surface()->setProperty("maichatPopupRole", QStringLiteral("message"));
    menu.surface()->setProperty("maichatPopupRadiusFactor", 0.875);
    menu.setAttribute(Qt::WA_TranslucentBackground);
    menu.layout()->setContentsMargins(UiZoom::s(10), UiZoom::s(8), UiZoom::s(10), UiZoom::s(16));
    menu.contentLayout()->setContentsMargins(UiZoom::s(6), UiZoom::s(6), UiZoom::s(6), UiZoom::s(6));
    menu.contentLayout()->setSpacing(UiZoom::s(1));
    if (menu.surface()->graphicsEffect() == nullptr) {
        auto* shadow = new QGraphicsDropShadowEffect(menu.surface());
        shadow->setBlurRadius(UiZoom::s(20));
        shadow->setOffset(0, UiZoom::s(5));
        shadow->setColor(QColor(0, 0, 0, 26));
        menu.surface()->setGraphicsEffect(shadow);
    }
    UiZoom::setStyle(&menu, QStringLiteral(R"(
        QFrame#messageActionPopup {
            background: transparent;
            border: none;
        }
        QFrame#messageActionPopupSurface {
            background: #ffffff;
            border: 1px solid #dedede;
            border-radius: 14px;
        }
        QToolButton#messageActionPopupItem {
            background: transparent;
            border: none;
            color: #262626;
            font-size: @detail;
            padding: 8px 18px 8px 10px;
            border-radius: 8px;
            text-align: left;
        }
        QToolButton#messageActionPopupItem:hover,
        QToolButton#messageActionPopupItem:focus {
            background: #f5f5f5;
        }
        QToolButton#messageActionPopupItem:pressed {
            background: #ededed;
        }
        QToolButton#messageActionPopupItem:disabled {
            color: #a3a3a3;
            background: transparent;
        }
        QFrame#messageActionPopupSeparator {
            background: #ededed;
            border: none;
            margin: 5px 8px;
            min-height: 1px;
        }
    )"));
    for (auto* separator : menu.findChildren<QFrame*>(QStringLiteral("messageActionPopupSeparator")))
        separator->setFixedHeight(UiZoom::s(11));
    QPixmap blank(16, 16);
    blank.fill(Qt::transparent);
    for (auto* button : menu.findChildren<QToolButton*>()) {
        // Reserve the same icon column for text-only commands such as Quote.
        // Change only the row presentation, never the borrowed QAction icon.
        if (button->icon().isNull()) button->setIcon(QIcon(blank));
        button->setIconSize(QSize(UiZoom::s(16), UiZoom::s(16)));
    }
}

// Borrow the renderer's actions; never change its enabled state or callbacks.
inline void presentMarkdownMenu(ActionPopup& menu, QAction& copy, QAction& selectAll, QAction* copySource, QAction* reply) {
    copy.setIcon(icon(Icon::Copy));
    selectAll.setIcon(icon(Icon::SelectAll));
    if (copySource != nullptr) copySource->setIcon(icon(Icon::Copy));
    if (reply != nullptr) reply->setIcon(icon(Icon::Quote));
    applyStyle(menu);
}

}  // namespace MessageContextMenu
