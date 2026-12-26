#pragma once
#include "MaiIMMessageManager.h"

namespace MaiIM {
// The platform supplies an authenticated JSON POST, scoped to one login.
// Operation IDs come from the durable local row and never change on retry.
using ChatReply = std::function<void(int, std::string)>;
using ChatPost = std::function<void(std::string, std::string, ChatReply)>;
MessageManager::Transport ChatTransport(ChatPost post);
}
