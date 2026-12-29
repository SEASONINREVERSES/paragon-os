/* ============================================================================
 * Paragon OS M71 — Declarative Multi-Panel Config & Multi-Edge WorkArea Solver
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT C11 library (zero external JSON/KConfig dependencies):
 *   - Parses & serializes \APEX\USERS\<User>\panels.json and
 *     \APEX\CONFIG\panels.default.json
 *   - Provides 4 out-of-the-box layout presets (zero Universal Top Menu):
 *       1. windows-traditional (default)
 *       2. top-bar-dock
 *       3. gnome2-split
 *       4. unity-style
 *   - Computes combined multi-edge SPI_SETWORKAREA usable desktop rectangle
 *     and exact non-overlapping panel geometries at any display resolution
 *     (800x600, 1024x768, 1280x720, etc.)
 * ============================================================================ */
#ifndef PARAGON_PANELS_H
#define PARAGON_PANELS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PARAGON_MAX_PANELS             8U
#define PARAGON_MAX_WIDGETS_PER_PANEL  16U
#define PARAGON_PANEL_MIN_THICKNESS    28U
#define PARAGON_PANEL_MAX_THICKNESS    64U
#define PARAGON_PANEL_DEFAULT_THICK    40U
#define PARAGON_WORKAREA_MIN_W         160
#define PARAGON_WORKAREA_MIN_H         120

typedef enum _PARAGON_PANEL_EDGE {
    PARAGON_EDGE_TOP    = 0,
    PARAGON_EDGE_BOTTOM = 1,
    PARAGON_EDGE_LEFT   = 2,
    PARAGON_EDGE_RIGHT  = 3
} PARAGON_PANEL_EDGE;

typedef enum _PARAGON_PANEL_STYLE {
    PARAGON_PANEL_FULL_WIDTH    = 0,
    PARAGON_PANEL_FLOATING_DOCK = 1
} PARAGON_PANEL_STYLE;

typedef enum _PARAGON_LAYOUT_PRESET {
    PARAGON_PRESET_WINDOWS_TRADITIONAL = 0,
    PARAGON_PRESET_TOP_BAR_DOCK        = 1,
    PARAGON_PRESET_GNOME2_SPLIT        = 2,
    PARAGON_PRESET_UNITY_STYLE         = 3,
    PARAGON_PRESET_COUNT               = 4
} PARAGON_LAYOUT_PRESET;

typedef struct _PARAGON_RECT {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} PARAGON_RECT;

typedef struct _PARAGON_WIDGET_SPEC {
    char id[32];      /* e.g. "app-launcher", "taskbar", "system-tray" */
    char mode[24];    /* e.g. "classic", "icon", "expanding", "fixed" */
    uint32_t size_px; /* optional fixed size for spacer/icon widgets */
} PARAGON_WIDGET_SPEC;

typedef struct _PARAGON_PANEL_SPEC {
    char id[32];
    PARAGON_PANEL_EDGE edge;
    PARAGON_PANEL_STYLE style;
    uint32_t thickness; /* clamped to [28, 64] */
    uint32_t margin_px; /* floating dock edge margin (0 for full-width) */
    uint32_t max_span_pct; /* floating dock max width/height % (20..100) */
    uint8_t enabled;
    uint32_t widget_count;
    PARAGON_WIDGET_SPEC widgets[PARAGON_MAX_WIDGETS_PER_PANEL];
} PARAGON_PANEL_SPEC;

typedef struct _PARAGON_PANEL_CONFIG {
    uint32_t version;
    char preset_name[32];
    uint32_t panel_count;
    PARAGON_PANEL_SPEC panels[PARAGON_MAX_PANELS];
} PARAGON_PANEL_CONFIG;

/* Initialize a config from one of the 4 built-in layout presets. */
void ParagonPanelsInitPreset(PARAGON_PANEL_CONFIG *cfg, PARAGON_LAYOUT_PRESET preset);

/* Map preset name ("windows-traditional", "top-bar-dock", "gnome2-split",
 * "unity-style") to enum. Returns 1 on match, 0 otherwise. */
int ParagonPanelsPresetFromName(const char *name, PARAGON_LAYOUT_PRESET *out_preset);
const char *ParagonPanelsPresetName(PARAGON_LAYOUT_PRESET preset);

/* Parse declarative panels.json text into cfg.
 * Returns 1 on success (with at least 1 valid panel), 0 on malformed input
 * (in which case cfg is initialized to PARAGON_PRESET_WINDOWS_TRADITIONAL). */
int ParagonPanelsParseJson(const char *json_text, size_t json_len, PARAGON_PANEL_CONFIG *out_cfg);

/* Serialize cfg to deterministic, pretty-printed panels.json.
 * Returns bytes written (excluding NUL), or 0 if buffer too small / invalid. */
size_t ParagonPanelsToJson(const PARAGON_PANEL_CONFIG *cfg, char *out_buf, size_t out_cap);

/* Combined multi-edge SPI_SETWORKAREA solver:
 * Computes the inner usable desktop rectangle from the union of all enabled
 * top/bottom/left/right panels. Clamps insets so usable area >= 160x120. */
int ParagonSolveWorkArea(const PARAGON_PANEL_CONFIG *cfg,
                         int32_t screen_w, int32_t screen_h,
                         PARAGON_RECT *out_work_area);

/* Compute the exact screen-space rectangle of panel `panel_idx` for a given
 * display resolution, avoiding corner overlaps between horizontal and vertical
 * panels and centering floating docks along their edge. */
int ParagonComputePanelRect(const PARAGON_PANEL_CONFIG *cfg,
                            uint32_t panel_idx,
                            int32_t screen_w, int32_t screen_h,
                            PARAGON_RECT *out_rect);

/* Clamp a maximized WS_CAPTION window to work_area, or expand a captionless
 * fullscreen window to the full display (0, 0, screen_w, screen_h). */
void ParagonClampWindowToWorkArea(const PARAGON_RECT *work_area,
                                  int is_fullscreen,
                                  int32_t screen_w, int32_t screen_h,
                                  PARAGON_RECT *in_out_rect);

#ifdef __cplusplus
}
#endif

#endif /* PARAGON_PANELS_H */
