#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Host must first bind the authenticated peer, session and input. Only
// ordered entries and incomplete text pieces are returned. Free the result with the paired API.
char* mai_studio_merge(const char* peer, const char* session, const char* input,
                       const char* saved, const char* event);
// Historical C name: accepts commandExecution or FC1 fileChange for the
// exact authorized item. FC1 adds only item.content and item.truncated.
// The public v1 snapshot stays immutable so replays still compare equally.
char* mai_studio_command_card(const char* summary, const char* device, const char* grant,
                              const char* session, const char* turn, const char* item,
                              const char* reply);
// MaiStudio v1 acknowledges a joined input with this exact success result.
// Only compare a terminal result attached to an input, never arbitrary text.
const char* mai_studio_joined_receipt(void);
void mai_studio_merge_free(char* value);
#ifdef __cplusplus
}
#endif
