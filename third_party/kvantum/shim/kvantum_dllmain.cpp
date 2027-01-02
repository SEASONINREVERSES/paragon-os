/* SPDX-License-Identifier: MIT */
/*
 * Minimal pure-return DllMain for isolated kvantum.dll QStylePlugin.
 * Keeps DllMain strictly free of Win32/loader calls to prevent loader-lock
 * deadlocks under Qt 5 QPluginLoader.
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
