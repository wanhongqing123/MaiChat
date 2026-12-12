// JNI references and handles only. Original Core, tool execution/state and
// cancellation stay in the shared mobile adapters and portable Codex runtime.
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
#include "MaiMobileCodex.h"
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
jbyteArray response(JNIEnv* env, char* value) {
  if (!value) return nullptr;
  auto result = bytes(env, value, std::strlen(value)); maiMobileCodexFree(value); return result;
}
jbyteArray closed(JNIEnv* env) {
  constexpr char value[] = "{\"ok\":false,\"errorCode\":\"closed\"}";
  return bytes(env, value, sizeof(value) - 1);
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
struct KeyContext : Reference {
  jmethodID current = nullptr, resolve = nullptr; std::atomic<bool> revoked{false};
};
std::int32_t resolve(std::uint64_t generation, const std::uint8_t* binding, std::size_t length,
                     std::uint32_t refresh, std::uint8_t* output, std::size_t capacity,
                     std::size_t* written, void* opaque) {
  if (written) *written = 0;
  return guarded<std::int32_t>(1, [&]() -> std::int32_t {
    auto* context = static_cast<KeyContext*>(opaque);
    if (!output || !written || !binding || length == 0 || length > 256 || generation > static_cast<std::uint64_t>(std::numeric_limits<jlong>::max())) return 1;
    if (context->revoked.load()) return 2;
    Attached thread(context->vm); auto* env = thread.env; if (!env) return 1;
    auto route = bytes(env, reinterpret_cast<const char*>(binding), length);
    if (!route || env->ExceptionCheck()) { env->ExceptionClear(); return 1; }
    const auto current = [&] { return !context->revoked.load() && env->CallBooleanMethod(context->object, context->current, static_cast<jlong>(generation), route) == JNI_TRUE && !env->ExceptionCheck(); };
    std::int32_t status = 2;
    if (current()) {
      auto key = static_cast<jbyteArray>(env->CallObjectMethod(context->object, context->resolve, static_cast<jlong>(generation), route, refresh != 0 ? JNI_TRUE : JNI_FALSE));
      status = 1;
      if (!env->ExceptionCheck() && key) {
        const auto size = env->GetArrayLength(key);
        if (size > 0 && static_cast<std::size_t>(size) <= capacity && current()) {
          env->GetByteArrayRegion(key, 0, size, reinterpret_cast<jbyte*>(output));
          if (!env->ExceptionCheck() && current()) { *written = static_cast<std::size_t>(size); status = 0; }
          else { std::memset(output, 0, static_cast<std::size_t>(size)); status = 2; }
        }
      }
      if (key) env->DeleteLocalRef(key);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); status = 1; }
    env->DeleteLocalRef(route); return status;
  });
}
struct Host {
  void* value = nullptr; std::atomic<bool> revoked{false};
  ~Host() { if (value) { maiMobileToolHostRevoke(value); maiMobileToolHostDestroy(value); } }
};
struct Engine {
  void* value = nullptr; std::mutex mutex;
  std::shared_ptr<Host> host; std::unique_ptr<KeyContext> keys;
  ~Engine() {
    if (value) { maiMobileCodexRevoke(value); (void)keys.release(); }
  }
};
std::mutex registry;
std::unordered_map<jlong, std::shared_ptr<Host>> hosts;
std::unordered_map<jlong, std::shared_ptr<Engine>> engines;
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

extern "C" JNIEXPORT jlong JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeCreateToolHost(JNIEnv* env, jclass, jobject owner) {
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
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeRevokeToolHost(JNIEnv*, jclass, jlong id) {
  (void)guarded<int>(0, [&] { auto host = get(hosts, id); if (host) { host->revoked.store(true); maiMobileToolHostRevoke(host->value); } return 0; });
}
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeDestroyToolHost(JNIEnv*, jclass, jlong id) {
  (void)guarded<int>(0, [&] {
    auto host = get(hosts, id); if (!host) return 0;
    host->revoked.store(true); maiMobileToolHostRevoke(host->value);
    std::lock_guard<std::mutex> lock(registry); hosts.erase(id); return 0;
  });
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeAttachMaiAgent(JNIEnv*, jclass, jlong agent, jlong id) {
  return guarded<jboolean>(JNI_FALSE, [&]() -> jboolean { auto host = get(hosts, id); return agent && host && !host->revoked.load() && maiMobileAgentAttachToolHost(reinterpret_cast<void*>(agent), host->value) ? JNI_TRUE : JNI_FALSE; });
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeInvocationCurrent(JNIEnv* env, jclass, jbyteArray value) {
  return guarded<jboolean>(JNI_FALSE, [&]() -> jboolean { std::string id; return text(env, value, 256, id) && maiMobileToolInvocationCurrent(id.c_str()) ? JNI_TRUE : JNI_FALSE; });
}
extern "C" JNIEXPORT jlong JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeCreate(JNIEnv* env, jclass, jlong hostId, jbyteArray path, jobject owner) {
  return guarded<jlong>(0, [&]() -> jlong {
    auto host = get(hosts, hostId); std::string library; if (!host || host->revoked.load() || !text(env, path, 4096, library)) return 0;
    auto engine = std::make_shared<Engine>(); engine->host = host; engine->keys = std::make_unique<KeyContext>();
    if (!engine->keys->init(env, owner)) return 0;
    auto type = env->GetObjectClass(owner); engine->keys->current = env->GetMethodID(type, "isCurrent", "(J[B)Z"); engine->keys->resolve = env->GetMethodID(type, "resolve", "(J[BZ)[B"); env->DeleteLocalRef(type);
    if (!engine->keys->current || !engine->keys->resolve || env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    engine->value = maiMobileCodexCreate(host->value, library.c_str(), engine->keys.get(), resolve); if (!engine->value) return 0;
    const auto id = nextId(); if (!id) return 0;
    std::lock_guard<std::mutex> lock(registry); engines.emplace(id, engine); return id;
  });
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeRequest(JNIEnv* env, jclass, jlong id, jbyteArray command) {
  return guarded<jbyteArray>(nullptr, [&] { auto engine = get(engines, id); std::string json; if (!engine || !text(env, command, 65536, json)) return closed(env); std::lock_guard<std::mutex> lock(engine->mutex); return engine->value ? response(env, maiMobileCodexRequest(engine->value, json.c_str())) : closed(env); });
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativePoll(JNIEnv* env, jclass, jlong id) {
  return guarded<jbyteArray>(nullptr, [&] { auto engine = get(engines, id); if (!engine) return closed(env); std::lock_guard<std::mutex> lock(engine->mutex); return engine->value ? response(env, maiMobileCodexPoll(engine->value)) : closed(env); });
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeModelCatalog(JNIEnv* env, jclass) { return guarded<jbyteArray>(nullptr, [&] { return response(env, maiMobileCodexModelCatalog()); }); }
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeRevoke(JNIEnv*, jclass, jlong id) {
  (void)guarded<int>(0, [&] { auto engine = get(engines, id); if (!engine) return 0; engine->keys->revoked.store(true); std::lock_guard<std::mutex> lock(engine->mutex); if (engine->value) maiMobileCodexRevoke(engine->value); return 0; });
}
extern "C" JNIEXPORT jint JNICALL Java_com_kongshang_maichat_MaiMobileCodexBridge_nativeDestroy(JNIEnv*, jclass, jlong id, jint wait) {
  return guarded<jint>(1, [&]() -> jint {
    if (wait < 0 || wait > 30000) return 1;
    auto engine = get(engines, id); if (!engine) return 0; engine->keys->revoked.store(true);
    int status;
    { std::lock_guard<std::mutex> lock(engine->mutex); status = engine->value ? maiMobileCodexDestroy(engine->value, static_cast<std::uint32_t>(wait)) : 0; if (!status) engine->value = nullptr; }
    if (!status) { std::lock_guard<std::mutex> lock(registry); engines.erase(id); }
    return status;
  });
}
