#include "ui/ConversationProtocolPresentation.h"

namespace {
std::string utf8(const QString& value) {
    const auto bytes = value.toUtf8();
    return std::string(bytes.constData(), std::size_t(bytes.size()));
}
QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
}  // namespace

MaiConversationMessage projectImConversationMessage(const RemoteIMMessage& source) {
    MaiConversationMessage result;
    result.id = utf8(source.id);
    result.role = MaiConversationRole::User;
    result.direction = source.direction == RemoteIMMessageDirection::Outgoing ? MaiConversationDirection::Outgoing
                                                                              : MaiConversationDirection::Incoming;
    switch (source.status) {
        case RemoteIMMessageStatus::Pending: result.delivery = MaiConversationDelivery::Sending; break;
        case RemoteIMMessageStatus::Sent: result.delivery = MaiConversationDelivery::Sent; break;
        case RemoteIMMessageStatus::Received: result.delivery = MaiConversationDelivery::Received; break;
        case RemoteIMMessageStatus::Failed: result.delivery = MaiConversationDelivery::Failed; break;
    }
    result.senderId = utf8(source.fromUserId);
    result.recipientId = utf8(source.toUserId);
    result.createdMillis = source.createdAtMillis;
    if (!source.text.isEmpty()) {
        MaiConversationPart body;
        // IM has an atomic SDK message identity, not invented Agent part IDs.
        body.text = utf8(source.text);
        result.parts.push_back(std::move(body));
    }
    if (source.hasQuote && !source.quote.digest.isEmpty())
        result.quote =
            MaiConversationQuote{utf8(source.quote.msgId), utf8(source.quote.digest), utf8(source.quote.senderId)};
    return result;
}

ConversationMessageView::Presentation conversationProtocolPresentation(const MaiConversationMessage& source,
                                                                       const MaiConversationPart* fragment,
                                                                       RemoteIMMessage preparedMedia,
                                                                       const QString& timestamp) {
    ConversationMessageView::Presentation result;
    result.logicalMessageId = text(source.id);
    result.message = std::move(preparedMedia);
    result.message.id = fragment && !fragment->id.empty() ? text(fragment->id) : text(source.id);
    result.message.fromUserId = text(source.senderId);
    result.message.toUserId = text(source.recipientId);
    result.message.createdAtMillis = source.createdMillis;
    result.message.direction = source.direction == MaiConversationDirection::Outgoing
                                   ? RemoteIMMessageDirection::Outgoing
                                   : RemoteIMMessageDirection::Incoming;
    switch (source.delivery) {
        case MaiConversationDelivery::Sending: result.message.status = RemoteIMMessageStatus::Pending; break;
        case MaiConversationDelivery::Sent: result.message.status = RemoteIMMessageStatus::Sent; break;
        case MaiConversationDelivery::Received: result.message.status = RemoteIMMessageStatus::Received; break;
        case MaiConversationDelivery::Failed: result.message.status = RemoteIMMessageStatus::Failed; break;
    }
    // One actual fragment per shared row. Never concatenate across an
    // intervening tool/media item or manufacture another backend part ID.
    result.message.text =
        fragment && fragment->kind == MaiConversationPartKind::Text ? text(fragment->text) : QString();
    if (source.quote)
        result.quote = ConversationMessageView::Quote{text(source.quote->messageId), text(source.quote->senderId),
                                                      text(source.quote->preview)};
    result.timestamp = timestamp;
    return result;
}
