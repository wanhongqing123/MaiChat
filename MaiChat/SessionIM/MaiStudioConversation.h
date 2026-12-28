#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Host must first bind the authenticated peer, session and input. Only
// ordered entries and incomplete text pieces are returned. Free the result with the paired API.
char* mai_studio_merge(const char* peer, const char* session, const char* input,
                       const char* saved, const char* event);
// Normalize only the private response for the exact authenticated item.
// The public v1 snapshot stays immutable so replays still compare equally.
char* mai_studio_command_card(const char* summary, const char* device, const char* grant,
                              const char* session, const char* turn, const char* item,
                              const char* reply);
void mai_studio_merge_free(char* value);
#ifdef __cplusplus
}
#endif
