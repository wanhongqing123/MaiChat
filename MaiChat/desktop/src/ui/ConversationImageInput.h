#pragma once

#include "MaiConversationProtocol.h"
#include <QImage>
#include <QList>

// Optional, local-only input. Pass owned pixels, never file names from the
// clipboard or a serialized command. The host resolves its own workspace.
class ConversationImageInput {
public:
    virtual ~ConversationImageInput() = default;
    virtual void dispatchImages(MaiConversationCommand command, QList<QImage> images) = 0;
};
