#pragma once

#include <memory>

#include "MaiMobileHostTools.h"
#include "MaiSharedToolService.h"

// 移动适配器内部使用。平台 C API 不暴露此类型；回调槽在账号环境发布前固定，
// 正常替换账号须新建环境，不能把旧 Agent 改绑到另一个账号。
struct MaiMobileToolHostState {
    MaiMobileToolHostState();
    ~MaiMobileToolHostState();
    std::shared_ptr<MaiMobileHostDispatcher> dispatcher;
    std::shared_ptr<MaiSharedToolService> service;
};

std::shared_ptr<MaiMobileToolHostState> maiMobileToolHostState(void* handle);
