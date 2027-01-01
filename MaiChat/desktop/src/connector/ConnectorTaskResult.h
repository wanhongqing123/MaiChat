#pragma once

#include "MaiConversationProtocol.h"
#include <QJsonObject>
#include <QString>

// A bounded projection of one explicitly requested turn. Tool payloads,
// previews and private reasoning never cross the result channel.
struct ConnectorTaskResult {
    QString turn, summary, status = "running";
    QString sender, slot;

    void observe(const MaiConversationEventBody& event) {
        if (turn.isEmpty() || status != "running") return;
        if (const auto* row = std::get_if<MaiConversationMessage>(&event)) {
            if (row->role != MaiConversationRole::Assistant || !row->completedMillis ||
                row->turnId != turn.toStdString()) return;
            for (const auto& part : row->parts)
                if (part.kind == MaiConversationPartKind::Text && !part.text.empty())
                    summary = QString::fromStdString(part.text).left(2048);
        } else if (const auto* end = std::get_if<MaiConversationTurnOutcome>(&event)) {
            if (end->turnId != turn.toStdString()) return;
            status = end->state == MaiConversationTurnState::Completed ? "completed" :
                     end->state == MaiConversationTurnState::Canceled ? "canceled" : "failed";
        }
    }

    QJsonObject result() const {
        QJsonObject data{{"turn_id",turn},{"status",turn.isEmpty() ? QString("unknown") : status}};
        if (status == "completed" && !summary.isEmpty()) data["summary"] = summary;
        return data;
    }
};
