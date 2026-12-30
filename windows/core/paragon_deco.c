/* ============================================================================
 * Paragon OS Milestone 69 — Ring 0 paragon-deco, 32-bpp ARGB HCURSOR &
 * Shell_NotifyIcon System-Tray Registry (Clean MIT C11)
 *
 * Strict Kernel Invariants:
 *   - Zero SVG/XML parsing in Ring 0 (Ring 3 bakes atlas -> Ring 0 blits)
 *   - Pure integer / fixed-point alpha blending (zero FP/SSE instructions)
 *   - Dedicated 4-byte ASCII pool tags: 'Pd69' (deco), 'Cr69' (cursor), 'Tr69' (tray)
 *   - Zero-leak per-process cleanup hooked into User67CleanupProcess()
 * ============================================================================ */

#include "apex_m69.h"
#include "apex_m74_swar.h"

#ifdef APEX_HOST_BUILD
#include <stdlib.h>
static void *m69_alloc(SIZE_T sz, uint32_t tag) {
    (void)tag;
    return calloc(1U, sz);
}
static void m69_free(void *ptr, uint32_t tag) {
    (void)tag;
    free(ptr);
}
#else
#include "apex_ke.h"
static void *m69_alloc(SIZE_T sz, uint32_t tag) {
    return ExAllocatePoolWithTag(sz, tag);
}
static void m69_free(void *ptr, uint32_t tag) {
    if (ptr) ExFreePoolWithTag(ptr, tag);
}
#endif

/* ============================================================================
 * Internal Freestanding Helpers (Zero libc / Zero FP/SSE)
 * ============================================================================ */
static void m69_zero(void *dst, SIZE_T n) {
    uint8_t *p = (uint8_t *)dst;
    for (SIZE_T i = 0U; i < n; ++i) p[i] = 0U;
}

static void m69_copy(void *dst, const void *src, SIZE_T n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (SIZE_T i = 0U; i < n; ++i) d[i] = s[i];
}

static void m69_strlcpy(char *dst, const char *src, SIZE_T cap) {
    if (!dst || cap == 0U) return;
    SIZE_T i = 0U;
    if (src) {
        while (src[i] != '\0' && i + 1U < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

/* Pure integer premultiplied ARGB over-blend: dst = src + dst * (255 - src_a) / 255 */
static inline uint32_t m69_blend_premul_over(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFFU;
    if (sa == 0U) return dst;
    if (sa == 255U) return 0xFF000000U | (src & 0x00FFFFFFU);

    uint32_t inv_a = 255U - sa;
    uint32_t sr = (src >> 16) & 0xFFU;
    uint32_t sg = (src >> 8)  & 0xFFU;
    uint32_t sb =  src        & 0xFFU;

    uint32_t dr = (dst >> 16) & 0xFFU;
    uint32_t dg = (dst >> 8)  & 0xFFU;
    uint32_t db =  dst        & 0xFFU;

    uint32_t tr = dr * inv_a + 128U;
    uint32_t tg = dg * inv_a + 128U;
    uint32_t tb = db * inv_a + 128U;

    uint32_t rr = sr + ((tr + (tr >> 8)) >> 8);
    uint32_t rg = sg + ((tg + (tg >> 8)) >> 8);
    uint32_t rb = sb + ((tb + (tb >> 8)) >> 8);

    if (rr > 255U) rr = 255U;
    if (rg > 255U) rg = 255U;
    if (rb > 255U) rb = 255U;
    return 0xFF000000U | (rr << 16) | (rg << 8) | rb;
}

/* Linear integer RGB channel interpolation across horizontal span [0..span-1] */
static inline uint32_t m69_lerp_rgb(uint32_t c0, uint32_t c1, uint32_t i, uint32_t span) {
    if (c0 == c1 || span <= 1U) return 0xFF000000U | (c0 & 0x00FFFFFFU);
    uint32_t denom = span - 1U;
    uint32_t r0 = (c0 >> 16) & 0xFFU, g0 = (c0 >> 8) & 0xFFU, b0 = c0 & 0xFFU;
    uint32_t r1 = (c1 >> 16) & 0xFFU, g1 = (c1 >> 8) & 0xFFU, b1 = c1 & 0xFFU;
    int32_t  rr = (int32_t)r0 + (((int32_t)r1 - (int32_t)r0) * (int32_t)i) / (int32_t)denom;
    int32_t  rg = (int32_t)g0 + (((int32_t)g1 - (int32_t)g0) * (int32_t)i) / (int32_t)denom;
    int32_t  rb = (int32_t)b0 + (((int32_t)b1 - (int32_t)b0) * (int32_t)i) / (int32_t)denom;
    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
    if (rg < 0) rg = 0; else if (rg > 255) rg = 255;
    if (rb < 0) rb = 0; else if (rb > 255) rb = 255;
    return 0xFF000000U | ((uint32_t)rr << 16) | ((uint32_t)rg << 8) | (uint32_t)rb;
}

/* ============================================================================
 * Global M69 State
 * ============================================================================ */
typedef struct _M69_CURSOR_SLOT {
    BOOLEAN   InUse;
    uint32_t  OwnerPid;
    uint64_t  Handle;
    uint32_t  Width;
    uint32_t  Height;
    uint32_t  HotspotX;
    uint32_t  HotspotY;
    uint32_t  DelayMs;
    uint32_t  Bytes;
    uint32_t *Pixels; /* Allocated with M69_POOL_TAG_CURSOR ('Cr69') */
} M69_CURSOR_SLOT;

typedef struct _M69_TRAY_SLOT {
    BOOLEAN  InUse;
    uint32_t OwnerPid;
    uint64_t Hwnd;
    uint32_t UID;
    uint32_t CallbackMessage;
    uint64_t HIcon;
    char    *Tip; /* Allocated with M69_POOL_TAG_TRAY ('Tr69'), 128 bytes */
} M69_TRAY_SLOT;

static M69_DECO_METRICS g_DecoMetrics;
static BOOLEAN          g_DecoAtlasLoaded   = FALSE;
static uint32_t        *g_DecoAtlasPixels   = NULL; /* 'Pd69' */
static uint32_t         g_DecoAtlasBytes    = 0U;
static uint32_t         g_DecoAtlasAllocs   = 0U;
static uint32_t         g_DecoPaintsTotal   = 0U;

static M69_CURSOR_SLOT  g_Cursors[M69_CURSOR_MAX_HANDLES];
static uint64_t         g_NextCursorSeq     = 1ULL;
static uint64_t         g_ActiveCursorH     = 0ULL;
static uint32_t         g_CursorBytesLive   = 0U;
static uint32_t         g_CursorComposites  = 0U;

static M69_TRAY_SLOT    g_TrayIcons[M69_TRAY_MAX_ICONS];
static uint32_t         g_TrayBytesLive     = 0U;
static uint64_t         g_TraySubs[M69_TRAY_MAX_SUBSCRIBERS];
static M69_TRAY_EVENT   g_TrayQueue[M69_TRAY_EVENT_QUEUE_CAP];
static uint32_t         g_TrayQHead         = 0U;
static uint32_t         g_TrayQTail         = 0U;
static uint32_t         g_TrayQCount        = 0U;
static uint32_t         g_TrayEventsTotal   = 0U;
static uint32_t         g_TrayAutoReclaimed = 0U;

static void m69_set_default_metrics(void) {
    m69_zero(&g_DecoMetrics, sizeof(g_DecoMetrics));
    g_DecoMetrics.Magic                = M69_DECO_MAGIC;
    g_DecoMetrics.Version              = M69_DECO_VERSION;
    m69_strlcpy(g_DecoMetrics.Name, "Paragon Default", sizeof(g_DecoMetrics.Name));
    g_DecoMetrics.BorderLeft           = 2U;
    g_DecoMetrics.BorderRight          = 2U;
    g_DecoMetrics.BorderBottom         = 2U;
    g_DecoMetrics.TitlebarHeight       = 26U;
    g_DecoMetrics.CornerRadius         = 0U;
    g_DecoMetrics.ButtonWidth          = 20U;
    g_DecoMetrics.ButtonHeight         = 18U;
    g_DecoMetrics.ButtonSpacing        = 3U;
    g_DecoMetrics.ButtonOrder[0]       = M69_BTN_MINIMIZE;
    g_DecoMetrics.ButtonOrder[1]       = M69_BTN_MAXIMIZE;
    g_DecoMetrics.ButtonOrder[2]       = M69_BTN_CLOSE;
    g_DecoMetrics.ButtonOrder[3]       = M69_BTN_NONE;
    g_DecoMetrics.ActiveTitleBg        = 0xFF1E3A5FU;
    g_DecoMetrics.ActiveTitleBgRight   = 0xFF2B5284U;
    g_DecoMetrics.ActiveTitleFg        = 0xFFFFFFFFU;
    g_DecoMetrics.ActiveBorderColor    = 0xFF3DAEE9U;
    g_DecoMetrics.InactiveTitleBg      = 0xFF3A3F47U;
    g_DecoMetrics.InactiveTitleBgRight = 0xFF2D3138U;
    g_DecoMetrics.InactiveTitleFg      = 0xFFB0B8C0U;
    g_DecoMetrics.InactiveBorderColor  = 0xFF555B65U;
    g_DecoMetrics.ButtonNormalBg       = 0xFF34495EU;
    g_DecoMetrics.ButtonHoverBg        = 0xFF3DAEE9U;
    g_DecoMetrics.ButtonPressedBg      = 0xFF2980B9U;
    g_DecoMetrics.CloseHoverBg         = 0xFFDA4453U;
    g_DecoMetrics.ClosePressedBg       = 0xFFB0303EU;
    g_DecoMetrics.ButtonGlyphColor     = 0xFFFFFFFFU;
}

void M69Initialize(void) {
    M69Shutdown();
    m69_set_default_metrics();
    g_NextCursorSeq     = 1ULL;
    g_ActiveCursorH     = 0ULL;
    g_DecoAtlasAllocs   = 0U;
    g_DecoPaintsTotal   = 0U;
    g_CursorComposites  = 0U;
    g_TrayEventsTotal   = 0U;
    g_TrayAutoReclaimed = 0U;
}

void M69Shutdown(void) {
    ParagonDecoResetDefault();
    for (uint32_t i = 0U; i < M69_CURSOR_MAX_HANDLES; ++i) {
        if (g_Cursors[i].InUse) {
            if (g_Cursors[i].Pixels) {
                m69_free(g_Cursors[i].Pixels, M69_POOL_TAG_CURSOR);
                if (g_CursorBytesLive >= g_Cursors[i].Bytes) {
                    g_CursorBytesLive -= g_Cursors[i].Bytes;
                } else {
                    g_CursorBytesLive = 0U;
                }
            }
            m69_zero(&g_Cursors[i], sizeof(g_Cursors[i]));
        }
    }
    g_ActiveCursorH = 0ULL;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS; ++i) {
        if (g_TrayIcons[i].InUse) {
            if (g_TrayIcons[i].Tip) {
                m69_free(g_TrayIcons[i].Tip, M69_POOL_TAG_TRAY);
                if (g_TrayBytesLive >= 128U) g_TrayBytesLive -= 128U;
                else g_TrayBytesLive = 0U;
            }
            m69_zero(&g_TrayIcons[i], sizeof(g_TrayIcons[i]));
        }
    }
    for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) g_TraySubs[i] = 0ULL;
    g_TrayQHead = g_TrayQTail = g_TrayQCount = 0U;
}

void M69GetStats(M69_SUBSYS_STATS *out_stats) {
    if (!out_stats) return;
    m69_zero(out_stats, sizeof(*out_stats));
    out_stats->DecoAtlasLoaded       = g_DecoAtlasLoaded ? 1U : 0U;
    out_stats->DecoAtlasAllocs       = g_DecoAtlasAllocs;
    out_stats->DecoAtlasBytesLive    = g_DecoAtlasBytes;
    out_stats->DecoPaintsTotal       = g_DecoPaintsTotal;
    for (uint32_t i = 0U; i < M69_CURSOR_MAX_HANDLES; ++i) {
        if (g_Cursors[i].InUse) out_stats->ActiveCursors++;
    }
    out_stats->CursorBytesLive       = g_CursorBytesLive;
    out_stats->CursorCompositesTotal = g_CursorComposites;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS; ++i) {
        if (g_TrayIcons[i].InUse) out_stats->ActiveTrayIcons++;
    }
    out_stats->TrayBytesLive         = g_TrayBytesLive;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) {
        if (g_TraySubs[i] != 0ULL) out_stats->TraySubscribers++;
    }
    out_stats->TrayEventsDelivered   = g_TrayEventsTotal;
    out_stats->TrayAutoReclaimed     = g_TrayAutoReclaimed;
}

uint32_t M69CleanupProcess(uint32_t pid) {
    if (pid == 0U) return 0U;
    return M69CursorCleanupProcess(pid) + M69TrayCleanupProcess(pid);
}

/* ============================================================================
 * 1. paragon-deco Validation, Atlas Ownership & Non-Client Renderer ('Pd69')
 * ============================================================================ */
NTSTATUS ParagonDecoValidateMetrics(const M69_DECO_METRICS *m) {
    if (!m) return STATUS_INVALID_PARAMETER;
    if (m->Magic != M69_DECO_MAGIC || m->Version != M69_DECO_VERSION) {
        return STATUS_INVALID_PARAMETER;
    }
    if (m->TitlebarHeight < M69_DECO_MIN_TITLEBAR_H || m->TitlebarHeight > M69_DECO_MAX_TITLEBAR_H) {
        return STATUS_INVALID_PARAMETER;
    }
    if (m->BorderLeft > M69_DECO_MAX_BORDER_W ||
        m->BorderRight > M69_DECO_MAX_BORDER_W ||
        m->BorderBottom > M69_DECO_MAX_BORDER_W) {
        return STATUS_INVALID_PARAMETER;
    }
    if (m->CornerRadius > M69_DECO_MAX_CORNER_R || m->CornerRadius > (m->TitlebarHeight / 2U)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (m->ButtonWidth < 8U || m->ButtonWidth > M69_DECO_MAX_BTN_W ||
        m->ButtonHeight < 8U || m->ButtonHeight > M69_DECO_MAX_BTN_H ||
        m->ButtonHeight > m->TitlebarHeight ||
        m->ButtonSpacing > 16U) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((m->Flags & M69_DECO_FLAG_HAS_ATLAS) != 0U || m->AtlasPixelBytes != 0U ||
        m->AtlasWidth != 0U || m->AtlasHeight != 0U) {
        if (m->AtlasWidth == 0U || m->AtlasHeight == 0U ||
            m->AtlasWidth > M69_DECO_MAX_ATLAS_W || m->AtlasHeight > M69_DECO_MAX_ATLAS_H) {
            return STATUS_INVALID_PARAMETER;
        }
        /* Overflow-safe byte size check */
        uint64_t expected = (uint64_t)m->AtlasWidth * (uint64_t)m->AtlasHeight * 4ULL;
        if (expected > (uint64_t)M69_DECO_MAX_ATLAS_BYTES ||
            (uint64_t)m->AtlasPixelBytes != expected) {
            return STATUS_INVALID_PARAMETER;
        }
        if (m->AtlasWidth < m->ButtonWidth * 3U || m->AtlasHeight < m->ButtonHeight * 3U) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

void ParagonDecoResetDefault(void) {
    if (g_DecoAtlasPixels) {
        m69_free(g_DecoAtlasPixels, M69_POOL_TAG_DECO);
        g_DecoAtlasPixels = NULL;
    }
    g_DecoAtlasBytes  = 0U;
    g_DecoAtlasLoaded = FALSE;
    m69_set_default_metrics();
}

NTSTATUS ParagonDecoSetAtlas(const M69_DECO_METRICS *m, const uint32_t *atlas_pixels, uint32_t pixel_bytes) {
    NTSTATUS vst = ParagonDecoValidateMetrics(m);
    if (!NT_SUCCESS(vst)) return vst;

    uint32_t *new_buf = NULL;
    uint32_t  new_bytes = 0U;
    if ((m->Flags & M69_DECO_FLAG_HAS_ATLAS) != 0U) {
        if (!atlas_pixels || pixel_bytes != m->AtlasPixelBytes) {
            return STATUS_INVALID_PARAMETER;
        }
        new_buf = (uint32_t *)m69_alloc((SIZE_T)pixel_bytes, M69_POOL_TAG_DECO);
        if (!new_buf) return STATUS_INSUFFICIENT_RESOURCES;
        m69_copy(new_buf, atlas_pixels, (SIZE_T)pixel_bytes);
        new_bytes = pixel_bytes;
        g_DecoAtlasAllocs++;
    }

    if (g_DecoAtlasPixels) {
        m69_free(g_DecoAtlasPixels, M69_POOL_TAG_DECO);
        g_DecoAtlasPixels = NULL;
    }
    g_DecoAtlasPixels = new_buf;
    g_DecoAtlasBytes  = new_bytes;
    g_DecoMetrics     = *m;
    g_DecoMetrics.Name[sizeof(g_DecoMetrics.Name) - 1U] = '\0';
    g_DecoAtlasLoaded = TRUE;
    return STATUS_SUCCESS;
}

void ParagonDecoGetMetrics(M69_DECO_METRICS *out_metrics) {
    if (!out_metrics) return;
    *out_metrics = g_DecoMetrics;
}

BOOLEAN ParagonDecoHasAtlas(void) {
    return g_DecoAtlasLoaded;
}

/* Compute exact right-aligned caption button rectangle for slot index 0..2 */
static BOOLEAN m69_calc_btn_rect(int32_t wx, int32_t wy, int32_t ww,
                                 uint32_t slot_idx,
                                 int32_t *out_x, int32_t *out_y,
                                 int32_t *out_w, int32_t *out_h,
                                 uint32_t *out_btn_id) {
    uint32_t total = 0U;
    for (uint32_t i = 0U; i < 3U; ++i) {
        if (g_DecoMetrics.ButtonOrder[i] != M69_BTN_NONE) total++;
    }
    if (slot_idx >= total) return FALSE;
    uint32_t bid = g_DecoMetrics.ButtonOrder[slot_idx];
    if (bid == M69_BTN_NONE) return FALSE;

    int32_t bw = (int32_t)g_DecoMetrics.ButtonWidth;
    int32_t bh = (int32_t)g_DecoMetrics.ButtonHeight;
    int32_t sp = (int32_t)g_DecoMetrics.ButtonSpacing;
    int32_t br = (int32_t)g_DecoMetrics.BorderRight;
    int32_t th = (int32_t)g_DecoMetrics.TitlebarHeight;

    int32_t from_right = (int32_t)(total - 1U - slot_idx);
    int32_t bx = wx + ww - br - sp - (from_right + 1) * bw - from_right * sp;
    int32_t by = wy + (th - bh) / 2;

    if (out_x) *out_x = bx;
    if (out_y) *out_y = by;
    if (out_w) *out_w = bw;
    if (out_h) *out_h = bh;
    if (out_btn_id) *out_btn_id = bid;
    return TRUE;
}

int32_t ParagonDecoHitTest(int32_t wx, int32_t wy, int32_t ww, int32_t wh,
                           int32_t px, int32_t py) {
    if (ww <= 0 || wh <= 0) return M69_HTNOWHERE;
    if (px < wx || py < wy || px >= wx + ww || py >= wy + wh) {
        return M69_HTNOWHERE;
    }

    int32_t th = (int32_t)g_DecoMetrics.TitlebarHeight;
    int32_t bl = (int32_t)g_DecoMetrics.BorderLeft;
    int32_t br = (int32_t)g_DecoMetrics.BorderRight;
    int32_t bb = (int32_t)g_DecoMetrics.BorderBottom;

    /* 1. Caption buttons take priority inside titlebar */
    if (py < wy + th) {
        for (uint32_t s = 0U; s < 3U; ++s) {
            int32_t bx, by, bw, bh;
            uint32_t bid;
            if (!m69_calc_btn_rect(wx, wy, ww, s, &bx, &by, &bw, &bh, &bid)) continue;
            if (px >= bx && px < bx + bw && py >= by && py < by + bh) {
                if (bid == M69_BTN_CLOSE)    return M69_HTCLOSE;
                if (bid == M69_BTN_MAXIMIZE) return M69_HTMAXBUTTON;
                if (bid == M69_BTN_MINIMIZE) return M69_HTMINBUTTON;
            }
        }
        return M69_HTCAPTION;
    }

    /* 2. Resize borders */
    if (px < wx + bl) return M69_HTLEFT;
    if (px >= wx + ww - br) return M69_HTRIGHT;
    if (py >= wy + wh - bb) return M69_HTBOTTOM;
    return M69_HTCLIENT;
}

static void m69_put_px(uint32_t *dst, int32_t dw, int32_t dh, int32_t x, int32_t y, uint32_t c) {
    if (x < 0 || y < 0 || x >= dw || y >= dh) return;
    dst[(SIZE_T)y * (SIZE_T)dw + (SIZE_T)x] = c;
}

static void m69_fill_rect(uint32_t *dst, int32_t dw, int32_t dh,
                          int32_t x, int32_t y, int32_t w, int32_t h, uint32_t c) {
    if (w <= 0 || h <= 0) return;
    int32_t x0 = (x < 0) ? 0 : x;
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t x1 = (x + w > dw) ? dw : (x + w);
    int32_t y1 = (y + h > dh) ? dh : (y + h);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t *row = dst + (SIZE_T)py * (SIZE_T)dw;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = c;
        }
    }
}

void ParagonDecoPaintFrameToBuffer(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                   int32_t wx, int32_t wy, int32_t ww, int32_t wh,
                                   BOOLEAN active, uint32_t hover_btn, uint32_t pressed_btn,
                                   const char *title) {
    (void)title;
    if (!dst || dst_w <= 0 || dst_h <= 0 || ww <= 0 || wh <= 0) return;

    int32_t th = (int32_t)g_DecoMetrics.TitlebarHeight;
    int32_t bl = (int32_t)g_DecoMetrics.BorderLeft;
    int32_t br = (int32_t)g_DecoMetrics.BorderRight;
    int32_t bb = (int32_t)g_DecoMetrics.BorderBottom;
    int32_t cr = (int32_t)g_DecoMetrics.CornerRadius;

    uint32_t tb_l = active ? g_DecoMetrics.ActiveTitleBg      : g_DecoMetrics.InactiveTitleBg;
    uint32_t tb_r = active ? g_DecoMetrics.ActiveTitleBgRight : g_DecoMetrics.InactiveTitleBgRight;
    uint32_t bdr  = active ? g_DecoMetrics.ActiveBorderColor  : g_DecoMetrics.InactiveBorderColor;

    /* 1. Titlebar with optional integer top-corner radius mask */
    int32_t r2 = cr * cr;
    for (int32_t dy = 0; dy < th && dy < wh; ++dy) {
        int32_t py = wy + dy;
        if (py < 0 || py >= dst_h) continue;
        for (int32_t dx = 0; dx < ww; ++dx) {
            int32_t px = wx + dx;
            if (px < 0 || px >= dst_w) continue;
            if (cr > 0 && dy < cr) {
                if (dx < cr) {
                    int32_t ox = cr - 1 - dx;
                    int32_t oy = cr - 1 - dy;
                    if (ox * ox + oy * oy > r2) continue;
                } else if (dx >= ww - cr) {
                    int32_t ox = dx - (ww - cr);
                    int32_t oy = cr - 1 - dy;
                    if (ox * ox + oy * oy > r2) continue;
                }
            }
            uint32_t c = m69_lerp_rgb(tb_l, tb_r, (uint32_t)dx, (uint32_t)ww);
            /* 1px top accent/border edge */
            if (dy == 0 || dx == 0 || dx == ww - 1) c = bdr;
            dst[(SIZE_T)py * (SIZE_T)dst_w + (SIZE_T)px] = c;
        }
    }

    /* 2. Left, Right, and Bottom Resize Borders */
    if (wh > th) {
        m69_fill_rect(dst, dst_w, dst_h, wx, wy + th, bl, wh - th, bdr);
        m69_fill_rect(dst, dst_w, dst_h, wx + ww - br, wy + th, br, wh - th, bdr);
        m69_fill_rect(dst, dst_w, dst_h, wx, wy + wh - bb, ww, bb, bdr);
    }

    /* Classic NT 3D bevel highlight if requested */
    if ((g_DecoMetrics.Flags & M69_DECO_FLAG_BEVELED_NT) != 0U && ww >= 4 && wh >= 4) {
        m69_fill_rect(dst, dst_w, dst_h, wx, wy, ww, 1, 0xFFFFFFFFU);
        m69_fill_rect(dst, dst_w, dst_h, wx, wy, 1, wh, 0xFFFFFFFFU);
        m69_fill_rect(dst, dst_w, dst_h, wx, wy + wh - 1, ww, 1, 0xFF404040U);
        m69_fill_rect(dst, dst_w, dst_h, wx + ww - 1, wy, 1, wh, 0xFF404040U);
    }

    /* 3. Caption Buttons (from baked premultiplied ARGB atlas if loaded, else fallback) */
    for (uint32_t s = 0U; s < 3U; ++s) {
        int32_t bx, by, bw, bh;
        uint32_t bid;
        if (!m69_calc_btn_rect(wx, wy, ww, s, &bx, &by, &bw, &bh, &bid)) continue;
        uint32_t state = M69_BTN_STATE_NORMAL;
        if (pressed_btn == bid) state = M69_BTN_STATE_PRESSED;
        else if (hover_btn == bid) state = M69_BTN_STATE_HOVER;

        if (g_DecoAtlasPixels && g_DecoMetrics.AtlasWidth >= g_DecoMetrics.ButtonWidth * 3U &&
            g_DecoMetrics.AtlasHeight >= g_DecoMetrics.ButtonHeight * 3U) {
            uint32_t col = (bid == M69_BTN_MINIMIZE) ? 0U : ((bid == M69_BTN_MAXIMIZE) ? 1U : 2U);
            uint32_t sx0 = col * g_DecoMetrics.ButtonWidth;
            uint32_t sy0 = state * g_DecoMetrics.ButtonHeight;
            uint32_t aw  = g_DecoMetrics.AtlasWidth;
            for (int32_t dy = 0; dy < bh; ++dy) {
                int32_t py = by + dy;
                if (py < 0 || py >= dst_h) continue;
                int32_t dx0 = (bx < 0) ? -bx : 0;
                int32_t dx1 = (bx + bw > dst_w) ? (dst_w - bx) : bw;
                if (dx0 < dx1) {
                    uint32_t *dspan = dst + (SIZE_T)py * (SIZE_T)dst_w + (SIZE_T)(bx + dx0);
                    const uint32_t *sspan = g_DecoAtlasPixels +
                                            (SIZE_T)(sy0 + (uint32_t)dy) * (SIZE_T)aw +
                                            (SIZE_T)(sx0 + (uint32_t)dx0);
                    M74SwarBlendPremulOverSpan(dspan, sspan, (uint32_t)(dx1 - dx0));
                }
            }
        } else {
            uint32_t bg = g_DecoMetrics.ButtonNormalBg;
            if (state == M69_BTN_STATE_HOVER) {
                bg = (bid == M69_BTN_CLOSE) ? g_DecoMetrics.CloseHoverBg : g_DecoMetrics.ButtonHoverBg;
            } else if (state == M69_BTN_STATE_PRESSED) {
                bg = (bid == M69_BTN_CLOSE) ? g_DecoMetrics.ClosePressedBg : g_DecoMetrics.ButtonPressedBg;
            }
            m69_fill_rect(dst, dst_w, dst_h, bx, by, bw, bh, bg);
            m69_put_px(dst, dst_w, dst_h, bx + bw / 2, by + bh / 2, g_DecoMetrics.ButtonGlyphColor);
        }
    }

    g_DecoPaintsTotal++;
}

/* ============================================================================
 * 2. 32-bpp Premultiplied ARGB HCURSOR Engine ('Cr69')
 * ============================================================================ */
static M69_CURSOR_SLOT *m69_find_cursor(uint64_t handle) {
    if (handle == 0ULL) return NULL;
    for (uint32_t i = 0U; i < M69_CURSOR_MAX_HANDLES; ++i) {
        if (g_Cursors[i].InUse && g_Cursors[i].Handle == handle) {
            return &g_Cursors[i];
        }
    }
    return NULL;
}

NTSTATUS M69CursorCreate(uint32_t pid, uint32_t w, uint32_t h,
                         uint32_t hx, uint32_t hy, uint32_t delay_ms,
                         const uint32_t *argb_pixels, uint64_t *out_handle) {
    if (!argb_pixels || !out_handle || w == 0U || h == 0U ||
        w > M69_CURSOR_MAX_DIM || h > M69_CURSOR_MAX_DIM ||
        hx >= w || hy >= h) {
        return STATUS_INVALID_PARAMETER;
    }
    int32_t free_idx = -1;
    for (uint32_t i = 0U; i < M69_CURSOR_MAX_HANDLES; ++i) {
        if (!g_Cursors[i].InUse) { free_idx = (int32_t)i; break; }
    }
    if (free_idx < 0) return STATUS_INSUFFICIENT_RESOURCES;

    uint32_t bytes = w * h * 4U;
    uint32_t *pix = (uint32_t *)m69_alloc((SIZE_T)bytes, M69_POOL_TAG_CURSOR);
    if (!pix) return STATUS_INSUFFICIENT_RESOURCES;
    m69_copy(pix, argb_pixels, (SIZE_T)bytes);

    M69_CURSOR_SLOT *s = &g_Cursors[free_idx];
    s->InUse    = TRUE;
    s->OwnerPid = pid ? pid : 1U;
    s->Handle   = M69_CURSOR_HANDLE_BASE | (g_NextCursorSeq++);
    s->Width    = w;
    s->Height   = h;
    s->HotspotX = hx;
    s->HotspotY = hy;
    s->DelayMs  = delay_ms;
    s->Bytes    = bytes;
    s->Pixels   = pix;
    g_CursorBytesLive += bytes;
    *out_handle = s->Handle;
    return STATUS_SUCCESS;
}

NTSTATUS M69CursorDestroy(uint32_t pid, uint64_t handle) {
    M69_CURSOR_SLOT *s = m69_find_cursor(handle);
    if (!s) return STATUS_INVALID_HANDLE;
    if (pid != 0U && s->OwnerPid != pid) return STATUS_ACCESS_DENIED;
    if (g_ActiveCursorH == handle) g_ActiveCursorH = 0ULL;
    if (s->Pixels) {
        m69_free(s->Pixels, M69_POOL_TAG_CURSOR);
        if (g_CursorBytesLive >= s->Bytes) g_CursorBytesLive -= s->Bytes;
        else g_CursorBytesLive = 0U;
    }
    m69_zero(s, sizeof(*s));
    return STATUS_SUCCESS;
}

NTSTATUS M69CursorSetActive(uint32_t pid, uint64_t handle) {
    if (handle == 0ULL) {
        g_ActiveCursorH = 0ULL;
        return STATUS_SUCCESS;
    }
    M69_CURSOR_SLOT *s = m69_find_cursor(handle);
    if (!s) return STATUS_INVALID_HANDLE;
    if (pid != 0U && s->OwnerPid != pid) return STATUS_ACCESS_DENIED;
    g_ActiveCursorH = handle;
    return STATUS_SUCCESS;
}

uint64_t M69CursorGetActive(void) {
    return g_ActiveCursorH;
}

NTSTATUS M69CursorQueryInfo(uint64_t handle, M69_CURSOR_INFO *out_info) {
    if (!out_info) return STATUS_INVALID_PARAMETER;
    M69_CURSOR_SLOT *s = m69_find_cursor(handle);
    if (!s) return STATUS_INVALID_HANDLE;
    out_info->Width    = s->Width;
    out_info->Height   = s->Height;
    out_info->HotspotX = s->HotspotX;
    out_info->HotspotY = s->HotspotY;
    out_info->DelayMs  = s->DelayMs;
    out_info->OwnerPid = s->OwnerPid;
    return STATUS_SUCCESS;
}

BOOLEAN M69CursorCompositeToBuffer(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                   int32_t mx, int32_t my,
                                   int32_t *out_x0, int32_t *out_y0,
                                   int32_t *out_w, int32_t *out_h) {
    M69_CURSOR_SLOT *s = m69_find_cursor(g_ActiveCursorH);
    if (!s || !s->Pixels || !dst || dst_w <= 0 || dst_h <= 0) return FALSE;

    int32_t x0 = mx - (int32_t)s->HotspotX;
    int32_t y0 = my - (int32_t)s->HotspotY;
    for (uint32_t r = 0U; r < s->Height; ++r) {
        int32_t py = y0 + (int32_t)r;
        if (py < 0 || py >= dst_h) continue;
        uint32_t *drow = dst + (SIZE_T)py * (SIZE_T)dst_w;
        const uint32_t *srow = s->Pixels + (SIZE_T)r * (SIZE_T)s->Width;
        int32_t c0 = (x0 < 0) ? -x0 : 0;
        int32_t c1 = (x0 + (int32_t)s->Width > dst_w) ? (dst_w - x0) : (int32_t)s->Width;
        if (c0 < c1) {
            M74SwarBlendPremulOverSpan(drow + (SIZE_T)(x0 + c0), srow + (SIZE_T)c0, (uint32_t)(c1 - c0));
        }
    }
    if (out_x0) *out_x0 = x0;
    if (out_y0) *out_y0 = y0;
    if (out_w)  *out_w  = (int32_t)s->Width;
    if (out_h)  *out_h  = (int32_t)s->Height;
    g_CursorComposites++;
    return TRUE;
}

uint32_t M69CursorCleanupProcess(uint32_t pid) {
    if (pid == 0U) return 0U;
    uint32_t cleaned = 0U;
    for (uint32_t i = 0U; i < M69_CURSOR_MAX_HANDLES; ++i) {
        if (g_Cursors[i].InUse && g_Cursors[i].OwnerPid == pid) {
            if (g_ActiveCursorH == g_Cursors[i].Handle) g_ActiveCursorH = 0ULL;
            if (g_Cursors[i].Pixels) {
                m69_free(g_Cursors[i].Pixels, M69_POOL_TAG_CURSOR);
                if (g_CursorBytesLive >= g_Cursors[i].Bytes) g_CursorBytesLive -= g_Cursors[i].Bytes;
                else g_CursorBytesLive = 0U;
            }
            m69_zero(&g_Cursors[i], sizeof(g_Cursors[i]));
            cleaned++;
        }
    }
    return cleaned;
}

/* ============================================================================
 * 3. Shell_NotifyIconA/W System-Tray IPC & Push Subscription ('Tr69')
 * ============================================================================ */
static void m69_tray_push_event(uint32_t evt_type, const M69_TRAY_SLOT *s) {
    BOOLEAN has_sub = FALSE;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) {
        if (g_TraySubs[i] != 0ULL) { has_sub = TRUE; break; }
    }
    if (!has_sub) return;
    if (g_TrayQCount >= M69_TRAY_EVENT_QUEUE_CAP) {
        /* Drop oldest event to stay bounded */
        g_TrayQHead = (g_TrayQHead + 1U) % M69_TRAY_EVENT_QUEUE_CAP;
        g_TrayQCount--;
    }
    M69_TRAY_EVENT *e = &g_TrayQueue[g_TrayQTail];
    m69_zero(e, sizeof(*e));
    e->EventType       = evt_type;
    e->OwnerPid        = s->OwnerPid;
    e->Hwnd            = s->Hwnd;
    e->UID             = s->UID;
    e->CallbackMessage = s->CallbackMessage;
    e->HIcon           = s->HIcon;
    if (s->Tip) m69_strlcpy(e->Tip, s->Tip, sizeof(e->Tip));
    g_TrayQTail = (g_TrayQTail + 1U) % M69_TRAY_EVENT_QUEUE_CAP;
    g_TrayQCount++;
    g_TrayEventsTotal++;
}

static M69_TRAY_SLOT *m69_find_tray(uint64_t hwnd, uint32_t uid) {
    for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS; ++i) {
        if (g_TrayIcons[i].InUse && g_TrayIcons[i].Hwnd == hwnd && g_TrayIcons[i].UID == uid) {
            return &g_TrayIcons[i];
        }
    }
    return NULL;
}

NTSTATUS M69TrayNotify(uint32_t pid, const M69_TRAY_NOTIFY_REQ *req) {
    if (!req || req->Hwnd == 0ULL) return STATUS_INVALID_PARAMETER;
    uint32_t owner = pid ? pid : 1U;

    if (req->Message == M69_NIM_ADD) {
        if (m69_find_tray(req->Hwnd, req->UID) != NULL) {
            return STATUS_INVALID_PARAMETER; /* Duplicate (Hwnd, uID) */
        }
        int32_t free_idx = -1;
        for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS; ++i) {
            if (!g_TrayIcons[i].InUse) { free_idx = (int32_t)i; break; }
        }
        if (free_idx < 0) return STATUS_INSUFFICIENT_RESOURCES;

        char *tip_buf = (char *)m69_alloc(128U, M69_POOL_TAG_TRAY);
        if (!tip_buf) return STATUS_INSUFFICIENT_RESOURCES;
        if ((req->Flags & M69_NIF_TIP) != 0U) {
            m69_strlcpy(tip_buf, req->Tip, 128U);
        }

        M69_TRAY_SLOT *s = &g_TrayIcons[free_idx];
        s->InUse           = TRUE;
        s->OwnerPid        = owner;
        s->Hwnd            = req->Hwnd;
        s->UID             = req->UID;
        s->CallbackMessage = ((req->Flags & M69_NIF_MESSAGE) != 0U) ? req->CallbackMessage : 0U;
        s->HIcon           = ((req->Flags & M69_NIF_ICON) != 0U) ? req->HIcon : 0ULL;
        s->Tip             = tip_buf;
        g_TrayBytesLive   += 128U;
        m69_tray_push_event(M69_TRAY_EVT_ADD, s);
        return STATUS_SUCCESS;
    }

    if (req->Message == M69_NIM_MODIFY) {
        M69_TRAY_SLOT *s = m69_find_tray(req->Hwnd, req->UID);
        if (!s) return STATUS_NOT_FOUND;
        if (pid != 0U && s->OwnerPid != owner) return STATUS_ACCESS_DENIED;
        if ((req->Flags & M69_NIF_MESSAGE) != 0U) s->CallbackMessage = req->CallbackMessage;
        if ((req->Flags & M69_NIF_ICON) != 0U)    s->HIcon = req->HIcon;
        if ((req->Flags & M69_NIF_TIP) != 0U && s->Tip) {
            m69_strlcpy(s->Tip, req->Tip, 128U);
        }
        m69_tray_push_event(M69_TRAY_EVT_MODIFY, s);
        return STATUS_SUCCESS;
    }

    if (req->Message == M69_NIM_DELETE) {
        M69_TRAY_SLOT *s = m69_find_tray(req->Hwnd, req->UID);
        if (!s) return STATUS_NOT_FOUND;
        if (pid != 0U && s->OwnerPid != owner) return STATUS_ACCESS_DENIED;
        m69_tray_push_event(M69_TRAY_EVT_DELETE, s);
        if (s->Tip) {
            m69_free(s->Tip, M69_POOL_TAG_TRAY);
            if (g_TrayBytesLive >= 128U) g_TrayBytesLive -= 128U;
            else g_TrayBytesLive = 0U;
        }
        m69_zero(s, sizeof(*s));
        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_PARAMETER;
}

NTSTATUS M69TraySubscribe(uint64_t shell_hwnd, BOOLEAN subscribe) {
    if (shell_hwnd == 0ULL) return STATUS_INVALID_PARAMETER;
    if (subscribe) {
        for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) {
            if (g_TraySubs[i] == shell_hwnd) return STATUS_SUCCESS;
        }
        for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) {
            if (g_TraySubs[i] == 0ULL) {
                g_TraySubs[i] = shell_hwnd;
                return STATUS_SUCCESS;
            }
        }
        return STATUS_INSUFFICIENT_RESOURCES;
    } else {
        for (uint32_t i = 0U; i < M69_TRAY_MAX_SUBSCRIBERS; ++i) {
            if (g_TraySubs[i] == shell_hwnd) {
                g_TraySubs[i] = 0ULL;
                return STATUS_SUCCESS;
            }
        }
        return STATUS_NOT_FOUND;
    }
}

NTSTATUS M69TrayDequeueEvent(M69_TRAY_EVENT *out_evt) {
    if (!out_evt) return STATUS_INVALID_PARAMETER;
    if (g_TrayQCount == 0U) return STATUS_NO_MORE_ENTRIES;
    *out_evt = g_TrayQueue[g_TrayQHead];
    g_TrayQHead = (g_TrayQHead + 1U) % M69_TRAY_EVENT_QUEUE_CAP;
    g_TrayQCount--;
    return STATUS_SUCCESS;
}

uint32_t M69TrayEnumIcons(M69_TRAY_EVENT *out_list, uint32_t cap) {
    if (!out_list || cap == 0U) return 0U;
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS && n < cap; ++i) {
        if (!g_TrayIcons[i].InUse) continue;
        M69_TRAY_EVENT *e = &out_list[n++];
        m69_zero(e, sizeof(*e));
        e->EventType       = M69_TRAY_EVT_ADD;
        e->OwnerPid        = g_TrayIcons[i].OwnerPid;
        e->Hwnd            = g_TrayIcons[i].Hwnd;
        e->UID             = g_TrayIcons[i].UID;
        e->CallbackMessage = g_TrayIcons[i].CallbackMessage;
        e->HIcon           = g_TrayIcons[i].HIcon;
        if (g_TrayIcons[i].Tip) m69_strlcpy(e->Tip, g_TrayIcons[i].Tip, sizeof(e->Tip));
    }
    return n;
}

uint32_t M69TrayCleanupProcess(uint32_t pid) {
    if (pid == 0U) return 0U;
    uint32_t cleaned = 0U;
    for (uint32_t i = 0U; i < M69_TRAY_MAX_ICONS; ++i) {
        if (g_TrayIcons[i].InUse && g_TrayIcons[i].OwnerPid == pid) {
            m69_tray_push_event(M69_TRAY_EVT_DELETE, &g_TrayIcons[i]);
            if (g_TrayIcons[i].Tip) {
                m69_free(g_TrayIcons[i].Tip, M69_POOL_TAG_TRAY);
                if (g_TrayBytesLive >= 128U) g_TrayBytesLive -= 128U;
                else g_TrayBytesLive = 0U;
            }
            m69_zero(&g_TrayIcons[i], sizeof(g_TrayIcons[i]));
            g_TrayAutoReclaimed++;
            cleaned++;
        }
    }
    return cleaned;
}
