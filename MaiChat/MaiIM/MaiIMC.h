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
// Process-wide snapshot of up to 256 recent redacted delivery and transport
// events as a JSON array. Free with maiim_free. No host I/O or callbacks.
char* maiim_diagnostics(void);
// Encode an ordinary MaiIM send for the account HTTP adapter. A null return
// is invalid or unsupported. The caller owns the body until maiim_free.
char* maiim_chat_create(const char* operation, const char* receiver, const char* group_id,
                        const char* kind, const char* content);
// Shared ordinary-message steps. Supply action, message metadata and the
// last HTTP reply. Results contain no credentials or local filesystem paths.
// For an isolated local account fixture only, the host may pin the top-level
// loopback_port to its own object listener. Never derive it from a peer.
char* maiim_chat_step(const char* request_json);
void maiim_free(char* result_json);
void maiim_destroy(MaiIMClient* client);
#ifdef __cplusplus
}
#endif
