#pragma once

#include "MaiConversationProtocol.h"
#include <QStringList>
#include <optional>

// The connector and embedded runtime report different snapshots. Keep the
// IM Markdown vocabulary here, without consulting login files or account APIs.
// Only include data from this thread. A missing measurement is not zero usage.
struct CodexStatus {
    using Policy = MaiConversationPermissionPolicy;
    QString model, effort, provider, directory, threadName, session, mode, context;
    std::optional<Policy> policy;
    QString activity = QStringLiteral("Idle");

    static std::optional<Policy> fromPolicyCode(const QString& code) {
        if (code == "full_access") return Policy::FullAccess;
        if (code == "assisted") return Policy::Assisted;
        if (code == "ask") return Policy::Ask;
        return std::nullopt;
    }

    QString markdown() const {
        QStringList rows{QStringLiteral("### OpenAI Codex")};
        const auto add = [&](const QString& label, QString value) {
            // A thread title, provider or path must not inject another field
            // or a Markdown link into a status reply.
            value.replace('\r', ' ').replace('\n', ' ');
            for (const QChar c : QStringLiteral("\\`*[]<>"))
                value.replace(QString(c), QStringLiteral("\\") + c);
            if (value.isEmpty()) value = QStringLiteral("Not reported");
            rows << "- **" + label + ":** " + value;
        };
        QString description = model;
        if (!model.isEmpty() && !effort.isEmpty()) description += " (reasoning " + effort + ")";
        add("Model", description);
        add("Model provider", provider);
        add("Directory", directory);
        QString permission;
        if (policy == Policy::FullAccess) permission = "Full Access";
        else if (policy == Policy::Assisted) permission = "Assisted";
        else if (policy == Policy::Ask) permission = "Ask";
        add("Permissions", permission);
        add("Thread name", threadName);
        add("Collaboration mode", mode == "plan" ? "Plan" :
            (mode == "build" || mode == "default") ? "Default" : QString());
        add("Session", session);
        add("Context window", context.isEmpty() ? QStringLiteral("Waiting for usage") : context);
        add("Status", activity);
        return rows.join('\n');
    }
};
