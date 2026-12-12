#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 普通IM只读工具显示的进程内C ABI；不依赖Agent实例、SDK、数据库或宿主回调。
// 同一句柄的request/destroy由宿主串行调用，销毁后不得继续使用；创建失败返回NULL。
// 无状态预检，借用原始 UTF-8。仅在确定为非工具对象时返回 1，不产生持久化义务。
int maiRemoteToolEventsIsNonToolFrame(const char* bytes, size_t length);

void* maiRemoteToolEventsCreate(void);
void maiRemoteToolEventsDestroy(void* handle);

// UTF-8 JSON请求：process带scopeKey/peerId/frameJson/nowMs；restore带scopeKey/peerId/cardJson。
// frameJson是SDK custom data原文，cardJson只能是同一Core产生的规范卡片，均为JSON字符串。
// clear清空全部状态，或带scopeKey仅清该账号；clear_peer带scopeKey/peerId。
// export_pending带scopeKey/nowMs，成功另返snapshotJson字符串；restore_pending带
// scopeKey/snapshotJson/nowMs，另返restored布尔。快照只供本机持久化，不是网络输入。
// 响应始终含status/cardKey/isNewCard；status为not_tool/invalid/partial/duplicate/
// updated/ignored/limit_exceeded。只有updated的process/restore含cardJson字符串。
// nowMs为宿主可信的非负安全整数时钟。异常均转invalid，内存分配失败返回NULL。
// 返回值由malloc分配，调用方必须用maiRemoteToolEventsFree释放；请求内容只在调用期借用。
char* maiRemoteToolEventsRequest(void* handle, const char* requestJson);
void maiRemoteToolEventsFree(char* response);

#ifdef __cplusplus
}
#endif
