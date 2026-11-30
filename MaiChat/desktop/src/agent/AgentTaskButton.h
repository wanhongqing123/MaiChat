// A quiet toolbar entry for the existing ordinary session-task dialog.
// Only presentation lives here; callers retain accessibility, owner-state
// tooltips and their original clicked handlers.
#pragma once

#include <QPainter>
#include <QPushButton>

#include "ui/UiZoom.h"

class AgentTaskButton final : public QPushButton {
public:
    explicit AgentTaskButton(QWidget* parent = nullptr) : QPushButton(parent) {
        QPixmap source(48, 48);
        source.fill(Qt::transparent);
        QPainter painter(&source);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(QColor(QStringLiteral("#4c5866")), 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        // Three light list rows match the task-panel entry's visual language.
        for (const int y : {11, 24, 37}) {
            painter.drawEllipse(QRectF(7, y - 3, 6, 6));
            painter.drawLine(QPointF(21, y), QPointF(40, y));
        }
        painter.end();
        setIcon(QIcon(source));
        setIconSize(QSize(UiZoom::s(19), UiZoom::s(19)));
        setFixedSize(UiZoom::s(34), UiZoom::s(34));
        setCursor(Qt::PointingHandCursor);
        UiZoom::setStyle(this, QStringLiteral(
            "QPushButton{background:#f5f7fa;border:1px solid transparent;border-radius:17px;padding:0;}"
            "QPushButton:hover{background:#eef2f6;}"
            "QPushButton:pressed{background:#e2e8f0;}"
            "QPushButton:focus{border-color:#93b4d8;}"
            "QPushButton:disabled{background:transparent;}"));
    }
};
