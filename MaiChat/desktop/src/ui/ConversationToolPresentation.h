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
    // Native Codex pages contain a verbatim command. Structured sources mark
    // its extent before any options, without retaining a second command body.
    std::optional<qsizetype> shellCommandLength;
};

struct ConversationToolFieldRequest {
    QString messageId;
    QString partId;
    ConversationToolField field = ConversationToolField::Input;
};
