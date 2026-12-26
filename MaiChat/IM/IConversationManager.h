#ifndef MAICHAT_IM_ICONVERSATIONMANAGER_H
#define MAICHAT_IM_ICONVERSATIONMANAGER_H

#include "Conversation.h"
namespace IM {
class IConversationManager {
public:
    virtual ~IConversationManager() = default;
    virtual void GetConversationList(const std::string& cursor, std::uint32_t count,
                                     ValueCallback<Page<Conversation>> callback) const = 0;
    virtual void GetTotalUnreadMessageCount(ValueCallback<std::uint64_t> callback) const = 0;
};
}

#endif
