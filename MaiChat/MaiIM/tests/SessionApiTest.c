// This translation unit sees the installed umbrella as a C client, not C++.
#include <MaiIM.h>

static void event(void* context, int kind, const char* bytes, size_t length) {
    (void)context;
    (void)kind;
    (void)bytes;
    (void)length;
}

int main(void) {
    MaiIMSessionHandle* handle = maiimSessionCreate(event, NULL);
    if (!handle) return 1;
    maiimSessionSetCache(handle, "");
    maiimSessionSetNodes(handle, "[]");
    // A disconnected transport must never accept an operation as delivered.
    int unexpected = maiimSessionRequest(handle, "check", "heartbeat", "{}", 2)
                  || maiimSessionSend(handle, "{}", 2);
    maiimSessionStop(handle);
    maiimSessionDestroy(handle);
    return unexpected ? 2 : 0;
}
