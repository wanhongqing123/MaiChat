#pragma once

#include "MaiConversationProtocol.h"
#include <QDateTime>
#include <QJsonObject>
#include <QLocale>
#include <QStringList>
#include <cmath>
#include <QRegularExpression>
#include <optional>

// The connector and embedded runtime report different snapshots. Keep the
// IM Markdown vocabulary here. This formatter takes only scoped, displayable data.
// Only include data from this thread. A missing measurement is not zero usage.
struct CodexStatus {
    using Policy = MaiConversationPermissionPolicy;
    QString model, effort, provider, directory, threadName, session, mode, context;
    // Only the connector can supply the owner's subscription details.
    // Never infer a ChatGPT plan from a MaiChat model route.
    QString version, instructions, account, summaries;
    QStringList limits;

    // Keep only the two numeric windows. Neither raw headers nor account
    // payloads should be copied into a display snapshot or remote command.
    struct Window {
        double used = -1;
        int minutes = 0;
        qint64 reset = 0;
        QString line() const {
            if (!std::isfinite(used) || used < 0 || minutes <= 0) return {};
            const auto period = minutes == 7 * 24 * 60 ? QStringLiteral("Weekly")
                              : minutes % 60 == 0 ? QString::number(minutes / 60) + "h"
                                                  : QString::number(minutes) + "m";
            // The native API can report fractional or overdrawn windows.
            const double left = qMax(0.0, 100.0 - used);
            auto result = period + " limit: " + QString::number(left, 'g', 5) + "% left";
            if (reset > 0 && reset < 253402300800LL)
                result += " (resets " + QLocale(QLocale::English).toString(
                    QDateTime::fromSecsSinceEpoch(reset).toLocalTime(), "HH:mm 'on' d MMM") + ")";
            return result;
        }
        static Window fromConnector(const QJsonObject& data) {
            return {data["usedPercent"].toDouble(-1), data["windowDurationMins"].toInt(),
                    data["resetsAt"].toInteger()};
        }
        static Window fromCore(const QJsonObject& data) {
            return {data["used_percent"].toDouble(-1), data["window_minutes"].toInt(),
                    data["resets_at"].toInteger()};
        }
    };
    std::optional<Policy> policy;
    QString activity = QStringLiteral("Idle");

    static std::optional<Policy> fromPolicyCode(const QString& code) {
        if (code == "full_access") return Policy::FullAccess;
        if (code == "assisted") return Policy::Assisted;
        if (code == "ask") return Policy::Ask;
        return std::nullopt;
    }

    QString markdown() const {
        QString heading = QStringLiteral("## OpenAI Codex");
        if (!version.isEmpty()) heading += " (v" + version + ")";
        QStringList rows{heading, QString()};
        if (!account.isEmpty())
            rows << QStringLiteral("- **Usage:** https://chatgpt.com/settings/usage for up-to-date information on rate limits and credits");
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
        // Match the IM report's display spelling without changing routing IDs.
        static const QRegularExpression gpt(QStringLiteral("^gpt-([0-9]+(?:\\.[0-9]+)?)(?:-([a-z]+))?$"));
        const auto match = gpt.match(model);
        if (match.hasMatch()) {
            description = "GPT-" + match.captured(1);
            const auto family = match.captured(2);
            if (!family.isEmpty()) description += "-" + family.left(1).toUpper() + family.mid(1);
        }
        QStringList details;
        if (!effort.isEmpty()) details << "reasoning " + effort;
        if (!summaries.isEmpty()) details << "summaries " + summaries;
        if (!model.isEmpty() && !details.isEmpty()) description += " (" + details.join(", ") + ")";
        add("Model", description);
        add("Model provider", provider);
        add("Directory", directory);
        QString permission;
        if (policy == Policy::FullAccess) permission = "Full Access";
        else if (policy == Policy::Assisted) permission = "Assisted";
        else if (policy == Policy::Ask) permission = "Ask";
        add("Permissions", permission);
        if (!instructions.isEmpty()) add("Agents.md", instructions);
        if (!account.isEmpty()) add("Account", account);
        if (!threadName.isEmpty()) add("Thread name", threadName);
        add("Collaboration mode", mode == "plan" ? "Plan" :
            (mode == "build" || mode == "default") ? "Default" : QString());
        add("Session", session);
        add("Context window", context.isEmpty() ? QStringLiteral("Waiting for usage") : context);
        if (!activity.isEmpty() && activity != "Idle") add("Status", activity);
        if (!limits.isEmpty()) {
            rows << QString() << "### Limits" << QString();
            for (const auto& limit : limits) rows << "- " + limit;
        }
        return rows.join('\n');
    }
};
