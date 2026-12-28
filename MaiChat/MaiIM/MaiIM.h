#pragma once

// Source consumers may include the individual contracts. Binary SDKs ship
// this umbrella expanded in-place, so existing C and C++ bridges need no changes.
#include "MaiIMC.h"
#include "SessionClient.h"
#ifdef __cplusplus
#include "MaiIMChat.h"
#include "MaiIMStudioClient.h"
#endif
