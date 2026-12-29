/* ============================================================================
 * Paragon OS M71 — Minimal Pure-Return DllMain for IParagonWidget Plugins
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Strictly zero I/O, zero allocations, and zero Win32 calls under loader lock.
 * ============================================================================ */
#ifdef _WIN32
#include <windows.h>

extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    (void)hinstDLL;
    (void)fdwReason;
    (void)lpvReserved;
    return TRUE;
}
#endif
