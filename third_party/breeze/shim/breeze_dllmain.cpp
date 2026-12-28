/* SPDX-License-Identifier: MIT */
/*
 * Minimal DllMain for isolated breeze.dll QStylePlugin.
 * Keeps DllMain strictly minimal (no Win32 calls) to prevent loader-lock
 * deadlocks under QPluginLoader.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst;
    (void)reason;
    (void)reserved;
    return TRUE;
}
#endif
