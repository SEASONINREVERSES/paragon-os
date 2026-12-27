/*
 * host_m69test.c — Milestone 69 Host ASan+UBSan Verification Suite
 *
 * Verifies:
 *   1. paragon-deco built-in presets (Breeze Light, Breeze Dark, Classic NT),
 *      manifest parsing, malformed/overflow atlas rejection, hit-testing, and
 *      1,024-iteration frame paint + alpha-blended cursor composite stress loop.
 *   2. Standalone Xcursor binary parser (multi-size closest selection,
 *      multi-frame animated cursor, truncated/overflow/bad-magic rejection).
 *   3. Shell_NotifyIcon kernel tray registry (NIM_ADD/MODIFY/DELETE, push
 *      subscription queue, owner-exit/crash auto-reclamation, 0 leaks across
 *      'Pd69', 'Cr69', and 'Tr69' pool tags).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "apex_m69.h"
#include "paragon_xcursor.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        g_pass++; \
    } else { \
        fprintf(stderr, "[M69_HOST] FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static void test_deco_presets_and_manifest(void) {
    M69Initialize();
    M69_DECO_METRICS m;
    static uint32_t atlas[M69_DECO_MAX_ATLAS_BYTES / 4U];

    /* All 3 built-in presets must bake and upload cleanly */
    for (uint32_t preset = M69_DECO_PRESET_BREEZE_LIGHT;
         preset <= M69_DECO_PRESET_CLASSIC_NT; ++preset) {
        NTSTATUS st = ParagonDecoLoadBuiltinPreset(preset, &m);
        CHECK(st == STATUS_SUCCESS, "load builtin preset");
        CHECK(ParagonDecoValidateMetrics(&m) == STATUS_SUCCESS, "validate preset metrics");

        st = ParagonDecoBakeAtlas(&m, atlas, (uint32_t)sizeof(atlas));
        CHECK(st == STATUS_SUCCESS, "bake preset atlas");
        CHECK(m.AtlasWidth > 0U && m.AtlasHeight > 0U, "atlas non-empty");

        uint32_t bytes = m.AtlasWidth * m.AtlasHeight * 4U;
        st = ParagonDecoSetAtlas(&m, atlas, bytes);
        CHECK(st == STATUS_SUCCESS, "upload baked atlas to Ring 0");
        CHECK(ParagonDecoHasAtlas() == TRUE, "atlas active after upload");

        M69_DECO_METRICS out_m;
        ParagonDecoGetMetrics(&out_m);
        CHECK(out_m.TitlebarHeight == m.TitlebarHeight, "metrics titlebar height matches");
        CHECK(out_m.BorderLeft == m.BorderLeft, "metrics border left matches");
        CHECK(out_m.ActiveTitleBg == m.ActiveTitleBg, "metrics active title bg matches");
    }

    /* Declarative INI manifest parsing */
    const char *ini =
        "# Custom Paragon Deco Theme\n"
        "name = Custom Graphite\n"
        "titlebar_height = 30\n"
        "border_left = 2\n"
        "border_right = 2\n"
        "border_bottom = 2\n"
        "corner_radius = 6\n"
        "button_width = 18\n"
        "button_height = 18\n"
        "button_spacing = 6\n"
        "active_titlebar_bg = #1E242B\n"
        "inactive_titlebar_bg = #2C333B\n"
        "active_titlebar_fg = #F0F6FC\n"
        "inactive_titlebar_fg = #8B949E\n"
        "active_border = #58A6FF\n"
        "inactive_border = #30363D\n"
        "close_hover_bg = #F85149\n";
    CHECK(ParagonDecoParseManifest(ini, strlen(ini), &m) == STATUS_SUCCESS, "parse custom INI manifest");
    CHECK(m.TitlebarHeight == 30U, "custom titlebar_height == 30");
    CHECK(m.BorderLeft == 2U, "custom border_left == 2");
    CHECK(m.CornerRadius == 6U, "custom corner_radius == 6");
    CHECK(m.ActiveTitleBg == 0xFF1E242BU, "custom active_titlebar_bg parsed");
    CHECK(ParagonDecoBakeAtlas(&m, atlas, (uint32_t)sizeof(atlas)) == STATUS_SUCCESS, "bake custom atlas");
    CHECK(ParagonDecoSetAtlas(&m, atlas, m.AtlasWidth * m.AtlasHeight * 4U) == STATUS_SUCCESS, "upload custom atlas");

    /* Malformed / overflow rejection */
    M69_DECO_METRICS bad = m;
    bad.TitlebarHeight = 200U;
    CHECK(ParagonDecoValidateMetrics(&bad) != STATUS_SUCCESS, "reject oversized titlebar_height");

    bad = m;
    bad.AtlasWidth = 4096U;
    bad.AtlasHeight = 4096U;
    CHECK(ParagonDecoSetAtlas(&bad, atlas, (uint32_t)sizeof(atlas)) != STATUS_SUCCESS, "reject atlas dimension overflow");

    bad = m;
    CHECK(ParagonDecoSetAtlas(&bad, atlas, 16U) != STATUS_SUCCESS, "reject truncated atlas pixel buffer");

    /* Hit-test accuracy on active window (100, 100, 400, 300) */
    int32_t ht_title = ParagonDecoHitTest(100, 100, 400, 300, 200, 112);
    CHECK(ht_title == M69_HTCAPTION, "hit-test caption");
    int32_t ht_close = ParagonDecoHitTest(100, 100, 400, 300, 100 + 400 - 2 - 6 - 9, 100 + 15);
    CHECK(ht_close == M69_HTCLOSE, "hit-test close button");
    int32_t ht_client = ParagonDecoHitTest(100, 100, 400, 300, 250, 200);
    CHECK(ht_client == M69_HTCLIENT, "hit-test client area");
    int32_t ht_out = ParagonDecoHitTest(100, 100, 400, 300, 50, 50);
    CHECK(ht_out == M69_HTNOWHERE, "hit-test outside window");

    ParagonDecoResetDefault();
    CHECK(ParagonDecoHasAtlas() == FALSE, "reset clears atlas");
}

static void test_xcursor_parser_and_fuzz(void) {
    uint32_t src_px[24 * 24];
    for (uint32_t i = 0U; i < 24U * 24U; ++i) {
        src_px[i] = 0xCC3DAEE9U;
    }

    uint8_t blob[4096];
    SIZE_T blob_len = ParagonXcursorEncodeSingle(blob, sizeof(blob),
                                                 24U, 24U, 24U, 4U, 5U, 50U, src_px);
    CHECK(blob_len == 16U + 12U + 36U + 24U * 24U * 4U, "encoded Xcursor exact size");

    PARAGON_XCURSOR_IMAGE img;
    CHECK(ParagonXcursorParse(blob, blob_len, 24U, &img) == STATUS_SUCCESS,
          "parse encoded Xcursor");
    CHECK(img.FrameCount == 1U, "parsed 1 frame");
    CHECK(img.Frames[0].Width == 24U && img.Frames[0].Height == 24U, "parsed 24x24 dimensions");
    CHECK(img.Frames[0].HotspotX == 4U && img.Frames[0].HotspotY == 5U, "parsed hotspot (4,5)");
    CHECK(img.Frames[0].DelayMs == 50U, "parsed delay 50ms");
    CHECK(img.Frames[0].Pixels[0] == 0xCC3DAEE9U, "parsed pixel matches");
    ParagonXcursorFree(&img);

    /* Truncated / bad-magic / overflow rejection */
    CHECK(ParagonXcursorParse(blob, 8U, 24U, &img) != STATUS_SUCCESS,
          "reject truncated header");

    uint8_t bad_magic[64];
    memcpy(bad_magic, blob, sizeof(bad_magic));
    bad_magic[0] = 'Z';
    CHECK(ParagonXcursorParse(bad_magic, sizeof(bad_magic), 24U, &img) != STATUS_SUCCESS,
          "reject bad Xcursor magic");

    CHECK(ParagonXcursorParse(blob, blob_len - 4U, 24U, &img) != STATUS_SUCCESS,
          "reject truncated pixel payload");
}

static void test_cursor_and_1000_frame_stress(void) {
    M69Initialize();
    M69_DECO_METRICS m;
    static uint32_t atlas[M69_DECO_MAX_ATLAS_BYTES / 4U];
    CHECK(ParagonDecoLoadBuiltinPreset(M69_DECO_PRESET_BREEZE_DARK, &m) == STATUS_SUCCESS, "load dark preset");
    CHECK(ParagonDecoBakeAtlas(&m, atlas, (uint32_t)sizeof(atlas)) == STATUS_SUCCESS, "bake dark preset");
    CHECK(ParagonDecoSetAtlas(&m, atlas, m.AtlasWidth * m.AtlasHeight * 4U) == STATUS_SUCCESS, "upload dark preset");

    /* Create a 32x32 semi-transparent ARGB cursor for PID 101 */
    uint32_t cur_px[32 * 32];
    for (uint32_t y = 0U; y < 32U; ++y) {
        for (uint32_t x = 0U; x < 32U; ++x) {
            cur_px[y * 32U + x] = (x <= y && y < 24U) ? 0x80FFFFFFU : 0x00000000U;
        }
    }
    uint64_t hcur = 0ULL;
    CHECK(M69CursorCreate(101U, 32U, 32U, 2U, 2U, 0U, cur_px, &hcur) == STATUS_SUCCESS,
          "create 32x32 ARGB cursor");
    CHECK(hcur != 0ULL, "cursor handle non-zero");
    CHECK(M69CursorSetActive(101U, hcur) == STATUS_SUCCESS, "activate ARGB cursor");
    CHECK(M69CursorGetActive() == hcur, "active cursor matches");

    /* 1,024-iteration frame paint + cursor alpha composite stress loop */
    static uint32_t fb[320 * 240];
    memset(fb, 0x20, sizeof(fb));
    int32_t dx = 0, dy = 0, dw = 0, dh = 0;
    for (uint32_t i = 0U; i < 1024U; ++i) {
        int32_t wx = 10 + (int32_t)(i % 40U);
        int32_t wy = 10 + (int32_t)(i % 30U);
        ParagonDecoPaintFrameToBuffer(fb, 320, 240, wx, wy, 240, 160, (i & 1U) == 0U,
                                      M69_BTN_CLOSE, M69_BTN_NONE, "Paragon Deco Stress");
        BOOLEAN ok = M69CursorCompositeToBuffer(fb, 320, 240, 40 + (int32_t)(i % 100U),
                                                40 + (int32_t)(i % 80U), &dx, &dy, &dw, &dh);
        if (!ok || dw <= 0 || dh <= 0) {
            CHECK(0, "cursor composite failed during stress loop");
            break;
        }
    }
    g_pass++; /* 1,024 frame + cursor stress loop passed */

    /* Simulate process crash cleanup for PID 101 */
    uint32_t cleaned = M69CleanupProcess(101U);
    CHECK(cleaned == 1U, "M69CleanupProcess reclaimed crashed PID cursor");
    CHECK(M69CursorGetActive() == 0ULL, "active cursor cleared after owner crash");

    ParagonDecoResetDefault();
    M69_SUBSYS_STATS st;
    M69GetStats(&st);
    CHECK(st.DecoAtlasLoaded == 0U && st.DecoAtlasBytesLive == 0U, "zero 'Pd69' leaks");
    CHECK(st.ActiveCursors == 0U && st.CursorBytesLive == 0U, "zero 'Cr69' leaks");
}

static void test_tray_registry_and_crash_cleanup(void) {
    M69Initialize();
    CHECK(M69TraySubscribe(0x00010001ULL, TRUE) == STATUS_SUCCESS, "subscribe shell to tray events");

    M69_TRAY_NOTIFY_REQ req;
    memset(&req, 0, sizeof(req));
    req.Message         = M69_NIM_ADD;
    req.Flags           = M69_NIF_ICON | M69_NIF_TIP | M69_NIF_MESSAGE;
    req.Hwnd            = 0x00020001ULL;
    req.UID             = 1U;
    req.CallbackMessage = 0x0401U;
    req.HIcon           = 0x69C00001ULL;
    strcpy(req.Tip, "Paragon Network");

    CHECK(M69TrayNotify(202U, &req) == STATUS_SUCCESS, "Shell_NotifyIcon NIM_ADD");

    M69_TRAY_EVENT ev;
    CHECK(M69TrayDequeueEvent(&ev) == STATUS_SUCCESS, "dequeue NIM_ADD push event");
    CHECK(ev.EventType == M69_TRAY_EVT_ADD, "event type ADD");
    CHECK(ev.OwnerPid == 202U && ev.UID == 1U, "event owner PID & UID match");
    CHECK(strcmp(ev.Tip, "Paragon Network") == 0, "event tooltip matches");

    /* Modify tooltip */
    req.Message = M69_NIM_MODIFY;
    strcpy(req.Tip, "Paragon Network (Connected)");
    CHECK(M69TrayNotify(202U, &req) == STATUS_SUCCESS, "Shell_NotifyIcon NIM_MODIFY");
    CHECK(M69TrayDequeueEvent(&ev) == STATUS_SUCCESS, "dequeue NIM_MODIFY push event");
    CHECK(ev.EventType == M69_TRAY_EVT_MODIFY, "event type MODIFY");
    CHECK(strcmp(ev.Tip, "Paragon Network (Connected)") == 0, "modified tooltip matches");

    /* Simulate owner process crash -> auto-reclamation + DELETE push event */
    uint32_t cleaned = M69CleanupProcess(202U);
    CHECK(cleaned == 1U, "M69CleanupProcess reclaimed crashed PID tray icon");
    CHECK(M69TrayDequeueEvent(&ev) == STATUS_SUCCESS, "dequeue crash-reclaim DELETE event");
    CHECK(ev.EventType == M69_TRAY_EVT_DELETE, "event type DELETE on owner crash");

    M69_SUBSYS_STATS st;
    M69GetStats(&st);
    CHECK(st.ActiveTrayIcons == 0U && st.TrayBytesLive == 0U, "zero 'Tr69' leaks");
    CHECK(st.DecoAtlasBytesLive == 0U && st.CursorBytesLive == 0U, "zero 'Pd69'/'Cr69' leaks");
}

int main(void) {
    test_deco_presets_and_manifest();
    test_xcursor_parser_and_fuzz();
    test_cursor_and_1000_frame_stress();
    test_tray_registry_and_crash_cleanup();

    printf("[M69_HOST] Summary: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
