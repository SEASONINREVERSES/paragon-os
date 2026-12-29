/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Declarative App Launcher Registry (apps.json)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT C11 parser for \APEX\CONFIG\apps.json with built-in fallback if
 * missing or malformed, consumed by w_launch.dll, w_quick.dll, and host tests.
 * ============================================================================ */
#ifndef PARAGON_APPS_H
#define PARAGON_APPS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PARAGON_APPS_MAX_ENTRIES   48U
#define PARAGON_APPS_NAME_MAX      64U
#define PARAGON_APPS_PATH_MAX      128U
#define PARAGON_APPS_ICON_MAX      64U
#define PARAGON_APPS_CAT_MAX       32U
#define PARAGON_APPS_BADGE_MAX     8U

typedef struct PARAGON_APP_ENTRY {
    char     display_name[PARAGON_APPS_NAME_MAX];
    char     exe_path[PARAGON_APPS_PATH_MAX];
    char     icon_name[PARAGON_APPS_ICON_MAX];
    char     category[PARAGON_APPS_CAT_MAX];
    char     badge[PARAGON_APPS_BADGE_MAX];
    uint32_t accent_rgb;
    int      pinned;
} PARAGON_APP_ENTRY;

typedef struct PARAGON_APP_REGISTRY {
    PARAGON_APP_ENTRY entries[PARAGON_APPS_MAX_ENTRIES];
    uint32_t          count;
    int               used_fallback;
} PARAGON_APP_REGISTRY;

/* Populate built-in default Paragon OS application list */
void paragon_apps_load_defaults(PARAGON_APP_REGISTRY *out_reg);

/* Parse apps.json buffer; returns 1 on valid JSON with >=1 entry, 0 on malformed
 * (automatically populating defaults with used_fallback = 1). */
int  paragon_apps_parse_json(const char *json_text, size_t len,
                             PARAGON_APP_REGISTRY *out_reg);

/* Load apps.json from disk path; falls back cleanly to defaults if missing or malformed. */
int  paragon_apps_load_file(const char *path, PARAGON_APP_REGISTRY *out_reg);

#ifdef __cplusplus
}
#endif

#endif /* PARAGON_APPS_H */
