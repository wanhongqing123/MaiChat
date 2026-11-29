#pragma once

#include <cstdint>
#include <memory>
#include <string>

class MaiSessionScheduleStore;

// Ordinary native/controller entrypoint over the same owner store as model tools.
// The host resolves and verifies a root session before calling; the JSON never
// accepts an alternate session, owner, path, credential or arbitrary origin key.
bool maiIsSessionTaskManagementOperation(const std::string& operation);
// Shared bounded wire identity predicate, also used before early host failures.
bool maiIsSessionTaskManagementIdentity(const std::string& value);
std::string maiManageSessionTasks(const std::shared_ptr<MaiSessionScheduleStore>& store, const std::string& sessionId,
                                  const std::string& requestJson, std::int64_t nowMs);
