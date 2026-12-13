// JNI references and handles only. Original Core, tool execution/state and
// cancellation stay in the mobile account host and MaiAgent.
#include <jni.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include "MaiMobileToolHost.h"

namespace {
constexpr std::size_t kResponseLimit = 8 * 1024 * 1024;
struct Attached {
  JavaVM* vm; JNIEnv* env = nullptr; bool detach = false;
  explicit Attached(JavaVM* value) : vm(value) {
    if (vm && vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
      if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK) detach = true;
      else env = nullptr;
    }
  }
  ~Attached() { if (detach) vm->DetachCurrentThread(); }
};
struct Reference {
  JavaVM* vm = nullptr; jobject object = nullptr;
  bool init(JNIEnv* env, jobject value) {
    if (!value || env->GetJavaVM(&vm) != JNI_OK) return false;
    object = env->NewGlobalRef(value); return object != nullptr;
  }
  ~Reference() { Attached thread(vm); if (thread.env && object) thread.env->DeleteGlobalRef(object); }
};
jbyteArray bytes(JNIEnv* env, const char* data, std::size_t size) {
  if (size > kResponseLimit) return nullptr;
  auto value = env->NewByteArray(static_cast<jsize>(size));
  if (value) env->SetByteArrayRegion(value, 0, static_cast<jsize>(size), reinterpret_cast<const jbyte*>(data));
  return value;
}
bool text(JNIEnv* env, jbyteArray value, std::size_t limit, std::string& output) {
  if (!value) return false;
  const auto size = env->GetArrayLength(value);
  if (size < 1 || static_cast<std::size_t>(size) > limit) return false;
  output.resize(static_cast<std::size_t>(size));
  env->GetByteArrayRegion(value, 0, size, reinterpret_cast<jbyte*>(output.data()));
  return !env->ExceptionCheck() && output.find('\0') == std::string::npos;
}
template <typename T, typename F> T guarded(T fallback, F work) noexcept {
  try { return work(); } catch (...) { return fallback; }
}
struct ToolContext : Reference { jmethodID call = nullptr; };
const char* invoke(void* opaque, const char* name, const char* arguments, const char* invocation) {
  return guarded<const char*>(nullptr, [&]() -> const char* {
    auto* context = static_cast<ToolContext*>(opaque); Attached thread(context->vm); auto* env = thread.env;
    if (!env || !name || !arguments) return nullptr;
    auto n = bytes(env, name, std::strlen(name)), a = bytes(env, arguments, std::strlen(arguments));
    const char* metadata = invocation ? invocation : "{}";
    auto i = bytes(env, metadata, std::strlen(metadata));
    jbyteArray result = nullptr;
    if (n && a && i && !env->ExceptionCheck()) result = static_cast<jbyteArray>(env->CallObjectMethod(context->object, context->call, n, a, i));
    if (n) env->DeleteLocalRef(n); if (a) env->DeleteLocalRef(a); if (i) env->DeleteLocalRef(i);
    char* owned = nullptr;
    if (!env->ExceptionCheck() && result) {
      const auto size = env->GetArrayLength(result);
      if (size >= 0 && static_cast<std::size_t>(size) <= kResponseLimit) {
        owned = static_cast<char*>(std::malloc(static_cast<std::size_t>(size) + 1));
        if (owned) { env->GetByteArrayRegion(result, 0, size, reinterpret_cast<jbyte*>(owned)); owned[size] = 0; }
      }
    }
    if (result) env->DeleteLocalRef(result);
    if (env->ExceptionCheck()) { env->ExceptionClear(); std::free(owned); owned = nullptr; }
    return owned;
  });
}
void freeResponse(void*, const char* value) { std::free(const_cast<char*>(value)); }
void releaseTool(void* value) { delete static_cast<ToolContext*>(value); }
struct Host {
  void* value = nullptr; std::atomic<bool> revoked{false};
  ~Host() { if (value) { maiMobileToolHostRevoke(value); maiMobileToolHostDestroy(value); } }
};
std::mutex registry;
std::unordered_map<jlong, std::shared_ptr<Host>> hosts;
std::atomic<jlong> sequence{1};
jlong nextId() {
  auto value = sequence.load();
  while (value < std::numeric_limits<jlong>::max()) if (sequence.compare_exchange_weak(value, value + 1)) return value;
  return 0;
}
template <typename T> std::shared_ptr<T> get(const std::unordered_map<jlong, std::shared_ptr<T>>& map, jlong id) {
  std::lock_guard<std::mutex> lock(registry); auto found = map.find(id); return found == map.end() ? nullptr : found->second;
}
}  // namespace

extern "C" JNIEXPORT jlong JNICALL Java_com_kongshang_maichat_MaiAccountToolBridge_nativeCreateToolHost(JNIEnv* env, jclass, jobject owner) {
  return guarded<jlong>(0, [&]() -> jlong {
    auto context = std::make_unique<ToolContext>(); if (!context->init(env, owner)) return 0;
    auto type = env->GetObjectClass(owner); context->call = env->GetMethodID(type, "call", "([B[B[B)[B"); env->DeleteLocalRef(type);
    if (!context->call || env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    auto host = std::make_shared<Host>(); host->value = maiMobileToolHostCreateV2(context.get(), invoke, freeResponse, releaseTool);
    if (!host->value) return 0; context.release();
    const auto id = nextId(); if (!id) return 0;
    std::lock_guard<std::mutex> lock(registry); hosts.emplace(id, host); return id;
  });
}
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_MaiAccountToolBridge_nativeRevokeToolHost(JNIEnv*, jclass, jlong id) {
  (void)guarded<int>(0, [&] { auto host = get(hosts, id); if (host) { host->revoked.store(true); maiMobileToolHostRevoke(host->value); } return 0; });
}
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_MaiAccountToolBridge_nativeDestroyToolHost(JNIEnv*, jclass, jlong id) {
  (void)guarded<int>(0, [&] {
    auto host = get(hosts, id); if (!host) return 0;
    host->revoked.store(true); maiMobileToolHostRevoke(host->value);
    std::lock_guard<std::mutex> lock(registry); hosts.erase(id); return 0;
  });
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_MaiAccountToolBridge_nativeAttachMaiAgent(JNIEnv*, jclass, jlong agent, jlong id) {
  return guarded<jboolean>(JNI_FALSE, [&]() -> jboolean { auto host = get(hosts, id); return agent && host && !host->revoked.load() && maiMobileAgentAttachToolHost(reinterpret_cast<void*>(agent), host->value) ? JNI_TRUE : JNI_FALSE; });
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_MaiAccountToolBridge_nativeInvocationCurrent(JNIEnv* env, jclass, jbyteArray value) {
  return guarded<jboolean>(JNI_FALSE, [&]() -> jboolean { std::string id; return text(env, value, 256, id) && maiMobileToolInvocationCurrent(id.c_str()) ? JNI_TRUE : JNI_FALSE; });
}
