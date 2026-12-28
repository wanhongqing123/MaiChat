#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// A host supplies a private database path and a fully authenticated owner
// tuple. Only immutable, version-matched shell pages are eligible. The result
// is UTF-8 JSON owned by the caller. No prompt, outbox or execution API.
char* mai_received_command_read(const char* database, const char* identity, const char* field);
int mai_received_command_save(const char* database, const char* identity, const char* field,
                              const char* page);
void mai_received_command_free(char* result);
#ifdef __cplusplus
}
#endif
