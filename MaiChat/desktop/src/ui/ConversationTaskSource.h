#pragma once

#include "agent/AgentSessionTaskDialog.h"

// Optional, local session management. The source binds the authenticated
// owner and thread. Closing that source also ends change notifications.
class ConversationTaskSource {
public:
    virtual ~ConversationTaskSource() = default;
    virtual AgentSessionTaskDialog::Request bindSessionTasks(std::function<void()> changed) = 0;
};
