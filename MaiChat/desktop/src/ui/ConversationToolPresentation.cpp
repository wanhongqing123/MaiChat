#include "ui/ConversationToolPresentation.h"

QString conversationToolFieldName(ConversationToolField field) {
    switch (field) {
        case ConversationToolField::Input: return QStringLiteral("input");
        case ConversationToolField::WorkingDirectory: return QStringLiteral("cwd");
        case ConversationToolField::Output: return QStringLiteral("output");
        case ConversationToolField::Error: return QStringLiteral("error");
    }
    return {};
}

std::optional<ConversationToolField> conversationToolField(const QString& name) {
    for (auto field : {ConversationToolField::Input, ConversationToolField::WorkingDirectory,
                       ConversationToolField::Output, ConversationToolField::Error})
        if (conversationToolFieldName(field) == name) return field;
    return std::nullopt;
}
