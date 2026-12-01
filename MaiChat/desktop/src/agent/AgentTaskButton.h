// A quiet toolbar entry for the existing ordinary session-task dialog.
// The owner supplies the ordinary list request. Only a confirmed nonempty list
// exposes this entry; changing sessions invalidates old replies.
#pragma once

#include "agent/AgentSessionTaskDialog.h"
#include "ui/UiPalette.h"
#include <QJsonArray>
#include <QPointer>
#include <QUuid>
#include <QPainter>
#include <QPushButton>

#include "ui/UiZoom.h"

class AgentTaskButton final : public QPushButton {
public:
    explicit AgentTaskButton(QWidget* parent = nullptr) : QPushButton(parent) {
        hide();
        QPixmap source(48, 48);
        source.fill(Qt::transparent);
        QPainter painter(&source);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#525252"))), 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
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
            "QPushButton{background:#f5f5f5;border:1px solid transparent;border-radius:17px;padding:0;}"
            "QPushButton:hover{background:#f0f0f0;}"
            "QPushButton:pressed{background:#dedede;}"
            "QPushButton:focus{border-color:#b3b3b3;}"
            "QPushButton:disabled{background:transparent;}"));
    }

    void forgetTasks() {
        ++readGeneration_;
        hide();
    }

    void refreshTasks(const AgentSessionTaskDialog::Request& read) {
        const quint64 generation = ++readGeneration_;
        const QPointer<AgentTaskButton> guard(this);
        read({{"action", "session_task_list"}, {"limit", 1}, {"offset", 0},
              {"requestId", QUuid::createUuid().toString(QUuid::WithoutBraces)}},
             [guard, generation](const QJsonObject& reply) {
                 if (guard && generation == guard->readGeneration_ && reply.value("ok").toBool() &&
                     reply.value("tasks").isArray())
                     guard->setVisible(!reply.value("tasks").toArray().isEmpty());
             });
    }

private:
    quint64 readGeneration_ = 0;
};
