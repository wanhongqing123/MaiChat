#pragma once

#include "MaiTool.h"

#include <functional>
#include <memory>
#include <string>

// 会话绑定无需工具审批，模型入口仍校验动作和参数；普通宿主与工具共用同一个 Session IM 实例。
using MaiMobileSessionIMBindingHandler =
    std::function<MaiToolResult(const std::string&, const MaiToolContext&)>;
std::unique_ptr<MaiTool> makeMaiMobileSessionIMBindingTool(MaiMobileSessionIMBindingHandler handler);
