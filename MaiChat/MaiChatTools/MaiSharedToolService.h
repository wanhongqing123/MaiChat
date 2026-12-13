#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "MaiTool.h"

struct MaiSharedToolSpec {
    MaiToolSpec tool;
    bool requiresApproval = false;
};

// 一个账号持有一份工具实现与上传状态。不同 Agent 仅适配调用/审批协议；
// 不创建 MaiAgent、会话存储或第二个推理循环。构造及注册完成后注册表不可变。
// 本类不认识 Qt；宿主寿命令牌可保活其平台适配直到最后一个工作调用返回。
class MaiSharedToolService : public std::enable_shared_from_this<MaiSharedToolService> {
public:
    MaiSharedToolService(std::unique_ptr<MaiToolRegistry> tools, std::shared_ptr<void> hostLifetime = {});
    ~MaiSharedToolService();
    static const std::vector<std::string>& accountToolNames();
    std::vector<MaiSharedToolSpec> codexSpecs(const std::string& model = {}) const;
    // 自研 Agent 的普通声明和执行仍使用原工具合同，代理只借用同一实例。
    // 它的原权限执行器继续准入，原 Agent 析构不销毁账号共享工具状态。
    void addProxies(MaiToolRegistry& destination);
    // Registration selection only; the proxy's specification, approvals,
    // cancellation and execution continue to delegate to the original tool.
    void addProxies(MaiToolRegistry& destination,
                    const std::function<bool(const std::string&)>& include);
    std::shared_ptr<std::atomic<bool>> createCancellation();
    // 账号退出/替换同步撤销；活调用保活本类直到工具返回，不能强杀进程内线程。
    void revoke();
    bool isActive() const;
    // 仅宿主传入真实账号/会话/调用上下文。authorize 是当前原生调用的实时审批
    // 权威，不是模型参数。未接审批、未知工具、取消或换号一律不进入 execute。
    // 在线程调用，不记录参数/结果。上下文中的会话是来源原始 ID，不伪造 MaiSession。
    MaiToolResult executeCodex(const std::string& name, const std::string& arguments, const MaiToolContext& context,
                               const std::function<bool()>& authorize);

private:
    std::unique_ptr<MaiToolRegistry> mTools;
    std::shared_ptr<void> mHostLifetime;
    std::atomic<bool> mActive{true};
    std::mutex mMutex;
    std::vector<std::weak_ptr<std::atomic<bool>>> mCancellations;
};
