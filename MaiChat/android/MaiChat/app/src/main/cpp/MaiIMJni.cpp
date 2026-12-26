// The Java owner serializes calls with close(). Use byte arrays for standard
// UTF-8 (including supplementary characters), never JNI modified UTF-8.
#include <jni.h>
#include <cstring>
#include <limits>
#include <memory>
#include <string>

#include "MaiIM.h"

namespace {
std::string utf8(JNIEnv* env, jbyteArray data) {
    if (!data) return {};
    const auto size = env->GetArrayLength(data);
    std::string text(static_cast<size_t>(size), '\0');
    if (size) env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(text.data()));
    if (env->ExceptionCheck() || text.find('\0') != std::string::npos) return {};
    return text;
}
} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_kongshang_maichat_StudioNative_nativeCreate(JNIEnv* env, jclass, jbyteArray config) {
    try {
        auto json = utf8(env, config);
        return json.empty() ? 0 : reinterpret_cast<jlong>(maiim_create(json.c_str()));
    } catch (...) {
        return 0;
    }
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_kongshang_maichat_StudioNative_nativeCall(JNIEnv* env, jclass, jlong handle, jbyteArray request) {
    try {
        const auto json = utf8(env, request);
        if (!handle || json.empty()) return nullptr;
        std::unique_ptr<char, decltype(&maiim_free)> result(
            maiim_call(reinterpret_cast<MaiIMClient*>(handle), json.c_str()), maiim_free);
        if (!result) return nullptr;
        const auto size = std::strlen(result.get());
        if (size > static_cast<size_t>(std::numeric_limits<jsize>::max())) return nullptr;
        const auto count = static_cast<jsize>(size);
        auto out = env->NewByteArray(count);
        if (out) env->SetByteArrayRegion(out, 0, count, reinterpret_cast<const jbyte*>(result.get()));
        return out;
    } catch (...) {
        return nullptr;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_kongshang_maichat_StudioNative_nativeDestroy(JNIEnv*, jclass, jlong handle) {
    maiim_destroy(reinterpret_cast<MaiIMClient*>(handle));
}

// Bind once from Application.onCreate. Later preference edits never select
// a different transport for retries or for another controller in this process.
extern "C" JNIEXPORT jint JNICALL
Java_com_kongshang_maichat_StudioNative_nativeStartupRoute(JNIEnv* env, jclass, jbyteArray preference) {
    try {
        const auto selected = utf8(env, preference);
        if (env->ExceptionCheck()) return MaiIMUnsupported;
        return maiim_chat_startup_route(selected.c_str());
    } catch (...) {
        return MaiIMUnsupported;
    }
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_kongshang_maichat_StudioNative_nativeChatStep(JNIEnv* env, jclass, jbyteArray request) {
    try {
        const auto json = utf8(env, request);
        if (json.empty() || env->ExceptionCheck()) return nullptr;
        std::unique_ptr<char, decltype(&maiim_free)> result(maiim_chat_step(json.c_str()), maiim_free);
        if (!result) return nullptr;
        const auto size = std::strlen(result.get());
        if (size > static_cast<size_t>(std::numeric_limits<jsize>::max())) return nullptr;
        auto out = env->NewByteArray(static_cast<jsize>(size));
        if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(size),
                                         reinterpret_cast<const jbyte*>(result.get()));
        return out;
    } catch (...) {
        return nullptr;
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_kongshang_maichat_StudioNative_nativeRoute(JNIEnv* env, jclass, jbyteArray scope,
                                                    jbyteArray transport, jbyteArray kind, jboolean legacy) {
    try {
        const auto domain = utf8(env, scope);
        const auto channel = utf8(env, transport);
        const auto type = utf8(env, kind);
        if (env->ExceptionCheck() || (channel.empty() && (!transport || env->GetArrayLength(transport))))
            return MaiIMUnsupported;
        return maiim_resolve_route(domain.c_str(), channel.c_str(), type.c_str(), legacy);
    } catch (...) {
        return MaiIMUnsupported;
    }
}
