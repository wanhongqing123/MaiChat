#pragma once
#include "MaiIMMessageManager.h"

namespace MaiIM {
// The platform supplies an authenticated JSON POST, scoped to one login.
// Operation IDs come from the durable local row and never change on retry.
// The platform transfers bytes only to a URL validated by the SDK. It must
// verify the digest before completing and never forward account headers.
using ChatTransfer = std::function<void(const std::string&, const std::string&, const std::string&,
    std::uint64_t, const std::string&, std::function<void(bool)>)>;
MessageManager::Transport ChatTransport(ChatPost post);
MessageManager::Transport ChatTransport(ChatPost post, ChatTransfer transfer);
void DownloadFile(ChatPost post, ChatTransfer transfer, const std::string& messageJSON,
                  const std::string& destination, std::function<void(bool)> done);
}
