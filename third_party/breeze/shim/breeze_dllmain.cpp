/* SPDX-License-Identifier: MIT */
/*
 * Minimal DllMain for isolated breeze.dll QStylePlugin.
 * Keeps DllMain strictly minimal to prevent loader-lock deadlocks under QPluginLoader.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}
#endif
