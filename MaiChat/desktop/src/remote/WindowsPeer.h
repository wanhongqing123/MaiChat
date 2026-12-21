#pragma once

// Chromium libc++ and Qt/MSVC cannot exchange C++ objects or heap ownership.
// Inputs are borrowed for a call, events for the duration of the callback.
#ifdef MAICHAT_PEER_BUILD
#define MC_PEER __declspec(dllexport)
#else
#define MC_PEER __declspec(dllimport)
#endif
struct McTurn { const char *url, *username, *password; };
enum McEvent { Description = 1, Motion = 2, Input = 3, Video = 4, Ready = 5, Failed = 6 };
using McNotify = void (*)(void*, int, const void*, int, int);
struct McPeer;
extern "C" {
MC_PEER McPeer* mcStart(int host, const McTurn*, int count, McNotify, void*);
MC_PEER void mcDescription(McPeer*, const char* sdp);
MC_PEER void mcFrame(McPeer*, const unsigned char* bgra, int width, int height);
MC_PEER int mcSend(McPeer*, int channel, const void*, int length);
MC_PEER void mcStop(McPeer*);
}
