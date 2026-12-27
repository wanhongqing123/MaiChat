#pragma once

// UTF-8 JSON ABI shared by the Swift, Qt and Node-API clients. No network,
// filesystem, account credentials or UI callbacks cross this ownership boundary.
// A call owns its result until maiim_free. Multiple HTTP tickets may run at
// once. Stop platform callbacks before destroying the installation's client.
#ifdef __cplusplus
extern "C" {
#endif
// One capability decision per logical send. No vendor types are part of
// this contract. A legacy roster must have an explicit, authenticated origin.
typedef enum MaiIMRoute {
    MaiIMUnsupported = 0, MaiIMTencent = 1, MaiIMNative = 2
} MaiIMRoute;
// The first ordinary IM preference is frozen for the lifetime of the process.
// Reconnects, account changes and subsequent preference edits cannot rebind it.
MaiIMRoute maiim_chat_startup_route(const char* preference);
MaiIMRoute maiim_resolve_route(const char* scope, const char* transport, const char* kind,
                               int legacy_roster);
typedef struct MaiIMClient MaiIMClient;
MaiIMClient* maiim_create(const char* config_json);
char* maiim_call(MaiIMClient* client, const char* request_json);
// Encode an ordinary MaiIM send for the account HTTP adapter. A null return
// is invalid or unsupported. The caller owns the body until maiim_free.
char* maiim_chat_create(const char* operation, const char* receiver, const char* group_id,
                        const char* kind, const char* content);
// Shared ordinary-message steps. Supply action, message metadata and the
// last HTTP reply. Results contain no credentials or local filesystem paths.
char* maiim_chat_step(const char* request_json);
// Merge one progress event into this request's saved JSON array. The
// returned completed ID is empty for duplicate or incomplete items.
char* maiim_studio_commentary(const char* entries_json, const char* event_json);
void maiim_free(char* result_json);
void maiim_destroy(MaiIMClient* client);
#ifdef __cplusplus
}
#endif
