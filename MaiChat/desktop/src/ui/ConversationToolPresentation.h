#pragma once

#include <QMap>
#include <QString>
#include <optional>

// Ordinary UI values, not a Core/SDK/wire format. The source backend alone owns
// byte offsets, revisions, budgets, cancellation and page accumulation.
enum class ConversationToolField { Input, WorkingDirectory, Output, Error };
QString conversationToolFieldName(ConversationToolField field);
std::optional<ConversationToolField> conversationToolField(const QString& name);

struct ConversationToolFieldPresentation {
    QString text;
    QString button;
    bool visible = true;
    bool canLoad = false;
    bool enabled = true;
    bool invalidUtf8 = false;
};

struct ConversationToolPresentation {
    QString messageId;
    QString partId;
    QString toolName;
    QString displayName;
    QString state;
    QString detailSummary;
    QString note;
    QMap<ConversationToolField, ConversationToolFieldPresentation> fields;
    bool expanded = false; // Per-member detail, separate from the outer run disclosure.
    bool externalConnector = false; // Remote host Codex tools are not native Agent tools.
};

struct ConversationToolFieldRequest {
    QString messageId;
    QString partId;
    ConversationToolField field = ConversationToolField::Input;
};
