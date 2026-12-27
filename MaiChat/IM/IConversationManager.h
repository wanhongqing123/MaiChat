#ifndef MAICHAT_IM_ICONVERSATIONMANAGER_H
#define MAICHAT_IM_ICONVERSATIONMANAGER_H

#include "Conversation.h"
namespace IM {
class IConversationManager {
public:
    virtual ~IConversationManager() = default;
    virtual void SetPreferences(const std::string& peer,const std::string& group,std::optional<bool> pinned,std::optional<bool> muted,ValueCallback<bool> cb) const { unsupported(cb); }
    virtual void GetPreferences(ValueCallback<std::vector<RoomPreference>> cb) const { unsupported(cb); }
    virtual void GetConversationList(const std::string& cursor, std::uint32_t count,
                                     ValueCallback<Page<Conversation>> callback) const = 0;
    virtual void GetTotalUnreadMessageCount(ValueCallback<std::uint64_t> callback) const = 0;
};
}

#endif
