#pragma once

#include "MaiConversationProtocol.h"
#include "ui/ConversationMessageView.h"

// Build once per outgoing message, never across neighbouring sends. Only a
// single text part and displayable photos can share a caption. Each photo
// retains its own attachment identity, retry action and download lifetime.
class ConversationImageGroup {
public:
    void addText(qsizetype index, const QString& value);
    void addImage(qsizetype index);
    void exclude() { eligible_ = false; }
    bool groupsCaption() const { return eligible_ && first_ >= 0 && text_ >= 0; }
    qsizetype captionIndex() const { return groupsCaption() ? text_ : -1; }
    QString captionFor(qsizetype index) const { return groupsCaption() && index == first_ ? caption_ : QString(); }
    qsizetype timestampIndex() const { return groupsCaption() ? first_ : last_; }

private:
    bool eligible_ = true;
    qsizetype text_ = -1;
    qsizetype first_ = -1;
    qsizetype last_ = -1;
    QString caption_;
};

// Source adapters retain backend actions/media preparation. Ordinary identity,
// direction, text, quote and delivery enter the ONE shared row through the same
// neutral protocol values, without passing a backend SDK/Core record to it.
MaiConversationMessage projectImConversationMessage(const RemoteIMMessage& source);
ConversationMessageView::Presentation conversationProtocolPresentation(const MaiConversationMessage& message,
                                                                       const MaiConversationPart* fragment,
                                                                       RemoteIMMessage preparedMedia = {},
                                                                       const QString& timestamp = {});

// IM, Studio and remote Agent rows retain one caption, even if the typed
// attachment precedes it. Actions on a fragment target the logical message.
ConversationMessageView::Presentation atomicConversationPresentation(
    const RemoteIMMessage& message, const QString& timestamp, const QString& logicalId = {});
