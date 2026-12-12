#pragma once

#include <stddef.h>
#include <stdint.h>

#include "maichat_codex_agent.h"

#ifdef __cplusplus
extern "C" {
#endif

// 移动平台对进程内 Codex 的薄 C ABI，普通工具环境不依赖 MaiAgent 实例。
// create 不打开存储；libraryPath 必须来自宿主的已签名内嵌库路径。
// resolver 在原生后台线程调用；宿主绑定当前账号/代际及正常获取/强制刷新服务。
// callback context 保持到 destroy 成功；密钥不进入 configure、事件或日志。
void* maiMobileCodexCreate(void* toolHost, const char* libraryPath, void* credentialContext,
                           maichat_codex_routed_credential_callback resolver);
// request/poll 由宿主现有后台串行队列调用。request 返回受理，不等于完成。
// 首次 command=configure，options 为原生模型/路径配置；后续为原原生命令。
// options 中工具目录由共同环境注入，平台/模型不得自行增加工具。
// poll 的 events 是平台后端适配器私有输入，不能直接当 UI 文案或权限状态持久化。
// 两者返回 owned UTF-8 JSON，调用 free。预算失败明确报错，不能伪造空历史。
char* maiMobileCodexRequest(void* handle, const char* request);
char* maiMobileCodexPoll(void* handle);
// Read-only shared C++ model capability directory; no keys/network/Agent.
char* maiMobileCodexModelCatalog(void);
void maiMobileCodexFree(char* response);
// revoke 任意线程可调用，只停止这个 Codex owner，不撤销同账号其它后端。
// 账号退出还须单独 revoke 共同 toolHost。destroy wait0 为非阻塞轮询，
// 返回0才释放句柄；2/busy必须保活回调与库，不能在 Main 同步等待或从回调销毁。
void maiMobileCodexRevoke(void* handle);
int maiMobileCodexDestroy(void* handle, uint32_t waitMs);

#ifdef __cplusplus
}
#endif
