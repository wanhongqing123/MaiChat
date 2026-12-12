#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#include "MaiTool.h"

// 内部移动宿主调用票据。只在同步 native callback 的寿命内有效；
// 平台复制 ID 不延长权限。取消指针在 finish 后不再访问，避免晚到 UI 读取栈数据。
class MaiMobileToolInvocation {
public:
    static std::shared_ptr<MaiMobileToolInvocation> create(const MaiToolContext* context,
                                                           std::shared_ptr<std::atomic<bool>> binding);
    ~MaiMobileToolInvocation();
    bool isCurrent() const;
    void finish();
    const std::string& json() const;

private:
    MaiMobileToolInvocation();
    std::string mId;
    std::string mJson;
    std::shared_ptr<std::atomic<bool>> mBinding;
    mutable const std::atomic<bool>* mCancel = nullptr;
    mutable std::mutex mMutex;
    mutable bool mActive = true;
};
