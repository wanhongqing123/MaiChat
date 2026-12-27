#pragma once

#include "MaiConversationProtocol.h"

struct MaiMessage;
struct MaiToolPart;
struct MaiToolDetailPage;
// A paged read must use the same public terminal state as the matching row.
const char* maiAgentDetailState(const MaiToolDetailPage& page);
// Use the same execution facts locally and in an owner snapshot.
MaiConversationPart maiProjectAgentTool(const MaiToolPart& tool);

// 普通纯数据投影，可在来源工作线程调用。保留实际消息/片段/轮次身份及源顺序。
// 不读文件，不解析或回放工具，不下发模型续接载体、私有路径或权限凭据。
MaiConversationMessage maiProjectAgentConversationMessage(const MaiMessage& message);
