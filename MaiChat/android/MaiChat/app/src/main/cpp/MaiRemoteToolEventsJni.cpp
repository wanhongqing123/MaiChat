#include "MaiRemoteToolEventsJni.h"

#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "json.hpp"

#include "MaiRemoteToolEvents.h"

// 不把对象地址交给 Java；持锁查表和执行可让重复关闭、伪造及陈旧编号均安全失败。
// 编号不复用，因此旧回调也不能在下一次登录时误操作新实例的归并窗口。
static std::mutex gRemoteToolEventsMutex;
static std::map<jlong, std::unique_ptr<MaiRemoteToolEvents>> gRemoteToolEvents;
static jlong gNextRemoteToolEventsHandle = 1;

static bool maiRemoteToolReadBytes(JNIEnv* env, jbyteArray input, std::string* output) {
    if (!input) return false;
    const jsize size = env->GetArrayLength(input);
    if (env->ExceptionCheck()) return false;
    output->resize(static_cast<std::size_t>(size));
    if (size) env->GetByteArrayRegion(input, 0, size, reinterpret_cast<jbyte*>(output->data()));
    return !env->ExceptionCheck();
}

static const char* maiRemoteToolStatusName(MaiRemoteToolEvents::Status status) {
    switch (status) {
        case MaiRemoteToolEvents::Status::NotTool: return "NotTool";
        case MaiRemoteToolEvents::Status::Invalid: return "Invalid";
        case MaiRemoteToolEvents::Status::Partial: return "Partial";
        case MaiRemoteToolEvents::Status::Duplicate: return "Duplicate";
        case MaiRemoteToolEvents::Status::Updated: return "Updated";
        case MaiRemoteToolEvents::Status::Ignored: return "Ignored";
        case MaiRemoteToolEvents::Status::LimitExceeded: return "LimitExceeded";
    }
    return "Invalid";
}

static jbyteArray maiRemoteToolResultBytes(JNIEnv* env, const MaiRemoteToolEvents::Result& result) {
    try {
        const bool updated =
            result.status == MaiRemoteToolEvents::Status::Updated && result.cardJson;
        const nlohmann::json value{
            {"status", maiRemoteToolStatusName(result.status)},
            {"cardKey", result.cardKey},
            {"cardJson", updated ? nlohmann::json(*result.cardJson) : nlohmann::json(nullptr)},
            {"isNewCard", updated && result.isNewCard}};
        const std::string serialized = value.dump();
        if (serialized.size() > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
            return nullptr;
        }
        const auto size = static_cast<jsize>(serialized.size());
        jbyteArray bytes = env->NewByteArray(size);
        if (bytes && size) {
            env->SetByteArrayRegion(bytes, 0, size,
                                    reinterpret_cast<const jbyte*>(serialized.data()));
        }
        return bytes;
    } catch (...) {
        // 资源异常不能越过 JNI 的 C 边界；Java 将缺失结果视为 Invalid。
        return nullptr;
    }
}

JNIEXPORT jlong JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeCreate(JNIEnv*,
                                                                                       jclass) {
    try {
        std::lock_guard<std::mutex> lock(gRemoteToolEventsMutex);
        if (gNextRemoteToolEventsHandle == std::numeric_limits<jlong>::max()) return 0;
        const jlong handle = gNextRemoteToolEventsHandle++;
        gRemoteToolEvents.emplace(handle, std::make_unique<MaiRemoteToolEvents>());
        return handle;
    } catch (...) {
        return 0;
    }
}

JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeProcessFrame(
    JNIEnv* env, jclass, jlong handle, jbyteArray scope, jbyteArray peer, jbyteArray raw,
    jlong nowMs) {
    MaiRemoteToolEvents::Result result;
    try {
        std::string scopeBytes;
        std::string peerBytes;
        std::string frameBytes;
        if (maiRemoteToolReadBytes(env, scope, &scopeBytes) &&
            maiRemoteToolReadBytes(env, peer, &peerBytes) &&
            maiRemoteToolReadBytes(env, raw, &frameBytes)) {
            std::lock_guard<std::mutex> lock(gRemoteToolEventsMutex);
            const auto found = gRemoteToolEvents.find(handle);
            if (found != gRemoteToolEvents.end()) {
                result = found->second->processFrame(scopeBytes, peerBytes, frameBytes,
                                                     static_cast<std::int64_t>(nowMs));
            }
        }
    } catch (...) {
        result = {};
    }
    if (env->ExceptionCheck()) return nullptr;
    return maiRemoteToolResultBytes(env, result);
}

JNIEXPORT jbyteArray JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeRestoreCard(
    JNIEnv* env, jclass, jlong handle, jbyteArray scope, jbyteArray peer, jbyteArray json) {
    MaiRemoteToolEvents::Result result;
    try {
        std::string scopeBytes;
        std::string peerBytes;
        std::string cardBytes;
        if (maiRemoteToolReadBytes(env, scope, &scopeBytes) &&
            maiRemoteToolReadBytes(env, peer, &peerBytes) &&
            maiRemoteToolReadBytes(env, json, &cardBytes)) {
            std::lock_guard<std::mutex> lock(gRemoteToolEventsMutex);
            const auto found = gRemoteToolEvents.find(handle);
            if (found != gRemoteToolEvents.end()) {
                result = found->second->restoreCard(scopeBytes, peerBytes, cardBytes);
            }
        }
    } catch (...) {
        result = {};
    }
    if (env->ExceptionCheck()) return nullptr;
    return maiRemoteToolResultBytes(env, result);
}

JNIEXPORT void JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeClear(JNIEnv*,
                                                                                     jclass,
                                                                                     jlong handle) {
    try {
        std::lock_guard<std::mutex> lock(gRemoteToolEventsMutex);
        const auto found = gRemoteToolEvents.find(handle);
        if (found != gRemoteToolEvents.end()) found->second->clear();
    } catch (...) {
    }
}

JNIEXPORT void JNICALL Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeDestroy(
    JNIEnv*, jclass, jlong handle) {
    try {
        std::lock_guard<std::mutex> lock(gRemoteToolEventsMutex);
        gRemoteToolEvents.erase(handle);
    } catch (...) {
    }
}

// Use the same owner/revision-scoped SQLite adapter as iOS and Qt.
// Do not use modified UTF-8 for arbitrary command output.
#include "../../../../../../History/MaiReceivedCommand.h"
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_kongshang_maichat_NativeRemoteToolEvents_nativeCommandPage(
        JNIEnv* env, jclass, jbyteArray database, jbyteArray identity, jbyteArray field, jbyteArray page) {
    try {
        std::string path, key, name, bytes;
        if (!maiRemoteToolReadBytes(env,database,&path) || !maiRemoteToolReadBytes(env,identity,&key) ||
            !maiRemoteToolReadBytes(env,field,&name)) return nullptr;
        if (page) {
            if (maiRemoteToolReadBytes(env,page,&bytes))
                mai_received_command_save(path.c_str(),key.c_str(),name.c_str(),bytes.c_str());
            return nullptr;
        }
        auto* raw = mai_received_command_read(path.c_str(),key.c_str(),name.c_str());
        if (!raw) return nullptr;
        std::unique_ptr<char,decltype(&mai_received_command_free)> owned(raw,mai_received_command_free);
        const auto count=static_cast<jsize>(std::char_traits<char>::length(raw));
        auto result=env->NewByteArray(count);
        if (result) env->SetByteArrayRegion(result,0,count,reinterpret_cast<const jbyte*>(raw));
        return result;
    } catch (...) { return nullptr; }
}
