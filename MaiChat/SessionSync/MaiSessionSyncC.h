#pragma once
// Source compatibility only. The SDK owns the only session implementation.
#include "../MaiIM/SessionClient.h"
typedef MaiIMSessionHandle MaiSessionSyncHandle;
typedef MaiIMSessionEventCallback MaiSessionSyncEventCallback;
#define maiSessionSyncCreate maiimSessionCreate
#define maiSessionSyncSetNodes maiimSessionSetNodes
#define maiSessionSyncImportViewerHistory maiimSessionImportViewerHistory
#define maiSessionSyncSetCache maiimSessionSetCache
#define maiSessionSyncStart maiimSessionStart
#define maiSessionSyncUpdateBearer maiimSessionUpdateBearer
#define maiSessionSyncSend maiimSessionSend
#define maiSessionSyncStop maiimSessionStop
#define maiSessionSyncDestroy maiimSessionDestroy
