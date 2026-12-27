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
    result.role = source.origin == RemoteIMMessageOrigin::Machine || source.hasToolCard
                      ? MaiConversationRole::Assistant : MaiConversationRole::User;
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
    // One atomic IM row may contain a caption and one attachment. The
    // attachment reference is resolved by the host, never a filesystem path.
    const auto append = [&](MaiConversationPartKind kind) -> MaiConversationPart& {
        auto& part = result.parts.emplace_back();
        part.id = result.id;
        part.createdMillis = result.createdMillis;
        part.kind = kind;
        return part;
    };
    if (source.hasToolCard && source.toolCardPresentation) {
        const auto& card = *source.toolCardPresentation;
        auto& tool = append(MaiConversationPartKind::Tool);
        result.turnId = utf8(card.card["turnId"].toString());
        tool.toolName = utf8(card.card["toolType"].toString());
        const auto item = card.card["item"].toObject();
        if (item["durationMs"].isDouble()) tool.durationMillis = item["durationMs"].toDouble();
        if (item["exitCode"].isDouble()) tool.exitCode = item["exitCode"].toInt();
        using State = MaiConversationToolState;
        if (card.state == "completed") tool.toolState = State::Completed;
        else if (card.state == "error") tool.toolState = State::Failed;
        else if (card.state == "pending") tool.toolState = State::Pending;
        else if (card.state == "running") tool.toolState = State::Running;
        else if (card.state == "canceled" || card.state == "cancelled") tool.toolState = State::Canceled;
    } else {
        const auto caption = [&] {
            if (!source.text.isEmpty()) append(MaiConversationPartKind::Text).text = utf8(source.text);
        };
        if (source.captionAbove) caption();
        if (source.hasImage || source.hasVoice || source.hasVideo || source.hasFile) {
            using Kind = MaiConversationPartKind;
            auto& media = append(source.hasImage ? Kind::Image : source.hasVoice ? Kind::Audio :
                                 source.hasVideo ? Kind::Video : Kind::File);
            media.attachmentId = result.id;
            if (!source.text.isEmpty()) media.id += ":media";
            if (source.hasVoice) media.durationMillis = 1000.0 * source.voice.durationSeconds;
            else if (source.hasVideo && source.video.durationSeconds > 0)
                media.durationMillis = 1000.0 * source.video.durationSeconds;
        }
        if (!source.captionAbove) caption();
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
    if (!result.message.hasToolCard)
        result.message.text =
            fragment && fragment->kind == MaiConversationPartKind::Text ? text(fragment->text) : QString();
    if (source.quote)
        result.quote = ConversationMessageView::Quote{text(source.quote->messageId), text(source.quote->senderId),
                                                      text(source.quote->preview)};
    result.timestamp = timestamp;
    return result;
}
