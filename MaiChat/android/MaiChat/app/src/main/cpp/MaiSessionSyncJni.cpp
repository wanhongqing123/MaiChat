// Bridge Android lifecycle and typed JSON requests to the shared MaiIM Session client.
#include "SessionClient.h"

#include <atomic>
#include <jni.h>
#include <new>
#include <string>

namespace {

struct AndroidSocket {
    JavaVM* vm = nullptr;
    jobject target = nullptr;
    jmethodID callback = nullptr;
    MaiIMSessionHandle* transport = nullptr;
    std::atomic<bool> closing{false};
};

void receiveFrame(void* context, int event, const char* bytes, size_t length) {
    auto* socket = static_cast<AndroidSocket*>(context);
    if (socket->closing.load(std::memory_order_acquire)) return;
    JNIEnv* environment = nullptr;
    bool detach = false;
    if (socket->vm->GetEnv(reinterpret_cast<void**>(&environment), JNI_VERSION_1_6) == JNI_EDETACHED) {
        if (socket->vm->AttachCurrentThread(&environment, nullptr) != JNI_OK) return;
        detach = true;
    }
    if (environment != nullptr && length <= 1024 * 1024) {
        auto* data = environment->NewByteArray(static_cast<jsize>(length));
        if (data != nullptr) {
            if (length)
                environment->SetByteArrayRegion(data, 0, static_cast<jsize>(length),
                                                reinterpret_cast<const jbyte*>(bytes));
            if (!environment->ExceptionCheck())
                environment->CallVoidMethod(socket->target, socket->callback, static_cast<jint>(event), data);
            environment->DeleteLocalRef(data);
        }
        if (environment->ExceptionCheck()) environment->ExceptionClear();
    }
    if (detach) socket->vm->DetachCurrentThread();
}

std::string copyString(JNIEnv* environment, jstring value) {
    if (value == nullptr) return {};
    const char* source = environment->GetStringUTFChars(value, nullptr);
    if (source == nullptr) return {};
    std::string result(source);
    environment->ReleaseStringUTFChars(value, source);
    return result;
}

AndroidSocket* socketFrom(jlong handle) {
    return reinterpret_cast<AndroidSocket*>(handle);
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeCreate(JNIEnv* environment, jobject owner) {
    auto* socket = new (std::nothrow) AndroidSocket();
    if (socket == nullptr) return 0;
    if (environment->GetJavaVM(&socket->vm) != JNI_OK) {
        delete socket;
        return 0;
    }
    socket->target = environment->NewGlobalRef(owner);
    jclass ownerClass = environment->GetObjectClass(owner);
    socket->callback =
        ownerClass == nullptr ? nullptr : environment->GetMethodID(ownerClass, "onNativeSocketEvent", "(I[B)V");
    if (ownerClass != nullptr) environment->DeleteLocalRef(ownerClass);
    if (socket->target == nullptr || socket->callback == nullptr || environment->ExceptionCheck()) {
        if (environment->ExceptionCheck()) environment->ExceptionClear();
        if (socket->target != nullptr) environment->DeleteGlobalRef(socket->target);
        delete socket;
        return 0;
    }
    socket->transport = maiimSessionCreate(receiveFrame, socket);
    if (socket->transport == nullptr) {
        environment->DeleteGlobalRef(socket->target);
        delete socket;
        return 0;
    }
    return reinterpret_cast<jlong>(socket);
}

// The common transport validates all numeric endpoints before dialing.
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeSetNodes(
    JNIEnv* environment, jobject, jlong handle, jstring nodes) {
    auto* socket = socketFrom(handle);
    if (socket && !socket->closing.load(std::memory_order_acquire))
        maiimSessionSetNodes(socket->transport, copyString(environment,nodes).c_str());
}

// Keep the shared replica in Android's private cache directory.
extern "C" JNIEXPORT void JNICALL Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeSetCache(
    JNIEnv* environment, jobject, jlong handle, jstring path) {
    auto* socket = socketFrom(handle);
    if (socket && !socket->closing.load(std::memory_order_acquire))
        maiimSessionSetCache(socket->transport, copyString(environment,path).c_str());
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeStart(
    JNIEnv* environment, jobject, jlong handle, jstring url, jstring bearer, jstring caPem, jstring proxy) {
    auto* socket = socketFrom(handle);
    if (socket == nullptr || socket->closing.load(std::memory_order_acquire)) return JNI_FALSE;
    const std::string endpoint = copyString(environment, url);
    const std::string token = copyString(environment, bearer);
    const std::string certificate = copyString(environment, caPem);
    const std::string proxyUrl = copyString(environment, proxy);
    return maiimSessionStart(socket->transport, endpoint.c_str(), token.c_str(), certificate.c_str(),
                               proxyUrl.c_str())
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeRequest(
    JNIEnv* environment, jobject, jlong handle, jstring id, jstring operation, jbyteArray body) {
    auto* socket = socketFrom(handle);
    if (!socket || !id || !operation || !body || socket->closing.load(std::memory_order_acquire))
        return JNI_FALSE;
    // IDs and operation names are ASCII. Keep the body as standard UTF-8,
    // including supplementary characters. MaiIM owns framing and page limits.
    try {
        const auto requestId = copyString(environment, id);
        if (environment->ExceptionCheck() || requestId.empty()) return JNI_FALSE;
        const auto op = copyString(environment, operation);
        if (environment->ExceptionCheck() || op.empty()) return JNI_FALSE;
        const jsize length = environment->GetArrayLength(body);
        if (length <= 0) return JNI_FALSE;
        std::string bytes(static_cast<size_t>(length), '\0');
        environment->GetByteArrayRegion(body, 0, length, reinterpret_cast<jbyte*>(bytes.data()));
        if (environment->ExceptionCheck()) return JNI_FALSE;
        return maiimSessionRequest(socket->transport, requestId.c_str(), op.c_str(), bytes.data(), bytes.size())
                   ? JNI_TRUE : JNI_FALSE;
    } catch (const std::bad_alloc&) {
        return JNI_FALSE;
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeUpdateBearer(
    JNIEnv* environment, jobject, jlong handle, jstring bearer) {
    auto* socket = socketFrom(handle);
    if (socket == nullptr || socket->closing.load(std::memory_order_acquire)) return JNI_FALSE;
    const std::string token = copyString(environment, bearer);
    return maiimSessionUpdateBearer(socket->transport, token.c_str()) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_kongshang_maichat_AndroidSessionSyncCoordinator_nativeDestroy(JNIEnv* environment, jobject, jlong handle) {
    auto* socket = socketFrom(handle);
    if (socket == nullptr) return;
    socket->closing.store(true, std::memory_order_release);
    maiimSessionDestroy(socket->transport);
    environment->DeleteGlobalRef(socket->target);
    delete socket;
}
