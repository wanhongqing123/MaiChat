// Application chrome uses the shared neutral/red color contract. Media pixels
// and user-provided artwork never pass through this palette.
#pragma once

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyleFactory>
#include <QVariant>
#include <QWidget>

#include "markdown/TypographyTokens.h"
#include "markdown/PresentationColors.h"

namespace UiPalette {
inline QColor resolveColor(const QColor& source) {
    QColor result(PresentationColors::resolveHex(source.name(QColor::HexRgb)));
    result.setAlpha(source.alpha());
    return result;
}
inline QString resolveStyle(const QString& source) { return PresentationColors::resolveStyle(source); }
inline bool fixedDark(const QWidget* owner) {
    for (auto* widget = owner; widget; widget = widget->parentWidget())
        if (widget->property("maichatFixedDark").toBool()) return true;
    return false;
}
inline void setStyleSheet(QWidget* owner, const QString& source) {
    owner->setStyleSheet(fixedDark(owner) ? source : resolveStyle(source));
}
inline QColor text() { return QColor(QString::fromLatin1(TypographyTokens::kTextColor)); }
inline QColor secondary() { return QColor(QString::fromLatin1(TypographyTokens::kSecondaryColor)); }
inline QColor accent() { return QColor(QString::fromLatin1(TypographyTokens::kAccentColor)); }
inline QColor danger() { return QColor(QString::fromLatin1(TypographyTokens::kDangerColor)); }
inline QColor popupBorder(bool dark = false) {
    return QColor(QString::fromLatin1(dark ? TypographyTokens::kPopupBorderDarkColor : TypographyTokens::kPopupBorderColor));
}
// Explicit application-popup opt-ins; do not change input focus or the
// generated generic palette contract when lightening a painted outer edge.
inline constexpr qreal kLightPopupBorderWidth = 1.0;
inline QColor lightPopupBorder() { return QColor(QString::fromLatin1(TypographyTokens::kBorderColor)); }

// Mark the painted surface, not a transparent carrier or dimming layer. This
// shared rule is reapplied by UiZoom so every application popup keeps a visible
// outline after font/zoom preference changes.
inline QString decorateStyle(QWidget* owner, QString source) {
    auto surfaces = owner->findChildren<QWidget*>();
    surfaces.prepend(owner);
    for (auto* surface : surfaces) {
        if (!surface->property("maichatPopupSurface").toBool() || surface->objectName().isEmpty()) continue;
        const QVariant radiusFactor = surface->property("maichatPopupRadiusFactor");
        const double radius = TypographyTokens::kPopupRadius * (radiusFactor.isValid() ? radiusFactor.toDouble() : 1.0);
        // Only explicitly marked popup chrome opts into the lighter edge.
        // Untagged surfaces retain the configured generic boundary contract.
        const QString role = surface->property("maichatPopupRole").toString();
        const bool light = role == QStringLiteral("message") || role == QStringLiteral("dialog");
        source += QStringLiteral("\nQWidget#%1[maichatPopupSurface=\"true\"]{border:%2px solid %3;border-radius:%4px;}\n")
                      .arg(surface->objectName()).arg(light ? kLightPopupBorderWidth : TypographyTokens::kPopupBorderWidth)
                      .arg(QString::fromLatin1(light ? TypographyTokens::kBorderColor : TypographyTokens::kPopupBorderColor))
                      .arg(radius);
    }
    return source;
}

// Desktop currently has a single light application theme. Supplying all native
// control roles prevents OS accent colors from reintroducing blue selection or
// links beside the explicitly styled application surfaces.
inline void apply(QApplication& app) {
    // Native Windows indicators can ignore QPalette and retain the OS accent.
    // Fusion respects the shared palette for application controls on both hosts;
    // platform file pickers and media renderers keep their own presentation.
    if (auto* style = QStyleFactory::create(QStringLiteral("Fusion"))) app.setStyle(style);
    QPalette palette;
    const QColor panel(QString::fromLatin1(TypographyTokens::kPanelColor));
    palette.setColor(QPalette::Window, panel);
    palette.setColor(QPalette::WindowText, text());
    palette.setColor(QPalette::Base, panel);
    palette.setColor(QPalette::AlternateBase, QColor(QString::fromLatin1(TypographyTokens::kTableAlternateColor)));
    palette.setColor(QPalette::Text, text());
    palette.setColor(QPalette::Button, QColor(QString::fromLatin1(TypographyTokens::kAccentSoftColor)));
    palette.setColor(QPalette::ButtonText, text());
    palette.setColor(QPalette::ToolTipBase, panel);
    palette.setColor(QPalette::ToolTipText, text());
    palette.setColor(QPalette::Highlight, QColor(QString::fromLatin1(TypographyTokens::kSelectionColor)));
    palette.setColor(QPalette::HighlightedText, QColor(QString::fromLatin1(TypographyTokens::kSelectionTextColor)));
    palette.setColor(QPalette::Link, QColor(QString::fromLatin1(TypographyTokens::kLinkColor)));
    palette.setColor(QPalette::LinkVisited, QColor(QString::fromLatin1(TypographyTokens::kLinkColor)));
    palette.setColor(QPalette::Light, Qt::white);
    palette.setColor(QPalette::Midlight, QColor(QStringLiteral("#ededed")));
    palette.setColor(QPalette::Mid, QColor(QString::fromLatin1(TypographyTokens::kControlBorderColor)));
    palette.setColor(QPalette::Dark, popupBorder());
    palette.setColor(QPalette::Shadow, Qt::black);
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(QString::fromLatin1(TypographyTokens::kDisabledColor)));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(QString::fromLatin1(TypographyTokens::kDisabledColor)));
    app.setPalette(palette);
    // Keep the existing compact, arrow-free scrollbar language when Fusion is
    // used for neutral native controls. This styles chrome, never media pixels.
    app.setStyleSheet(resolveStyle(app.styleSheet() + QStringLiteral(R"(
        /* Application tooltip chrome only; native pickers and input focus keep their roles. */
        QToolTip {background:#ffffff;color:#171717;border:1px solid #dedede;border-radius:4px;padding:6px 8px;}
        QScrollBar:vertical {background:transparent;width:8px;margin:0;}
        QScrollBar:horizontal {background:transparent;height:8px;margin:0;}
        QScrollBar::handle:vertical {background:#b3b3b3;border-radius:4px;min-height:24px;}
        QScrollBar::handle:horizontal {background:#b3b3b3;border-radius:4px;min-width:24px;}
        QScrollBar::handle:hover {background:#737373;}
        QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;border:0;}
        QScrollBar::add-line:horizontal,QScrollBar::sub-line:horizontal {width:0;border:0;}
        QScrollBar::up-arrow,QScrollBar::down-arrow,QScrollBar::left-arrow,QScrollBar::right-arrow {image:none;}
        QScrollBar::add-page,QScrollBar::sub-page {background:transparent;}
    )")));
}
}  // namespace UiPalette
