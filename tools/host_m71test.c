/* ============================================================================
 * Paragon OS M71 — Host ASan+UBSan Unit Test Suite (panels.json & WorkArea)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 * ============================================================================ */
#include "paragon_panels.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[M71_TEST] FAIL (%s:%d): %s\n", __FILE__, __LINE__, msg); \
        g_failures++; \
    } \
} while (0)

static void test_presets_and_workareas(void) {
    const int32_t res[3][2] = { {800, 600}, {1024, 768}, {1280, 720} };

    for (int p = 0; p < PARAGON_PRESET_COUNT; ++p) {
        PARAGON_PANEL_CONFIG cfg;
        ParagonPanelsInitPreset(&cfg, (PARAGON_LAYOUT_PRESET)p);
        EXPECT(cfg.panel_count >= 1U && cfg.panel_count <= PARAGON_MAX_PANELS,
               "preset panel_count in bounds");

        PARAGON_LAYOUT_PRESET back = PARAGON_PRESET_WINDOWS_TRADITIONAL;
        EXPECT(ParagonPanelsPresetFromName(cfg.preset_name, &back) == 1 && (int)back == p,
               "preset name round-trip");

        /* Zero Universal Top Menu / global-menu widgets in any preset */
        for (uint32_t i = 0; i < cfg.panel_count; ++i) {
            EXPECT(cfg.panels[i].thickness >= PARAGON_PANEL_MIN_THICKNESS &&
                   cfg.panels[i].thickness <= PARAGON_PANEL_MAX_THICKNESS,
                   "preset thickness clamped [28..64]");
            for (uint32_t w = 0; w < cfg.panels[i].widget_count; ++w) {
                EXPECT(strcmp(cfg.panels[i].widgets[w].id, "global-menu") != 0 &&
                       strcmp(cfg.panels[i].widgets[w].id, "appmenu") != 0,
                       "zero Universal Top Menu widget in preset");
            }
        }

        /* Test WorkArea & non-overlapping panel rects across all 3 display resolutions */
        for (int r = 0; r < 3; ++r) {
            int32_t sw = res[r][0], sh = res[r][1];
            PARAGON_RECT wa;
            EXPECT(ParagonSolveWorkArea(&cfg, sw, sh, &wa) == 1, "ParagonSolveWorkArea succeeds");
            EXPECT(wa.right - wa.left >= PARAGON_WORKAREA_MIN_W, "workarea width >= 160");
            EXPECT(wa.bottom - wa.top >= PARAGON_WORKAREA_MIN_H, "workarea height >= 120");

            /* Verify exact multi-edge insets per preset */
            if (p == PARAGON_PRESET_WINDOWS_TRADITIONAL) {
                EXPECT(wa.left == 0 && wa.top == 0 && wa.right == sw && wa.bottom == sh - 40,
                       "windows-traditional bottom 40px inset");
            } else if (p == PARAGON_PRESET_TOP_BAR_DOCK) {
                EXPECT(wa.left == 0 && wa.top == 30 && wa.right == sw && wa.bottom == sh - 54,
                       "top-bar-dock top 30px + bottom floating dock 48+6px inset");
            } else if (p == PARAGON_PRESET_GNOME2_SPLIT) {
                EXPECT(wa.left == 0 && wa.top == 30 && wa.right == sw && wa.bottom == sh - 36,
                       "gnome2-split top 30px + bottom 36px inset");
            } else if (p == PARAGON_PRESET_UNITY_STYLE) {
                EXPECT(wa.left == 52 && wa.top == 28 && wa.right == sw && wa.bottom == sh,
                       "unity-style left 52px + top 28px inset");
            }

            /* Verify panel rects don't overlap each other */
            PARAGON_RECT prects[PARAGON_MAX_PANELS];
            for (uint32_t i = 0; i < cfg.panel_count; ++i) {
                EXPECT(ParagonComputePanelRect(&cfg, i, sw, sh, &prects[i]) == 1,
                       "ParagonComputePanelRect succeeds");
                EXPECT(prects[i].left >= 0 && prects[i].top >= 0 &&
                       prects[i].right <= sw && prects[i].bottom <= sh,
                       "panel rect within screen bounds");
                EXPECT(prects[i].right > prects[i].left && prects[i].bottom > prects[i].top,
                       "panel rect non-empty");
            }
            for (uint32_t a = 0; a < cfg.panel_count; ++a) {
                for (uint32_t b = a + 1U; b < cfg.panel_count; ++b) {
                    int overlap_x = (prects[a].left < prects[b].right && prects[b].left < prects[a].right);
                    int overlap_y = (prects[a].top < prects[b].bottom && prects[b].top < prects[a].bottom);
                    EXPECT(!(overlap_x && overlap_y), "no overlapping corner geometry between panels");
                }
            }

            /* Maximized WS_CAPTION clamps to workarea; fullscreen covers full display */
            PARAGON_RECT win_max = { -10, -10, sw + 50, sh + 50 };
            ParagonClampWindowToWorkArea(&wa, 0, sw, sh, &win_max);
            EXPECT(win_max.left == wa.left && win_max.top == wa.top &&
                   win_max.right == wa.right && win_max.bottom == wa.bottom,
                   "maximized window clamped to multi-edge workarea");

            PARAGON_RECT win_fs = { 100, 100, 400, 300 };
            ParagonClampWindowToWorkArea(&wa, 1, sw, sh, &win_fs);
            EXPECT(win_fs.left == 0 && win_fs.top == 0 &&
                   win_fs.right == sw && win_fs.bottom == sh,
                   "fullscreen window expands to full display");
        }
    }
}

static void test_json_roundtrip_and_fallback(void) {
    char buf[8192];
    for (int p = 0; p < PARAGON_PRESET_COUNT; ++p) {
        PARAGON_PANEL_CONFIG orig, parsed;
        ParagonPanelsInitPreset(&orig, (PARAGON_LAYOUT_PRESET)p);
        size_t len = ParagonPanelsToJson(&orig, buf, sizeof(buf));
        EXPECT(len > 64U && len < sizeof(buf), "ParagonPanelsToJson wrote valid buffer");
        EXPECT(ParagonPanelsParseJson(buf, len, &parsed) == 1, "ParagonPanelsParseJson round-trip");
        EXPECT(parsed.panel_count == orig.panel_count, "round-trip panel_count matches");
        EXPECT(strcmp(parsed.preset_name, orig.preset_name) == 0, "round-trip preset_name matches");
        for (uint32_t i = 0; i < orig.panel_count; ++i) {
            EXPECT(parsed.panels[i].edge == orig.panels[i].edge, "round-trip edge matches");
            EXPECT(parsed.panels[i].style == orig.panels[i].style, "round-trip style matches");
            EXPECT(parsed.panels[i].thickness == orig.panels[i].thickness, "round-trip thickness matches");
            EXPECT(parsed.panels[i].widget_count == orig.panels[i].widget_count, "round-trip widget_count");
        }
    }

    /* Thickness clamping [28..64] on custom JSON */
    const char *custom_json =
        "{\"version\":1,\"preset\":\"custom\",\"panels\":["
        "{\"id\":\"p1\",\"edge\":\"top\",\"style\":\"full-width\",\"thickness\":12,\"widgets\":[{\"id\":\"clock-calendar\"}]},"
        "{\"id\":\"p2\",\"edge\":\"right\",\"style\":\"full-width\",\"thickness\":120,\"widgets\":[{\"id\":\"sysmon\"}]}"
        "]}";
    PARAGON_PANEL_CONFIG custom;
    EXPECT(ParagonPanelsParseJson(custom_json, strlen(custom_json), &custom) == 1,
           "custom JSON parsed");
    EXPECT(custom.panel_count == 2U, "custom JSON has 2 panels");
    EXPECT(custom.panels[0].thickness == PARAGON_PANEL_MIN_THICKNESS, "thickness 12 clamped to 28");
    EXPECT(custom.panels[1].thickness == PARAGON_PANEL_MAX_THICKNESS, "thickness 120 clamped to 64");

    /* Malformed JSON falls back cleanly to windows-traditional */
    PARAGON_PANEL_CONFIG bad;
    EXPECT(ParagonPanelsParseJson("{broken json!!!", 15, &bad) == 0, "malformed JSON returns 0");
    EXPECT(strcmp(bad.preset_name, "windows-traditional") == 0 && bad.panel_count == 1U,
           "malformed JSON falls back to windows-traditional");

    /* Default asset file parses cleanly */
    FILE *f = fopen("assets/config/panels.default.json", "rb");
    EXPECT(f != NULL, "assets/config/panels.default.json exists");
    if (f) {
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
        PARAGON_PANEL_CONFIG def_cfg;
        EXPECT(ParagonPanelsParseJson(buf, n, &def_cfg) == 1, "panels.default.json parses cleanly");
        EXPECT(def_cfg.panel_count == 1U && def_cfg.panels[0].edge == PARAGON_EDGE_BOTTOM,
               "panels.default.json is bottom panel");
    }
}

int main(void) {
    test_presets_and_workareas();
    test_json_roundtrip_and_fallback();
    if (g_failures > 0) {
        fprintf(stderr, "[M71_TEST] FAILED (%d failures)\n", g_failures);
        return 1;
    }
    printf("[M71_TEST] ALL PASS (4 presets, 3 resolutions, multi-edge SPI_SETWORKAREA, JSON round-trip, malformed fallback)\n");
    return 0;
}
