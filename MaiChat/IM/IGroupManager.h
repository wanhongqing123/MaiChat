#ifndef MAICHAT_IM_IGROUPMANAGER_H
#define MAICHAT_IM_IGROUPMANAGER_H

#include "Conversation.h"
namespace IM {
class IGroupManager {
public:
    virtual ~IGroupManager() = default;
    // Providers with account-level cursors instead use SendMessageReadReceipts.
    virtual void MarkGroupRead(const std::string&) const {}
    virtual bool OwnsDirectoryEntry(const std::string&) const { return true; }
    virtual void GetJoinedGroupList(ValueCallback<std::vector<GroupInfo>> callback) const = 0;
    // Directory lookups never expose groups outside the current membership.
    virtual void GetGroupsInfo(const std::vector<std::string>& ids,ValueCallback<std::vector<GroupInfo>> cb) const {
        GetJoinedGroupList({[ids,cb](const auto& rows) {
            std::vector<GroupInfo> result;
            for (const auto& id:ids) {
                for (const auto& row:rows) if (row.groupID==id) {
                    result.push_back(row);
                    break;
                }
            }
            if (cb.OnSuccess) cb.OnSuccess(result);
        },cb.OnError});
    }
    virtual void CreateGroup(const std::string& name, const std::vector<std::string>& members,
                             const std::string& operation, ValueCallback<GroupInfo> callback) const = 0;
    // Older providers must fail explicitly without mutating another directory.
    virtual void GetGroupMemberList(const std::string&, ValueCallback<std::vector<std::string>> cb) const {
        unsupported(cb);
    }
    virtual void KickGroupMember(const std::string&, const std::string&, ValueCallback<bool> cb) const {
        unsupported(cb);
    }
    virtual void QuitGroup(const std::string&, ValueCallback<bool> cb) const { unsupported(cb); }
};
}

#endif
