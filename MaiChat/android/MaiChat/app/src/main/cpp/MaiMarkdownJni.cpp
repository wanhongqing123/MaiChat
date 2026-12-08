// Copy shared Markdown events before returning to Java; no UI, file or account access.
#include "MaiMarkdown.h"

#include <jni.h>
#include <cstdint>
#include <new>
#include <string>
#include <vector>

namespace {
constexpr size_t maximumInput = 4 * 1024 * 1024;
constexpr size_t maximumEvents = 262144;
constexpr size_t maximumCopiedBytes = 32 * 1024 * 1024;

struct Event {
    int kind, block, task, heading, start, tight, alignment;
    uint32_t styles;
    bool link;
    std::string text, href, language;
};
struct Capture {
    std::vector<Event> events;
    size_t copiedBytes = 0;
    bool failed = false;
};

int captureEvent(const MaiMarkdownEvent* event, void* opaque) {
    auto& capture = *static_cast<Capture*>(opaque);
    const size_t lengths[] = {event->textLength, event->hrefLength, event->languageLength};
    size_t required = 0;
    for (size_t length : lengths) {
        if (length > maximumCopiedBytes - required) { capture.failed = true; return 1; }
        required += length;
    }
    if (capture.events.size() >= maximumEvents || required > maximumCopiedBytes - capture.copiedBytes) {
        capture.failed = true;
        return 1;
    }
    try {
        // The shared API borrows all strings only for this callback. Copy exact
        // lengths now; no event pointer or borrowed UTF-8 survives this call.
        capture.events.push_back(Event{event->kind, event->block, event->task, event->headingLevel,
            event->listStart, event->listTight, event->alignment, event->styles, event->href != nullptr,
            std::string(event->text ? event->text : "", event->textLength),
            std::string(event->href ? event->href : "", event->hrefLength),
            std::string(event->language ? event->language : "", event->languageLength)});
        capture.copiedBytes += required;
        return 0;
    } catch (...) {
        capture.failed = true;
        return 1; // C callbacks must never unwind a C++ exception through md4c.
    }
}

void fail(JNIEnv* env, const char* message) {
    if (env->ExceptionCheck()) return;
    jclass type = env->FindClass("java/lang/IllegalArgumentException");
    if (type) { env->ThrowNew(type, message); env->DeleteLocalRef(type); }
}

jbyteArray bytes(JNIEnv* env, const std::string& value) {
    jbyteArray result = env->NewByteArray(static_cast<jsize>(value.size()));
    if (result && !value.empty())
        env->SetByteArrayRegion(result, 0, static_cast<jsize>(value.size()),
            reinterpret_cast<const jbyte*>(value.data()));
    return result;
}
} // namespace

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_kongshang_maichat_MaiNativeMarkdown_parseUtf8(JNIEnv* env, jclass, jbyteArray input,
                                                    jboolean inlineOnly) {
    if (!input) { fail(env, "Markdown UTF-8 input is required"); return nullptr; }
    const jsize length = env->GetArrayLength(input);
    if (length < 0 || static_cast<size_t>(length) > maximumInput) {
        fail(env, "Markdown input exceeds budget"); return nullptr;
    }
    try {
        std::string source(static_cast<size_t>(length), '\0');
        if (length) env->GetByteArrayRegion(input, 0, length, reinterpret_cast<jbyte*>(source.data()));
        if (env->ExceptionCheck()) return nullptr;
        Capture capture;
        const int status = maiMarkdownParse(source.data(), source.size(), inlineOnly == JNI_TRUE,
            captureEvent, &capture);
        if (status || capture.failed) { fail(env, "Shared Markdown parse failed or exceeded budget"); return nullptr; }
        jclass type = env->FindClass("com/kongshang/maichat/MaiNativeMarkdown$Event");
        if (!type) return nullptr;
        jmethodID constructor = env->GetMethodID(type, "<init>", "(IIIIIIIIZ[B[B[B)V");
        if (!constructor) { env->DeleteLocalRef(type); return nullptr; }
        jobjectArray result = env->NewObjectArray(static_cast<jsize>(capture.events.size()), type, nullptr);
        if (!result) { env->DeleteLocalRef(type); return nullptr; }
        for (size_t index = 0; index < capture.events.size(); ++index) {
            // Bound JNI local references independently of document/event count.
            if (env->PushLocalFrame(8) < 0) { env->DeleteLocalRef(type); return nullptr; }
            const Event& event = capture.events[index];
            jbyteArray text = bytes(env, event.text);
            if (!text || env->ExceptionCheck()) { env->PopLocalFrame(nullptr); env->DeleteLocalRef(type); return nullptr; }
            jbyteArray href = bytes(env, event.href);
            if (!href || env->ExceptionCheck()) { env->PopLocalFrame(nullptr); env->DeleteLocalRef(type); return nullptr; }
            jbyteArray language = bytes(env, event.language);
            if (!language || env->ExceptionCheck()) { env->PopLocalFrame(nullptr); env->DeleteLocalRef(type); return nullptr; }
            jobject item = env->NewObject(type, constructor,
                event.kind, event.block, event.task, event.heading, event.start, event.tight,
                event.alignment, static_cast<jint>(event.styles), static_cast<jboolean>(event.link), text, href, language);
            if (item) env->SetObjectArrayElement(result, static_cast<jsize>(index), item);
            const bool failed = !item || env->ExceptionCheck();
            env->PopLocalFrame(nullptr);
            if (failed) { env->DeleteLocalRef(type); return nullptr; }
        }
        env->DeleteLocalRef(type);
        return result;
    } catch (...) {
        fail(env, "Shared Markdown allocation failed");
        return nullptr;
    }
}
