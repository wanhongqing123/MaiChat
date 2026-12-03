#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>

// Shared clipboard glyph for message actions and code-block controls.
inline QIcon makeCopyIcon(const QColor& ink, const QColor& paper = Qt::white) {
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(ink, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(16, 9, 22, 22), 5, 5);
    painter.setBrush(paper);
    painter.drawRoundedRect(QRectF(10, 16, 22, 22), 5, 5);
    painter.end();
    return QIcon(pixmap);
}
