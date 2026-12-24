// Match the MaiStudio session Avatar. The validated wire IDs are ASCII, so
// summing their bytes matches the desktop's sum of UTF-16 character codes.
// A title edit, roster reordering or local storage key must not change the tint.
#pragma once
#include <stdint.h>

typedef struct MaiStudioSessionColors {
    uint32_t foreground;
    uint32_t background;
} MaiStudioSessionColors;

static inline MaiStudioSessionColors maiStudioSessionColors(const char* sessionId) {
    // Studio hues 214, 256, 163, 28, 326, 198 at 83%/57% and 85%/93% HSL.
    static const MaiStudioSessionColors palette[] = {
        {0x3685ec, 0xdeebfc}, {0x6736ec, 0xe6defc}, {0x36ecb9, 0xdefcf4},
        {0xec8b36, 0xfcecde}, {0xec369d, 0xfcdeef}, {0x36b6ec, 0xdef3fc}
    };
    unsigned int sum = 0;
    for (; sessionId && *sessionId; ++sessionId) sum += (unsigned char)*sessionId;
    return palette[sum % (sizeof(palette) / sizeof(palette[0]))];
}
