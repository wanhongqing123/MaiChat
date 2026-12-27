#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Host must first bind the authenticated peer, session and input. Only
// ordered entries and incomplete text pieces are returned. Free the result with the paired API.
char* mai_studio_merge(const char* peer, const char* session, const char* input,
                       const char* saved, const char* event);
void mai_studio_merge_free(char* value);
#ifdef __cplusplus
}
#endif
