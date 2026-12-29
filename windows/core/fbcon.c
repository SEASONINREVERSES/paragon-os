/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — RAM-Buffered Verbose Boot Console (fbcon.c)
 *
 * - Backed by a static RAM character cell grid (160x60) + static 32-bpp RAM
 *   row shadow surface (1280x16 = 80 KiB).
 * - Strictly ZERO VRAM readbacks: all glyph blending and scrolling happen in
 *   RAM; LFB receives only sequential write-only bursts followed by batched
 *   VideoPresentRect() flushes (per newline or ~16 ms).
 * - Completely decoupled from win32k.sys locks.
 * - Compiles cleanly for Ring 0 amd64 and host ASan/UBSan (-DAPEX_HOST_BUILD).
 * ============================================================================ */
#include "apex_fbcon.h"
#include "apex_font.h"

#ifndef APEX_HOST_BUILD
#include "apex_win32k.h"
#endif

typedef struct _FBCON_CELL {
    char     ch;
    uint8_t  pad[3];
    uint32_t fg;
    uint32_t bg;
} FBCON_CELL;

#define FBCON_BG_DEFAULT     0xFF0B1120U
#define FBCON_BG_HEADER      0xFF1E293BU
#define FBCON_FG_HEADER      0xFFF8FAFCU
#define FBCON_FG_HEADER_SUB  0xFF94A3B8U
#define FBCON_FG_TIME        0xFF94A3B8U
#define FBCON_FG_TAG         0xFF67E8F9U
#define FBCON_FG_TEXT        0xFFF8FAFCU
#define FBCON_FG_OK          0xFF22C55EU
#define FBCON_FG_WARN        0xFFF59E0BU
#define FBCON_FG_FAIL        0xFFEF4444U
#define FBCON_FG_INFO        0xFF38BDF8U

static FBCON_CELL  g_FbconGrid[FBCON_MAX_ROWS][FBCON_MAX_COLS];
static uint8_t     g_FbconRowDirty[FBCON_MAX_ROWS];
static uint32_t    g_FbconRowShadow[1280U * FBCON_CELL_H];

static BOOLEAN     g_FbconActive          = FALSE;
static uint32_t    g_FbconWidth           = 0U;
static uint32_t    g_FbconHeight          = 0U;
static uint32_t    g_FbconCols            = 0U;
static uint32_t    g_FbconRows            = 0U;
static uint32_t    g_FbconCursorRow       = FBCON_HEADER_ROWS;
static uint32_t    g_FbconCursorCol       = 0U;
static uint32_t    g_FbconRecordsRendered = 0U;
static uint32_t    g_FbconScrollCount     = 0U;
static uint32_t    g_FbconFlushCount      = 0U;
static uint32_t    g_FbconLastFlushMs     = 0U;

#ifdef APEX_HOST_BUILD
static uint32_t   *g_HostLfb              = NULL;
static uint32_t    g_HostLfbW             = 0U;
static uint32_t    g_HostLfbH             = 0U;

void FbconHostAttachSurface(uint32_t *ram_lfb, uint32_t width, uint32_t height) {
    g_HostLfb  = ram_lfb;
    g_HostLfbW = width;
    g_HostLfbH = height;
}
#endif

static void fbcon_clear_row(uint32_t row, uint32_t bg) {
    if (row >= FBCON_MAX_ROWS) return;
    for (uint32_t c = 0U; c < g_FbconCols; ++c) {
        g_FbconGrid[row][c].ch = ' ';
        g_FbconGrid[row][c].fg = FBCON_FG_TEXT;
        g_FbconGrid[row][c].bg = bg;
    }
    g_FbconRowDirty[row] = 1U;
}

static void fbcon_put_str_at(uint32_t row, uint32_t *col, const char *s, uint32_t fg, uint32_t bg) {
    if (!s || !col || row >= g_FbconRows) return;
    while (*s && *col < g_FbconCols) {
        char ch = *s++;
        if (ch < 0x20 || ch > 0x7E) ch = ' ';
        g_FbconGrid[row][*col].ch = ch;
        g_FbconGrid[row][*col].fg = fg;
        g_FbconGrid[row][*col].bg = bg;
        (*col)++;
    }
    g_FbconRowDirty[row] = 1U;
}

static void fbcon_put_u64_at(uint32_t row, uint32_t *col, uint64_t val, uint32_t fg, uint32_t bg) {
    char buf[24];
    uint32_t n = 0U;
    if (val == 0ULL) {
        buf[n++] = '0';
    } else {
        while (val > 0ULL && n < 23U) {
            buf[n++] = (char)('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    while (n > 0U && *col < g_FbconCols) {
        g_FbconGrid[row][*col].ch = buf[--n];
        g_FbconGrid[row][*col].fg = fg;
        g_FbconGrid[row][*col].bg = bg;
        (*col)++;
    }
    g_FbconRowDirty[row] = 1U;
}

static void fbcon_scroll_up_one_row(void) {
    if (g_FbconRows <= FBCON_HEADER_ROWS + 1U) return;
    /* Pure RAM cell grid shift — zero VRAM readbacks */
    for (uint32_t r = FBCON_HEADER_ROWS; r + 1U < g_FbconRows; ++r) {
        for (uint32_t c = 0U; c < g_FbconCols; ++c) {
            g_FbconGrid[r][c] = g_FbconGrid[r + 1U][c];
        }
        g_FbconRowDirty[r] = 1U;
    }
    fbcon_clear_row(g_FbconRows - 1U, FBCON_BG_DEFAULT);
    g_FbconScrollCount++;
}

static void fbcon_advance_line(void) {
    g_FbconCursorCol = 0U;
    if (g_FbconCursorRow + 1U < g_FbconRows) {
        g_FbconCursorRow++;
    } else {
        fbcon_scroll_up_one_row();
        g_FbconCursorRow = g_FbconRows - 1U;
    }
}

static void fbcon_render_row_to_shadow(uint32_t row, uint32_t bw) {
    /* Fill row shadow band in RAM with row background (no VRAM reads) */
    uint32_t row_bg = (row < FBCON_HEADER_ROWS) ? FBCON_BG_HEADER : FBCON_BG_DEFAULT;
    uint32_t total_px = bw * FBCON_CELL_H;
    for (uint32_t i = 0U; i < total_px; ++i) {
        g_FbconRowShadow[i] = row_bg;
    }

    char one[2] = { ' ', '\0' };
    for (uint32_t c = 0U; c < g_FbconCols; ++c) {
        const FBCON_CELL *cell = &g_FbconGrid[row][c];
        LONG x0 = (LONG)(c * FBCON_CELL_W);
        if (cell->bg != row_bg) {
            for (uint32_t py = 0U; py < FBCON_CELL_H; ++py) {
                uint32_t *dst = g_FbconRowShadow + (py * bw) + (uint32_t)x0;
                for (uint32_t px = 0U; px < FBCON_CELL_W && (uint32_t)x0 + px < bw; ++px) {
                    dst[px] = cell->bg;
                }
            }
        }
        if (cell->ch != ' ') {
            one[0] = cell->ch;
            EngDrawTextToBufferClipped(g_FbconRowShadow, (LONG)bw, (LONG)FBCON_CELL_H, FALSE,
                                       x0, 0, x0 + (LONG)FBCON_CELL_W, (LONG)FBCON_CELL_H,
                                       x0, 1, one, ApexFontMono, cell->fg, 0U);
        }
    }
}

void FbconFlush(void) {
    if (!g_FbconActive) return;

    uint32_t *lfb = NULL;
    uint32_t lfb_w = 0U;
    uint32_t lfb_h = 0U;

#ifdef APEX_HOST_BUILD
    lfb   = g_HostLfb;
    lfb_w = g_HostLfbW;
    lfb_h = g_HostLfbH;
#else
    PVIDEO_MODE_INFO vm = VideoGetModeInfo();
    if (!vm || !vm->HardwareBacked || !vm->Framebuffer) return;
    lfb   = vm->Framebuffer;
    lfb_w = vm->Width;
    lfb_h = vm->Height;
#endif
    if (!lfb || lfb_w == 0U || lfb_h == 0U) return;
    uint32_t bw = (lfb_w > 1280U) ? 1280U : lfb_w;

    uint32_t min_dirty = g_FbconRows;
    uint32_t max_dirty = 0U;
    BOOLEAN any_dirty = FALSE;

    for (uint32_t r = 0U; r < g_FbconRows; ++r) {
        if (!g_FbconRowDirty[r]) continue;
        uint32_t y_base = r * FBCON_CELL_H;
        if (y_base + FBCON_CELL_H > lfb_h) break;

        fbcon_render_row_to_shadow(r, bw);

        /* Sequential write-only burst from RAM shadow into LFB (zero VRAM readbacks) */
        for (uint32_t py = 0U; py < FBCON_CELL_H; ++py) {
            uint32_t *dst_row = lfb + ((y_base + py) * lfb_w);
            const uint32_t *src_row = g_FbconRowShadow + (py * bw);
            for (uint32_t px = 0U; px < bw; ++px) {
                dst_row[px] = src_row[px];
            }
        }

        g_FbconRowDirty[r] = 0U;
        if (!any_dirty || r < min_dirty) min_dirty = r;
        if (r > max_dirty) max_dirty = r;
        any_dirty = TRUE;
    }

    if (any_dirty) {
        g_FbconFlushCount++;
        g_FbconLastFlushMs = KlogGetBootMs();
#ifndef APEX_HOST_BUILD
        LONG y0 = (LONG)(min_dirty * FBCON_CELL_H);
        LONG h  = (LONG)((max_dirty - min_dirty + 1U) * FBCON_CELL_H);
        VideoPresentRect(0, y0, (LONG)bw, h);
#endif
    }
}

void FbconInitialize(const char *fw_name, const char *fb_name,
                     uint32_t width, uint32_t height, uint32_t mem_mb) {
    if (width == 0U || height == 0U) {
        g_FbconActive = FALSE;
        return;
    }
    if (width > 1280U) width = 1280U;
    g_FbconWidth  = width;
    g_FbconHeight = height;
    g_FbconCols   = width / FBCON_CELL_W;
    g_FbconRows   = height / FBCON_CELL_H;
    if (g_FbconCols > FBCON_MAX_COLS) g_FbconCols = FBCON_MAX_COLS;
    if (g_FbconRows > FBCON_MAX_ROWS) g_FbconRows = FBCON_MAX_ROWS;
    if (g_FbconRows <= FBCON_HEADER_ROWS) {
        g_FbconActive = FALSE;
        return;
    }

    g_FbconCursorRow       = FBCON_HEADER_ROWS;
    g_FbconCursorCol       = 0U;
    g_FbconRecordsRendered = 0U;
    g_FbconScrollCount     = 0U;
    g_FbconFlushCount      = 0U;
    g_FbconLastFlushMs     = 0U;

    for (uint32_t r = 0U; r < g_FbconRows; ++r) {
        fbcon_clear_row(r, (r < FBCON_HEADER_ROWS) ? FBCON_BG_HEADER : FBCON_BG_DEFAULT);
    }

    /* Pinned 2-row telemetry header */
    uint32_t c0 = 1U;
    fbcon_put_str_at(0U, &c0, "PARAGON OS v" APEX_VERSION_STRING " — VERBOSE BOOT (/SOS)",
                     FBCON_FG_HEADER, FBCON_BG_HEADER);

    uint32_t c1 = 1U;
    fbcon_put_str_at(1U, &c1, "Firmware: ", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, (fw_name && fw_name[0]) ? fw_name : "BIOS", FBCON_FG_INFO, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, " | Video: ", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, (fb_name && fb_name[0]) ? fb_name : "LFB", FBCON_FG_INFO, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, " ", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);
    fbcon_put_u64_at(1U, &c1, (uint64_t)width, FBCON_FG_HEADER, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, "x", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);
    fbcon_put_u64_at(1U, &c1, (uint64_t)height, FBCON_FG_HEADER, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, "x32 | RAM: ", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);
    fbcon_put_u64_at(1U, &c1, (uint64_t)(mem_mb ? mem_mb : 256U), FBCON_FG_HEADER, FBCON_BG_HEADER);
    fbcon_put_str_at(1U, &c1, " MiB", FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);

    g_FbconActive = TRUE;
    FbconFlush();
}

void FbconDeactivate(void) {
    g_FbconActive = FALSE;
}

BOOLEAN FbconIsActive(void) {
    return g_FbconActive;
}

static void fbcon_level_badge(uint8_t lvl, const char **out_text, uint32_t *out_fg) {
    switch (lvl) {
        case APEX_KLOG_LVL_OK:
            *out_text = "[ OK ] ";
            *out_fg   = FBCON_FG_OK;
            break;
        case APEX_KLOG_LVL_WARN:
            *out_text = "[WARN] ";
            *out_fg   = FBCON_FG_WARN;
            break;
        case APEX_KLOG_LVL_ERROR:
        case APEX_KLOG_LVL_FATAL:
            *out_text = "[FAIL] ";
            *out_fg   = FBCON_FG_FAIL;
            break;
        default:
            *out_text = "[INFO] ";
            *out_fg   = FBCON_FG_INFO;
            break;
    }
}

void FbconAppendRecord(const APEX_KLOG_RECORD *rec) {
    if (!g_FbconActive || !rec) return;

    const char *badge = "[INFO] ";
    uint32_t badge_fg = FBCON_FG_INFO;
    fbcon_level_badge(rec->level, &badge, &badge_fg);

    uint32_t col = 0U;
    fbcon_clear_row(g_FbconCursorRow, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, badge, badge_fg, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, "[", FBCON_FG_TIME, FBCON_BG_DEFAULT);
    fbcon_put_u64_at(g_FbconCursorRow, &col, (uint64_t)rec->boot_ms, FBCON_FG_TIME, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, "ms] ", FBCON_FG_TIME, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, "[", FBCON_FG_TAG, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, rec->tag, FBCON_FG_TAG, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, "] ", FBCON_FG_TAG, FBCON_BG_DEFAULT);
    fbcon_put_str_at(g_FbconCursorRow, &col, rec->text, FBCON_FG_TEXT, FBCON_BG_DEFAULT);

    g_FbconRecordsRendered++;
    fbcon_advance_line();

    /* Flush on newline or >= 16 ms interval */
    uint32_t now_ms = KlogGetBootMs();
    if (now_ms == 0U || (now_ms - g_FbconLastFlushMs) >= 16U || g_FbconRecordsRendered <= 8U) {
        FbconFlush();
    }
}

void FbconReplayFromKlog(void) {
    if (!g_FbconActive) return;
    uint64_t cursor = 0ULL;
    uint64_t next_seq = 0ULL;
    uint64_t dropped = 0ULL;
    APEX_KLOG_RECORD batch[16];
    for (;;) {
        uint32_t cnt = 0U;
        if (!NT_SUCCESS(KlogQueryRecords(cursor, batch, 16U, &next_seq, &dropped, &cnt)) || cnt == 0U) {
            break;
        }
        for (uint32_t i = 0U; i < cnt; ++i) {
            FbconAppendRecord(&batch[i]);
        }
        cursor = next_seq;
        if (cnt < 16U) break;
    }
    FbconFlush();
}

void FbconGetStats(FBCON_STATS *out_stats) {
    if (!out_stats) return;
    out_stats->Active          = g_FbconActive;
    out_stats->Width           = g_FbconWidth;
    out_stats->Height          = g_FbconHeight;
    out_stats->Cols            = g_FbconCols;
    out_stats->Rows            = g_FbconRows;
    out_stats->RecordsRendered = g_FbconRecordsRendered;
    out_stats->ScrollCount     = g_FbconScrollCount;
    out_stats->FlushCount      = g_FbconFlushCount;
    out_stats->VramReadbacks   = 0U;
}

/* M72: Strictly lock-free, read-only klog tail dump onto framebuffer (Ctrl+Alt+F12).
 * Zero heap allocation, zero win32k.sys locks. */
static APEX_KLOG_RECORD g_FbconHangDumpBuf[40];

uint32_t FbconHangDumpLastKlog(uint32_t max_lines) {
    if (g_FbconWidth == 0U || g_FbconHeight == 0U || g_FbconRows <= FBCON_HEADER_ROWS) {
        return 0U;
    }
    if (max_lines == 0U || max_lines > 40U) {
        max_lines = 40U;
    }
    uint64_t latest = KlogGetLatestSeq();
    uint64_t start_seq = (latest > (uint64_t)max_lines) ? (latest - (uint64_t)max_lines) : 0ULL;
    uint64_t next_seq = 0ULL;
    uint64_t dropped = 0ULL;
    uint32_t cnt = 0U;
    if (!NT_SUCCESS(KlogQueryRecords(start_seq, g_FbconHangDumpBuf, max_lines,
                                     &next_seq, &dropped, &cnt))) {
        return 0U;
    }

    BOOLEAN prev_active = g_FbconActive;
    g_FbconActive = TRUE;
    fbcon_clear_row(0U, 0xFF7F1D1DU);
    uint32_t c0 = 0U;
    fbcon_put_str_at(0U, &c0, "PARAGON OS - LOCK-FREE KLOG HANG DUMP (Ctrl+Alt+F12) | LINES=",
                     FBCON_FG_HEADER, 0xFF7F1D1DU);
    fbcon_put_u64_at(0U, &c0, (uint64_t)cnt, FBCON_FG_HEADER, 0xFF7F1D1DU);
    fbcon_clear_row(1U, FBCON_BG_HEADER);
    uint32_t c1 = 0U;
    fbcon_put_str_at(1U, &c1, "Read-only static .bss klog64 tail | zero win32k locks | zero heap",
                     FBCON_FG_HEADER_SUB, FBCON_BG_HEADER);

    g_FbconCursorRow = FBCON_HEADER_ROWS;
    g_FbconCursorCol = 0U;
    for (uint32_t r = FBCON_HEADER_ROWS; r < g_FbconRows; ++r) {
        fbcon_clear_row(r, FBCON_BG_DEFAULT);
    }
    for (uint32_t i = 0U; i < cnt; ++i) {
        FbconAppendRecord(&g_FbconHangDumpBuf[i]);
    }
    FbconFlush();
    g_FbconActive = prev_active;
    return cnt;
}
