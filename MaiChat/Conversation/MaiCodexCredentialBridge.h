#pragma once
#include <CodexAgent/Credentials.h>

// 宿主普通模型凭据接口到 Codex 原生 ABI 的适配，不保存另一份长期密钥缓存。
// read/acquire 复用 MaiChat 当前账号的同一服务，acquire 每次均核账号代际；
// refresh=true 走该服务的强制刷新，false 保留正常缓存快路。
// 每次调用在读取前、后都核对登录寿命，防止换号期间把新账号 Key 交给旧引擎。
// 名称只作宿主源码适配；实现及生命周期契约由独立 CodexAgent 模块提供。
using MaiCodexCredentialBridge = codex_agent::Credentials;
