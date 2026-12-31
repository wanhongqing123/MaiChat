#pragma once

// Per-turn state drives the session row. A live provider connection alone
// never implies a running or successfully completed task.
enum class ConnectorStatus { Idle, Running, Completed, Failed, Stopped, SendFailed, Approval, Question, Deleting };
