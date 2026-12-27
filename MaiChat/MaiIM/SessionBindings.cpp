#include "SessionClient.h"
#include "../SessionIM/MaiSessionEvents.h"

#include "MaiSessionTimeline.h"

#include <new>
#include <string>

struct MaiIMSessionHandle {
    MaiIMSessionEventCallback callback = nullptr;
    void* context = nullptr;
    std::unique_ptr<MaiIM::SessionTransport> socket;
    std::string cachePath;

    MaiIMSessionHandle(MaiIMSessionEventCallback value, void* user)
        : callback(value), context(user), socket(std::make_unique<MaiIM::SessionClient>([this](MaiIM::SessionTransport::Event event, const std::string& detail) {
              if (callback) callback(context, static_cast<int>(event) + 1, detail.data(), detail.size());
          })) {}
};

MaiIMSessionHandle* maiimSessionCreate(MaiIMSessionEventCallback callback, void* context) {
    if (callback == nullptr) return nullptr;
    try { return new MaiIMSessionHandle(callback, context); } catch (...) { return nullptr; }
}

void maiimSessionSetNodes(MaiIMSessionHandle* handle, const char* json) {
    if (!handle || !json) return;
    try { handle->socket->setNodes(json); } catch (...) { /* Keep the previous list. */ }
}

int maiimSessionImportViewerHistory(const char* path, const unsigned char* history,
                                      const unsigned char* source, size_t length) {
    if (!path || !*path || !history || !source || length != SHA256_DIGEST_LENGTH) return 0;
    try {
        MaiSessionTimeline database(path);
        return database.importHistory(std::string(reinterpret_cast<const char*>(history), length),
                                      std::string(reinterpret_cast<const char*>(source), length)) ? 1 : 0;
    } catch (...) { return 0; }
}

void maiimSessionSetCache(MaiIMSessionHandle* handle, const char* path) {
    if (!handle || !path) return;
    try { handle->cachePath = path; } catch (...) { handle->cachePath.clear(); }
}

int maiimSessionStart(MaiIMSessionHandle* handle, const char* url, const char* bearer, const char* caPem,
                        const char* proxyUrl) {
    if (!handle || !url || !bearer || !caPem) return 0;
    try {
        return handle->socket->start({url, bearer, caPem, proxyUrl ? proxyUrl : "", handle->cachePath}) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

int maiimSessionRequest(MaiIMSessionHandle* handle, const char* id, const char* operation,
                        const char* body, size_t length) {
    if (!handle || !id || !operation || !body || !length || length > 8 * 1024 * 1024) return 0;
    try {
        return handle->socket->request(id, operation, MaiConversation::sessionEvents(operation, std::string(body, length))) ==
            MaiIM::SessionTransport::Status::Queued;
    } catch (...) { return 0; }
}

int maiimSessionSend(MaiIMSessionHandle* handle, const char* bytes, size_t length) {
    if (!handle || !bytes || length == 0 || length > 800 * 1024) return 0;
    try {
        return handle->socket->send(std::string(bytes, length)) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

int maiimSessionUpdateBearer(MaiIMSessionHandle* handle, const char* bearer) {
    if (!handle || !bearer) return 0;
    return handle->socket->updateBearer(bearer) ? 1 : 0;
}

void maiimSessionStop(MaiIMSessionHandle* handle) {
    if (handle) handle->socket->stop();
}

void maiimSessionDestroy(MaiIMSessionHandle* handle) {
    delete handle;
}
