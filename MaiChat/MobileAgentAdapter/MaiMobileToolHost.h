#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef const char* (*MaiMobileHostToolHandler)(void* context, const char* toolName, const char* argumentsJson);
typedef void (*MaiMobileHostToolResponseFree)(void* context, const char* response);
typedef void (*MaiMobileHostToolContextRelease)(void* context);
// invocationJSON is trusted native metadata, separate from model arguments:
// id/sessionId/turnId/callId/workspace. Platform dispatch must check its live
// ticket on the actual UI thread immediately before any side effect.
typedef const char* (*MaiMobileHostToolHandlerV2)(void* context, const char* toolName, const char* argumentsJson,
                                                  const char* invocationJSON);

// 账号拥有的宿主工具环境，不创建任何 Agent 或会话库。宿主回调组合须全部有效，
// context 的所有权仅在 create 成功时转入，最后一个借用者退出后 release 一次。
// 由已有后台串行队列创建/销毁；revoke 可任意线程调用，立即拒绝新调用并取消活调用。
// 各 Agent 只借用环境，同账号的原工具实现/状态不因选择后端而复制。
void* maiMobileToolHostCreate(void* context, MaiMobileHostToolHandler handler,
                              MaiMobileHostToolResponseFree responseFree,
                              MaiMobileHostToolContextRelease contextRelease);
void* maiMobileToolHostCreateV2(void* context, MaiMobileHostToolHandlerV2 handler,
                                MaiMobileHostToolResponseFree responseFree,
                                MaiMobileHostToolContextRelease contextRelease);
// Thread-safe metadata-only check. Unknown/ended/canceled tickets reject.
// Never derives a live ticket from history, model JSON or an Agent session ID.
int maiMobileToolInvocationCurrent(const char* invocationID);
void maiMobileToolHostRevoke(void* host);
void maiMobileToolHostDestroy(void* host);

// 仅在 Agent configure 前绑定，失败不改变原环境。借用的环境在 Agent 销毁前保活；
// 销毁传入的 host 句柄不提前释放正在使用的回调上下文。
// 仅替换共同账号工具的代理服务，保留 Agent 原有模型凭据/平台能力宿主回调及其寿命。
int maiMobileAgentAttachToolHost(void* agent, void* host);

#ifdef __cplusplus
}
#endif
