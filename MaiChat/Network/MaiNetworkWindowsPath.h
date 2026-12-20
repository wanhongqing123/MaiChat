#pragma once

#ifdef _WIN32
#include <algorithm>
#include <string>
#include <windows.h>

// Extend only absolute filesystem paths at the Win32 I/O boundary. Leave
// caller-facing paths, workspace checks and checkpoint source IDs unchanged.
inline std::wstring maiNetworkWindowsPath(const char* path) {
    if (!path) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring wide(size_t(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide.data(), count) != count)
        return {};
    wide.pop_back();
    std::replace(wide.begin(), wide.end(), L'/', L'\\');
    // Reserve space for sibling checkpoint and .maitmp-<pid>-<tick>-<seq> files.
    if (wide.size() + 64 < MAX_PATH || wide.rfind(L"\\\\?\\", 0) == 0 || wide.rfind(L"\\\\.\\", 0) == 0)
        return wide;
    if (wide.rfind(L"\\\\", 0) != 0 && !(wide[1] == L':' && wide[2] == L'\\')) return wide;
    // Extended paths do not interpret dot components. Normalize them first.
    const DWORD required = GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr);
    if (!required || required >= 32767) return {};
    std::wstring full(required, L'\0');
    const DWORD length = GetFullPathNameW(wide.c_str(), required, full.data(), nullptr);
    if (!length || length >= required) return {};
    full.resize(length);
    if (full.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + full.substr(2);
    return L"\\\\?\\" + full;
}
#endif
