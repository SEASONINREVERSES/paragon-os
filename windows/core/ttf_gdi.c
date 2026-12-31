/* ============================================================================
 * Paragon OS (WO-M74.4) — Pure-Integer Ring 0 TrueType / Win32 GDI Font Engine
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Strictly integer-only (ZERO FP/SSE instructions) TrueType SFNT parser and
 * 4x4 supersampled non-zero-winding scanline rasterizer for Qt 5 qwindows.dll:
 *   - EnumFontFamiliesExW, CreateFontIndirectW, SelectObject, GetObjectW
 *   - GetTextMetricsW, GetOutlineTextMetricsW, GetFontData (raw SFNT tables)
 *   - GetGlyphOutlineW (GGO_METRICS, GGO_BITMAP, GGO_GRAY2/4/8_BITMAP,
 *                       GGO_GLYPH_INDEX)
 *   - GetCharABCWidthsW, GetTextFaceW, ExtTextOutW / TextOutW into 32-bit DIBs
 * ============================================================================ */

#include "apex_ttf_gdi.h"

#ifndef APEX_HOST_BUILD
#include "apex_io.h"
#include "apex_ke.h"
#include "apex_font.h"
#else
#include <stdlib.h>
#include <string.h>
#endif

#define TTF_POOL_TAG 0x46545441U
#ifndef FAT_POOL_TAG
#define FAT_POOL_TAG 0x33544146U
#endif /* 'ATTF' */

/* Static scratch limits (zero kernel stack pressure, zero per-glyph heap churn) */
#define TTF_MAX_CONTOURS   64U
#define TTF_MAX_POINTS     1024U
#define TTF_MAX_EDGES      4096U
#define TTF_MAX_CROSSINGS  128U
#define TTF_MAX_RASTER_W   128U
#define TTF_MAX_RASTER_H   128U
#define TTF_SUBPIXEL_SHIFT 6   /* 26.6 fixed-point: 1 px = 64 units */
#define TTF_SUBPIXEL_ONE   64

typedef struct _TTF_FACE {
    BOOLEAN        Loaded;
    const uint8_t *Data;
    uint32_t       Size;
    BOOLEAN        OwnedPool;

    /* SFNT table offsets & lengths */
    uint32_t HeadOff, HeadLen;
    uint32_t HheaOff, HheaLen;
    uint32_t MaxpOff, MaxpLen;
    uint32_t Os2Off,  Os2Len;
    uint32_t HmtxOff, HmtxLen;
    uint32_t CmapOff, CmapLen;
    uint32_t LocaOff, LocaLen;
    uint32_t GlyfOff, GlyfLen;

    /* Parsed header metrics (in FUnits) */
    uint16_t UnitsPerEm;
    int16_t  XMin, YMin, XMax, YMax;
    int16_t  IndexToLocFormat;
    int16_t  Ascent;
    int16_t  Descent;
    int16_t  LineGap;
    uint16_t NumHMetrics;
    uint16_t NumGlyphs;
    int16_t  TypoAscent;
    int16_t  TypoDescent;
    int16_t  TypoLineGap;
    uint16_t WinAscent;
    uint16_t WinDescent;
    int16_t  XHeight;
    int16_t  CapHeight;
    int16_t  AvgCharWidth;
    uint32_t CmapSubtableOff;
    uint16_t CmapFormat;
} TTF_FACE;

typedef struct _TTF_EDGE {
    int32_t X0, Y0;
    int32_t X1, Y1;
    int8_t  Dir;
} TTF_EDGE;

typedef struct _TTF_CROSSING {
    int32_t X;
    int8_t  Dir;
} TTF_CROSSING;

typedef struct _TTF_ENUM_SPEC {
    const char *Family;
    const char *Style;
    const char *FullName;
    uint32_t    FaceIdx;
    int32_t     Weight;
    uint8_t     PitchAndFamily;
} TTF_ENUM_SPEC;

static const TTF_ENUM_SPEC g_EnumSpecs[] = {
    { "DejaVu Sans",      "Regular", "DejaVu Sans",          APEX_TTF_FACE_SANS_REGULAR, 400, 0x22U },
    { "DejaVu Sans",      "Bold",    "DejaVu Sans Bold",     APEX_TTF_FACE_SANS_BOLD,    700, 0x22U },
    { "DejaVu Sans Mono", "Regular", "DejaVu Sans Mono",     APEX_TTF_FACE_MONO_REGULAR, 400, 0x31U },
    { "MS Shell Dlg 2",   "Regular", "MS Shell Dlg 2",       APEX_TTF_FACE_SANS_REGULAR, 400, 0x22U },
    { "MS Shell Dlg 2",   "Bold",    "MS Shell Dlg 2 Bold",  APEX_TTF_FACE_SANS_BOLD,    700, 0x22U },
    { "Segoe UI",         "Regular", "Segoe UI",             APEX_TTF_FACE_SANS_REGULAR, 400, 0x22U },
    { "Segoe UI",         "Bold",    "Segoe UI Bold",        APEX_TTF_FACE_SANS_BOLD,    700, 0x22U },
    { "Arial",            "Regular", "Arial",                APEX_TTF_FACE_SANS_REGULAR, 400, 0x22U },
    { "Arial",            "Bold",    "Arial Bold",           APEX_TTF_FACE_SANS_BOLD,    700, 0x22U },
    { "Courier New",      "Regular", "Courier New",          APEX_TTF_FACE_MONO_REGULAR, 400, 0x31U },
};

#define TTF_ENUM_SPEC_COUNT ((uint32_t)(sizeof(g_EnumSpecs) / sizeof(g_EnumSpecs[0])))

static TTF_FACE     g_TtfFaces[APEX_TTF_FACE_COUNT];
#define TTF_STATIC_FILE_CAP (800U * 1024U)
static uint8_t g_TtfFileStore[APEX_TTF_FACE_COUNT][TTF_STATIC_FILE_CAP];
#ifndef APEX_HOST_BUILD
static BOOLEAN      g_TtfLoadAttempted = FALSE;
#endif

/* Static rasterizer scratch buffers (zero kernel stack usage) */
static uint16_t     g_ScratchEndPts[TTF_MAX_CONTOURS];
static uint8_t      g_ScratchFlags[TTF_MAX_POINTS];
static int32_t      g_ScratchX[TTF_MAX_POINTS];
static int32_t      g_ScratchY[TTF_MAX_POINTS];
static TTF_EDGE     g_ScratchEdges[TTF_MAX_EDGES];
static uint32_t     g_ScratchEdgeCount;
static TTF_CROSSING g_ScratchCrossings[TTF_MAX_CROSSINGS];
static uint8_t      g_ScratchRowCov[TTF_MAX_RASTER_W];
static uint8_t      g_ScratchGlyphAlpha[TTF_MAX_RASTER_W * TTF_MAX_RASTER_H];

/* ---- Integer helpers (zero FP/SSE) ---- */
static void ttf_zero(void *dst, SIZE_T n) {
    uint8_t *p = (uint8_t *)dst;
    for (SIZE_T i = 0; i < n; ++i) p[i] = 0U;
}

static void ttf_copy(void *dst, const void *src, SIZE_T n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (SIZE_T i = 0; i < n; ++i) d[i] = s[i];
}

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static int16_t rd_i16(const uint8_t *p) {
    return (int16_t)rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static uint32_t bswap32(uint32_t v) {
    return ((v & 0x000000FFU) << 24) |
           ((v & 0x0000FF00U) << 8)  |
           ((v & 0x00FF0000U) >> 8)  |
           ((v & 0xFF000000U) >> 24);
}

static int32_t scale_funits_round(int32_t val, int32_t px, uint16_t upem) {
    if (upem == 0U) return 0;
    int64_t num = (int64_t)val * (int64_t)px;
    if (num >= 0) return (int32_t)((num + (int64_t)(upem / 2U)) / (int64_t)upem);
    return (int32_t)((num - (int64_t)(upem / 2U)) / (int64_t)upem);
}

static int32_t floor_div64(int32_t v) {
    if (v >= 0) return v >> 6;
    return -(((-v) + 63) >> 6);
}

static int32_t ceil_div64(int32_t v) {
    if (v >= 0) return (v + 63) >> 6;
    return -((-v) >> 6);
}

static uint32_t ascii_to_wstr(const char *src, uint16_t *dst, uint32_t cap) {
    if (!dst || cap == 0U) return 0U;
    uint32_t i = 0U;
    if (src) {
        while (src[i] != '\0' && i + 1U < cap) {
            dst[i] = (uint16_t)(uint8_t)src[i];
            ++i;
        }
    }
    dst[i] = 0U;
    return i;
}

static BOOLEAN wstr_contains_ci(const uint16_t *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0') return FALSE;
    for (uint32_t i = 0U; i < 32U && haystack[i] != 0U; ++i) {
        uint32_t j = 0U;
        while (needle[j] != '\0' && (i + j) < 32U && haystack[i + j] != 0U) {
            uint16_t a = haystack[i + j];
            uint16_t b = (uint16_t)(uint8_t)needle[j];
            if (a >= 'A' && a <= 'Z') a = (uint16_t)(a + 32U);
            if (b >= 'A' && b <= 'Z') b = (uint16_t)(b + 32U);
            if (a != b) break;
            ++j;
        }
        if (needle[j] == '\0') return TRUE;
    }
    return FALSE;
}

/* ---- SFNT Table Parsing ---- */
BOOLEAN TtfGdiLoadFaceFromMemory(uint32_t face_idx, const uint8_t *data, uint32_t size) {
    if (face_idx >= APEX_TTF_FACE_COUNT || !data || size < 12U) return FALSE;
    TTF_FACE *f = &g_TtfFaces[face_idx];
    ttf_zero(f, sizeof(*f));

    uint32_t sfnt = rd_u32(data);
    if (sfnt != 0x00010000U && sfnt != 0x74727565U /* 'true' */) return FALSE;
    uint16_t num_tables = rd_u16(data + 4U);
    if (12U + (uint32_t)num_tables * 16U > size) return FALSE;

    f->Data = data;
    f->Size = size;

    for (uint16_t i = 0U; i < num_tables; ++i) {
        const uint8_t *rec = data + 12U + (uint32_t)i * 16U;
        uint32_t tag = rd_u32(rec);
        uint32_t off = rd_u32(rec + 8U);
        uint32_t len = rd_u32(rec + 12U);
        if (off > size || len > size - off) continue;
        switch (tag) {
            case 0x68656164U: f->HeadOff = off; f->HeadLen = len; break; /* 'head' */
            case 0x68686561U: f->HheaOff = off; f->HheaLen = len; break; /* 'hhea' */
            case 0x6D617870U: f->MaxpOff = off; f->MaxpLen = len; break; /* 'maxp' */
            case 0x4F532F32U: f->Os2Off  = off; f->Os2Len  = len; break; /* 'OS/2' */
            case 0x686D7478U: f->HmtxOff = off; f->HmtxLen = len; break; /* 'hmtx' */
            case 0x636D6170U: f->CmapOff = off; f->CmapLen = len; break; /* 'cmap' */
            case 0x6C6F6361U: f->LocaOff = off; f->LocaLen = len; break; /* 'loca' */
            case 0x676C7966U: f->GlyfOff = off; f->GlyfLen = len; break; /* 'glyf' */
            default: break;
        }
    }

    if (f->HeadLen < 54U || f->HheaLen < 36U || f->MaxpLen < 6U ||
        f->HmtxLen < 4U  || f->CmapLen < 4U  || f->LocaLen < 4U || f->GlyfLen < 4U) {
        ttf_zero(f, sizeof(*f));
        return FALSE;
    }

    const uint8_t *head = data + f->HeadOff;
    f->UnitsPerEm       = rd_u16(head + 18U);
    f->XMin             = rd_i16(head + 36U);
    f->YMin             = rd_i16(head + 38U);
    f->XMax             = rd_i16(head + 40U);
    f->YMax             = rd_i16(head + 42U);
    f->IndexToLocFormat = rd_i16(head + 50U);
    if (f->UnitsPerEm == 0U) {
        ttf_zero(f, sizeof(*f));
        return FALSE;
    }

    const uint8_t *hhea = data + f->HheaOff;
    f->Ascent      = rd_i16(hhea + 4U);
    f->Descent     = rd_i16(hhea + 6U);
    f->LineGap     = rd_i16(hhea + 8U);
    f->NumHMetrics = rd_u16(hhea + 34U);

    const uint8_t *maxp = data + f->MaxpOff;
    f->NumGlyphs = rd_u16(maxp + 4U);

    f->TypoAscent   = f->Ascent;
    f->TypoDescent  = f->Descent;
    f->TypoLineGap  = f->LineGap;
    f->WinAscent    = (f->Ascent > 0) ? (uint16_t)f->Ascent : (uint16_t)(f->UnitsPerEm * 4U / 5U);
    f->WinDescent   = (f->Descent < 0) ? (uint16_t)(-f->Descent) : (uint16_t)(f->UnitsPerEm / 5U);
    f->XHeight      = (int16_t)(f->UnitsPerEm / 2U);
    f->CapHeight    = (int16_t)(f->UnitsPerEm * 7U / 10U);
    f->AvgCharWidth = (int16_t)(f->UnitsPerEm * 6U / 10U);

    if (f->Os2Len >= 78U) {
        const uint8_t *os2 = data + f->Os2Off;
        f->AvgCharWidth = rd_i16(os2 + 2U);
        f->TypoAscent   = rd_i16(os2 + 68U);
        f->TypoDescent  = rd_i16(os2 + 70U);
        f->TypoLineGap  = rd_i16(os2 + 72U);
        f->WinAscent    = rd_u16(os2 + 74U);
        f->WinDescent   = rd_u16(os2 + 76U);
        if (f->Os2Len >= 90U) {
            int16_t xh = rd_i16(os2 + 86U);
            int16_t ch = rd_i16(os2 + 88U);
            if (xh > 0) f->XHeight = xh;
            if (ch > 0) f->CapHeight = ch;
        }
    }

    /* Locate Unicode cmap subtable (prefer Format 12, then Format 4) */
    const uint8_t *cmap = data + f->CmapOff;
    uint16_t num_sub = rd_u16(cmap + 2U);
    uint32_t fmt4_off = 0U, fmt12_off = 0U;
    for (uint16_t i = 0U; i < num_sub; ++i) {
        if (4U + (uint32_t)(i + 1U) * 8U > f->CmapLen) break;
        const uint8_t *rec = cmap + 4U + (uint32_t)i * 8U;
        uint16_t pid = rd_u16(rec);
        uint16_t eid = rd_u16(rec + 2U);
        uint32_t sub = rd_u32(rec + 4U);
        if (sub + 4U > f->CmapLen) continue;
        uint16_t fmt = rd_u16(cmap + sub);
        if ((pid == 3U && eid == 10U) || (pid == 0U && eid == 4U)) {
            if (fmt == 12U) fmt12_off = f->CmapOff + sub;
        } else if ((pid == 3U && eid == 1U) || (pid == 0U && eid == 3U)) {
            if (fmt == 4U && fmt4_off == 0U) fmt4_off = f->CmapOff + sub;
        }
    }
    if (fmt12_off != 0U) {
        f->CmapSubtableOff = fmt12_off;
        f->CmapFormat      = 12U;
    } else if (fmt4_off != 0U) {
        f->CmapSubtableOff = fmt4_off;
        f->CmapFormat      = 4U;
    } else {
        ttf_zero(f, sizeof(*f));
        return FALSE;
    }

    f->Loaded = TRUE;
    return TRUE;
}

void TtfGdiEnsureLoaded(void) {
#ifndef APEX_HOST_BUILD
    if (g_TtfLoadAttempted) return;
    g_TtfLoadAttempted = TRUE;

    static const char *const kPaths[APEX_TTF_FACE_COUNT] = {
        "\\APEX\\FONTS\\DejaVuSans.ttf",
        "\\APEX\\FONTS\\DejaVuSans-Bold.ttf",
        "\\APEX\\FONTS\\DejaVuSansMono.ttf",
    };

    for (uint32_t i = 0U; i < APEX_TTF_FACE_COUNT; ++i) {
        if (g_TtfFaces[i].Loaded) continue;
        uint8_t *buf = NULL;
        SIZE_T sz = 0U;
        if (NT_SUCCESS(Fat32ReadWholeFile(kPaths[i], &buf, &sz)) && buf != NULL && sz >= 12U && sz <= TTF_STATIC_FILE_CAP) {
            ttf_copy(g_TtfFileStore[i], buf, (size_t)sz);
            ExFreePoolWithTag(buf, FAT_POOL_TAG);
            (void)TtfGdiLoadFaceFromMemory(i, g_TtfFileStore[i], (uint32_t)sz);
        } else if (buf != NULL) {
            ExFreePoolWithTag(buf, FAT_POOL_TAG);
        }
    }
#endif
}

BOOLEAN TtfGdiHasFace(uint32_t face_idx) {
    TtfGdiEnsureLoaded();
    if (face_idx >= APEX_TTF_FACE_COUNT) face_idx = APEX_TTF_FACE_SANS_REGULAR;
    if (g_TtfFaces[face_idx].Loaded) return TRUE;
    return g_TtfFaces[APEX_TTF_FACE_SANS_REGULAR].Loaded;
}

static const TTF_FACE *ttf_get_face(uint32_t face_idx) {
    TtfGdiEnsureLoaded();
    if (face_idx < APEX_TTF_FACE_COUNT && g_TtfFaces[face_idx].Loaded) {
        return &g_TtfFaces[face_idx];
    }
    if (g_TtfFaces[APEX_TTF_FACE_SANS_REGULAR].Loaded) {
        return &g_TtfFaces[APEX_TTF_FACE_SANS_REGULAR];
    }
    return NULL;
}

uint32_t TtfGdiMatchFace(const APEX_GDI_LOGFONTW *lf) {
    if (!lf) return APEX_TTF_FACE_SANS_REGULAR;
    if ((lf->lfPitchAndFamily & 0x03U) == 1U /* FIXED_PITCH */ ||
        wstr_contains_ci(lf->lfFaceName, "mono") ||
        wstr_contains_ci(lf->lfFaceName, "courier") ||
        wstr_contains_ci(lf->lfFaceName, "consolas") ||
        wstr_contains_ci(lf->lfFaceName, "fixed")) {
        return APEX_TTF_FACE_MONO_REGULAR;
    }
    if (lf->lfWeight >= 600) {
        return APEX_TTF_FACE_SANS_BOLD;
    }
    return APEX_TTF_FACE_SANS_REGULAR;
}

int32_t TtfGdiResolvePixelHeight(int32_t lf_height) {
    int32_t h = (lf_height < 0) ? -lf_height : lf_height;
    if (h == 0) h = 13;
    if (h < 6) h = 6;
    if (h > 16384) h = 16384;
    return h;
}

static int32_t ttf_resolve_raster_height(int32_t lf_height) {
    int32_t h = TtfGdiResolvePixelHeight(lf_height);
    if (h > 96) h = 96;
    return h;
}

/* ---- cmap lookup: Unicode codepoint -> glyph index ---- */
static uint16_t ttf_map_codepoint(const TTF_FACE *f, uint32_t cp) {
    if (!f || !f->Loaded) return 0U;
    const uint8_t *sub = f->Data + f->CmapSubtableOff;
    uint32_t avail = f->Size - f->CmapSubtableOff;

    if (f->CmapFormat == 12U && avail >= 16U) {
        uint32_t ngroups = rd_u32(sub + 12U);
        if (16U + ngroups * 12U > avail) ngroups = (avail - 16U) / 12U;
        uint32_t lo = 0U, hi = ngroups;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            const uint8_t *g = sub + 16U + mid * 12U;
            uint32_t start_c = rd_u32(g);
            uint32_t end_c   = rd_u32(g + 4U);
            if (cp < start_c) {
                hi = mid;
            } else if (cp > end_c) {
                lo = mid + 1U;
            } else {
                uint32_t gid = rd_u32(g + 8U) + (cp - start_c);
                return (gid < f->NumGlyphs) ? (uint16_t)gid : 0U;
            }
        }
        return 0U;
    }

    if (f->CmapFormat == 4U && avail >= 14U && cp <= 0xFFFFU) {
        uint16_t seg_count_x2 = rd_u16(sub + 6U);
        uint16_t seg_count    = seg_count_x2 >> 1;
        uint32_t end_off      = 14U;
        uint32_t start_off    = end_off + seg_count_x2 + 2U;
        uint32_t delta_off    = start_off + seg_count_x2;
        uint32_t range_off    = delta_off + seg_count_x2;
        if (range_off + seg_count_x2 > avail) return 0U;
        for (uint16_t i = 0U; i < seg_count; ++i) {
            uint16_t end_c = rd_u16(sub + end_off + i * 2U);
            if (cp > end_c) continue;
            uint16_t start_c = rd_u16(sub + start_off + i * 2U);
            if (cp < start_c) return 0U;
            int16_t  delta = rd_i16(sub + delta_off + i * 2U);
            uint16_t roff  = rd_u16(sub + range_off + i * 2U);
            uint16_t gid;
            if (roff == 0U) {
                gid = (uint16_t)((cp + (uint32_t)(int32_t)delta) & 0xFFFFU);
            } else {
                uint32_t gaddr = range_off + (uint32_t)i * 2U + roff + (cp - start_c) * 2U;
                if (gaddr + 2U > avail) return 0U;
                gid = rd_u16(sub + gaddr);
                if (gid != 0U) gid = (uint16_t)((gid + (uint32_t)(int32_t)delta) & 0xFFFFU);
            }
            return (gid < f->NumGlyphs) ? gid : 0U;
        }
    }
    return 0U;
}

/* ---- hmtx lookup ---- */
static void ttf_get_hmetrics(const TTF_FACE *f, uint16_t gid, uint16_t *out_adv, int16_t *out_lsb) {
    uint16_t adv = (uint16_t)(f->UnitsPerEm / 2U);
    int16_t  lsb = 0;
    if (f->NumHMetrics > 0U) {
        if (gid < f->NumHMetrics) {
            uint32_t off = (uint32_t)gid * 4U;
            if (off + 4U <= f->HmtxLen) {
                adv = rd_u16(f->Data + f->HmtxOff + off);
                lsb = rd_i16(f->Data + f->HmtxOff + off + 2U);
            }
        } else {
            uint32_t last_off = (uint32_t)(f->NumHMetrics - 1U) * 4U;
            if (last_off + 2U <= f->HmtxLen) {
                adv = rd_u16(f->Data + f->HmtxOff + last_off);
            }
            uint32_t lsb_off = (uint32_t)f->NumHMetrics * 4U + (uint32_t)(gid - f->NumHMetrics) * 2U;
            if (lsb_off + 2U <= f->HmtxLen) {
                lsb = rd_i16(f->Data + f->HmtxOff + lsb_off);
            }
        }
    }
    if (out_adv) *out_adv = adv;
    if (out_lsb) *out_lsb = lsb;
}

/* ---- loca lookup: glyph index -> glyf offset & length ---- */
static BOOLEAN ttf_get_glyf_slice(const TTF_FACE *f, uint16_t gid, uint32_t *out_off, uint32_t *out_len) {
    if (gid >= f->NumGlyphs) return FALSE;
    uint32_t o0 = 0U, o1 = 0U;
    if (f->IndexToLocFormat == 0) {
        uint32_t p = (uint32_t)gid * 2U;
        if (p + 4U > f->LocaLen) return FALSE;
        o0 = (uint32_t)rd_u16(f->Data + f->LocaOff + p) * 2U;
        o1 = (uint32_t)rd_u16(f->Data + f->LocaOff + p + 2U) * 2U;
    } else {
        uint32_t p = (uint32_t)gid * 4U;
        if (p + 8U > f->LocaLen) return FALSE;
        o0 = rd_u32(f->Data + f->LocaOff + p);
        o1 = rd_u32(f->Data + f->LocaOff + p + 4U);
    }
    if (o1 <= o0 || o1 > f->GlyfLen) {
        *out_off = 0U;
        *out_len = 0U;
        return TRUE; /* Empty glyph (e.g., space) */
    }
    *out_off = f->GlyfOff + o0;
    *out_len = o1 - o0;
    return TRUE;
}

/* ---- Pure-Integer Edge Collector & Quadratic Bezier Flattener ---- */
static void ttf_add_edge(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (y0 == y1 || g_ScratchEdgeCount >= TTF_MAX_EDGES) return;
    TTF_EDGE *e = &g_ScratchEdges[g_ScratchEdgeCount++];
    if (y0 < y1) {
        e->X0 = x0; e->Y0 = y0;
        e->X1 = x1; e->Y1 = y1;
        e->Dir = 1;
    } else {
        e->X0 = x1; e->Y0 = y1;
        e->X1 = x0; e->Y1 = y0;
        e->Dir = -1;
    }
}

static void ttf_flatten_quad(int32_t x0, int32_t y0,
                             int32_t cx, int32_t cy,
                             int32_t x1, int32_t y1, int depth) {
    /* Flatness check in 26.6 fixed point: midpoint deviation <= 8 (1/8 px) */
    int32_t mx = (x0 + x1) >> 1;
    int32_t my = (y0 + y1) >> 1;
    int32_t dx = cx - mx; if (dx < 0) dx = -dx;
    int32_t dy = cy - my; if (dy < 0) dy = -dy;
    if (depth >= 5 || (dx <= 8 && dy <= 8)) {
        ttf_add_edge(x0, y0, x1, y1);
        return;
    }
    int32_t x01 = (x0 + cx) >> 1;
    int32_t y01 = (y0 + cy) >> 1;
    int32_t x12 = (cx + x1) >> 1;
    int32_t y12 = (cy + y1) >> 1;
    int32_t xm  = (x01 + x12) >> 1;
    int32_t ym  = (y01 + y12) >> 1;
    ttf_flatten_quad(x0, y0, x01, y01, xm, ym, depth + 1);
    ttf_flatten_quad(xm, ym, x12, y12, x1, y1, depth + 1);
}

static int32_t ttf_scale_26_6(int32_t funits, int32_t px, uint16_t upem) {
    int64_t num = (int64_t)funits * (int64_t)px * (int64_t)TTF_SUBPIXEL_ONE;
    return (int32_t)(num / (int64_t)upem);
}

static void ttf_emit_glyph_edges(const TTF_FACE *f, uint16_t gid, int32_t px_height,
                                 int32_t dx_funits, int32_t dy_funits, int depth) {
    if (depth > 2) return;
    uint32_t goff = 0U, glen = 0U;
    if (!ttf_get_glyf_slice(f, gid, &goff, &glen) || glen < 10U) return;

    const uint8_t *g = f->Data + goff;
    int16_t ncontours = rd_i16(g);

    if (ncontours > 0) {
        uint32_t nc = (uint32_t)ncontours;
        if (nc > TTF_MAX_CONTOURS) nc = TTF_MAX_CONTOURS;
        uint32_t pos = 10U;
        if (pos + nc * 2U + 2U > glen) return;
        for (uint32_t c = 0U; c < nc; ++c) {
            g_ScratchEndPts[c] = rd_u16(g + pos);
            pos += 2U;
        }
        uint32_t npts = (uint32_t)g_ScratchEndPts[nc - 1U] + 1U;
        if (npts == 0U || npts > TTF_MAX_POINTS) return;
        uint16_t ins_len = rd_u16(g + pos);
        pos += 2U + ins_len;
        if (pos > glen) return;

        /* Unpack flags */
        uint32_t pi = 0U;
        while (pi < npts && pos < glen) {
            uint8_t fl = g[pos++];
            g_ScratchFlags[pi++] = fl;
            if ((fl & 0x08U) != 0U && pos < glen) {
                uint8_t rep = g[pos++];
                while (rep-- > 0U && pi < npts) {
                    g_ScratchFlags[pi++] = fl;
                }
            }
        }
        if (pi < npts) return;

        /* Unpack X deltas */
        int32_t cur_x = dx_funits;
        for (uint32_t i = 0U; i < npts; ++i) {
            uint8_t fl = g_ScratchFlags[i];
            if ((fl & 0x02U) != 0U) {
                if (pos >= glen) return;
                int32_t d = (int32_t)g[pos++];
                cur_x += ((fl & 0x10U) != 0U) ? d : -d;
            } else if ((fl & 0x10U) == 0U) {
                if (pos + 2U > glen) return;
                cur_x += (int32_t)rd_i16(g + pos);
                pos += 2U;
            }
            g_ScratchX[i] = ttf_scale_26_6(cur_x, px_height, f->UnitsPerEm);
        }

        /* Unpack Y deltas */
        int32_t cur_y = dy_funits;
        for (uint32_t i = 0U; i < npts; ++i) {
            uint8_t fl = g_ScratchFlags[i];
            if ((fl & 0x04U) != 0U) {
                if (pos >= glen) return;
                int32_t d = (int32_t)g[pos++];
                cur_y += ((fl & 0x20U) != 0U) ? d : -d;
            } else if ((fl & 0x20U) == 0U) {
                if (pos + 2U > glen) return;
                cur_y += (int32_t)rd_i16(g + pos);
                pos += 2U;
            }
            g_ScratchY[i] = ttf_scale_26_6(cur_y, px_height, f->UnitsPerEm);
        }

        /* Trace each contour with TrueType quadratic B-spline rules */
        uint32_t start = 0U;
        for (uint32_t c = 0U; c < nc; ++c) {
            uint32_t end = g_ScratchEndPts[c];
            if (end < start || end >= npts) break;
            uint32_t cnt = end - start + 1U;
            if (cnt < 2U) { start = end + 1U; continue; }

            uint32_t first_idx = start;
            uint32_t last_idx  = end;
            BOOLEAN first_on = ((g_ScratchFlags[first_idx] & 0x01U) != 0U);
            BOOLEAN last_on  = ((g_ScratchFlags[last_idx]  & 0x01U) != 0U);

            int32_t sx, sy;
            uint32_t idx;
            if (first_on) {
                sx = g_ScratchX[first_idx];
                sy = g_ScratchY[first_idx];
                idx = first_idx + 1U;
            } else if (last_on) {
                sx = g_ScratchX[last_idx];
                sy = g_ScratchY[last_idx];
                idx = first_idx;
            } else {
                sx = (g_ScratchX[first_idx] + g_ScratchX[last_idx]) >> 1;
                sy = (g_ScratchY[first_idx] + g_ScratchY[last_idx]) >> 1;
                idx = first_idx;
            }

            int32_t cur_px = sx, cur_py = sy;
            BOOLEAN have_ctrl = FALSE;
            int32_t ctrl_x = 0, ctrl_y = 0;

            uint32_t steps = first_on ? (cnt - 1U) : cnt;
            for (uint32_t s = 0U; s < steps; ++s) {
                uint32_t k = start + ((idx - start + s) % cnt);
                int32_t px = g_ScratchX[k];
                int32_t py = g_ScratchY[k];
                BOOLEAN on = ((g_ScratchFlags[k] & 0x01U) != 0U);
                if (on) {
                    if (have_ctrl) {
                        ttf_flatten_quad(cur_px, cur_py, ctrl_x, ctrl_y, px, py, 0);
                        have_ctrl = FALSE;
                    } else {
                        ttf_add_edge(cur_px, cur_py, px, py);
                    }
                    cur_px = px; cur_py = py;
                } else {
                    if (have_ctrl) {
                        int32_t mx = (ctrl_x + px) >> 1;
                        int32_t my = (ctrl_y + py) >> 1;
                        ttf_flatten_quad(cur_px, cur_py, ctrl_x, ctrl_y, mx, my, 0);
                        cur_px = mx; cur_py = my;
                    }
                    ctrl_x = px; ctrl_y = py;
                    have_ctrl = TRUE;
                }
            }
            /* Close contour back to (sx, sy) */
            if (have_ctrl) {
                ttf_flatten_quad(cur_px, cur_py, ctrl_x, ctrl_y, sx, sy, 0);
            } else if (cur_px != sx || cur_py != sy) {
                ttf_add_edge(cur_px, cur_py, sx, sy);
            }
            start = end + 1U;
        }
        return;
    }

    if (ncontours < 0) {
        /* Composite glyph */
        uint32_t pos = 10U;
        while (pos + 4U <= glen) {
            uint16_t flags = rd_u16(g + pos); pos += 2U;
            uint16_t cgid  = rd_u16(g + pos); pos += 2U;
            int32_t arg1 = 0, arg2 = 0;
            if ((flags & 0x0001U) != 0U) { /* ARG_1_AND_2_ARE_WORDS */
                if (pos + 4U > glen) break;
                arg1 = rd_i16(g + pos); arg2 = rd_i16(g + pos + 2U);
                pos += 4U;
            } else {
                if (pos + 2U > glen) break;
                arg1 = (int8_t)g[pos]; arg2 = (int8_t)g[pos + 1U];
                pos += 2U;
            }
            if ((flags & 0x0008U) != 0U) pos += 2U;       /* WE_HAVE_A_SCALE */
            else if ((flags & 0x0040U) != 0U) pos += 4U;  /* WE_HAVE_AN_X_AND_Y_SCALE */
            else if ((flags & 0x0080U) != 0U) pos += 8U;  /* WE_HAVE_A_TWO_BY_TWO */

            int32_t cdx = ((flags & 0x0002U) != 0U) ? arg1 : 0; /* ARGS_ARE_XY_VALUES */
            int32_t cdy = ((flags & 0x0002U) != 0U) ? arg2 : 0;
            ttf_emit_glyph_edges(f, cgid, px_height, dx_funits + cdx, dy_funits + cdy, depth + 1);
            if ((flags & 0x0020U) == 0U) break; /* MORE_COMPONENTS */
        }
    }
}

/* ---- 4x4 Supersampled Scanline Rasterizer (produces 0..16 coverage per pixel) ---- */
static BOOLEAN ttf_rasterize_glyph(const TTF_FACE *f, uint16_t gid, int32_t px_height,
                                   APEX_GDI_GLYPHMETRICS *gm,
                                   uint8_t *cov16_out, uint32_t *out_w, uint32_t *out_h) {
    uint16_t adv_fu = 0U;
    int16_t  lsb_fu = 0;
    ttf_get_hmetrics(f, gid, &adv_fu, &lsb_fu);

    int32_t cell_inc_x = scale_funits_round((int32_t)adv_fu, px_height, f->UnitsPerEm);
    if (cell_inc_x < 0) cell_inc_x = 0;

    g_ScratchEdgeCount = 0U;
    ttf_emit_glyph_edges(f, gid, px_height, 0, 0, 0);

    if (g_ScratchEdgeCount == 0U) {
        if (gm) {
            gm->gmBlackBoxX       = 0U;
            gm->gmBlackBoxY       = 0U;
            gm->gmptGlyphOrigin.x = 0;
            gm->gmptGlyphOrigin.y = 0;
            gm->gmCellIncX        = (int16_t)cell_inc_x;
            gm->gmCellIncY        = 0;
        }
        if (out_w) *out_w = 0U;
        if (out_h) *out_h = 0U;
        return TRUE;
    }

    int32_t min_x = g_ScratchEdges[0].X0, max_x = g_ScratchEdges[0].X0;
    int32_t min_y = g_ScratchEdges[0].Y0, max_y = g_ScratchEdges[0].Y0;
    for (uint32_t i = 0U; i < g_ScratchEdgeCount; ++i) {
        const TTF_EDGE *e = &g_ScratchEdges[i];
        if (e->X0 < min_x) min_x = e->X0;
        if (e->X1 < min_x) min_x = e->X1;
        if (e->X0 > max_x) max_x = e->X0;
        if (e->X1 > max_x) max_x = e->X1;
        if (e->Y0 < min_y) min_y = e->Y0;
        if (e->Y1 < min_y) min_y = e->Y1;
        if (e->Y0 > max_y) max_y = e->Y0;
        if (e->Y1 > max_y) max_y = e->Y1;
    }

    int32_t px0 = floor_div64(min_x);
    int32_t px1 = ceil_div64(max_x);
    int32_t py0 = floor_div64(min_y);
    int32_t py1 = ceil_div64(max_y);

    if (px1 <= px0) px1 = px0 + 1;
    if (py1 <= py0) py1 = py0 + 1;

    uint32_t bw = (uint32_t)(px1 - px0);
    uint32_t bh = (uint32_t)(py1 - py0);
    if (cov16_out || px_height <= 96) {
        if (bw > TTF_MAX_RASTER_W) bw = TTF_MAX_RASTER_W;
        if (bh > TTF_MAX_RASTER_H) bh = TTF_MAX_RASTER_H;
    }

    if (gm) {
        gm->gmBlackBoxX       = bw;
        gm->gmBlackBoxY       = bh;
        gm->gmptGlyphOrigin.x = px0;
        gm->gmptGlyphOrigin.y = py1; /* Positive UP from baseline */
        gm->gmCellIncX        = (int16_t)cell_inc_x;
        gm->gmCellIncY        = 0;
    }
    if (out_w) *out_w = bw;
    if (out_h) *out_h = bh;

    if (!cov16_out || px_height > 96) return TRUE;

    int32_t origin_x_sub = px0 * 64;
    for (uint32_t row = 0U; row < bh; ++row) {
        int32_t py = py1 - 1 - (int32_t)row;
        for (uint32_t x = 0U; x < bw; ++x) g_ScratchRowCov[x] = 0U;

        /* 4 horizontal sub-scanlines per pixel row */
        for (int32_t sub = 0; sub < 4; ++sub) {
            int32_t y_samp = py * 64 + (3 - sub) * 16 + 8;
            uint32_t nc = 0U;
            for (uint32_t i = 0U; i < g_ScratchEdgeCount; ++i) {
                const TTF_EDGE *e = &g_ScratchEdges[i];
                if (e->Y0 <= y_samp && e->Y1 > y_samp) {
                    if (nc < TTF_MAX_CROSSINGS) {
                        int64_t dx = (int64_t)(e->X1 - e->X0);
                        int64_t dy = (int64_t)(e->Y1 - e->Y0);
                        int32_t xc = e->X0 + (int32_t)((dx * (int64_t)(y_samp - e->Y0)) / dy);
                        g_ScratchCrossings[nc].X   = xc;
                        g_ScratchCrossings[nc].Dir = e->Dir;
                        nc++;
                    }
                }
            }
            /* Insertion sort crossings by X */
            for (uint32_t a = 1U; a < nc; ++a) {
                TTF_CROSSING key = g_ScratchCrossings[a];
                uint32_t b = a;
                while (b > 0U && g_ScratchCrossings[b - 1U].X > key.X) {
                    g_ScratchCrossings[b] = g_ScratchCrossings[b - 1U];
                    --b;
                }
                g_ScratchCrossings[b] = key;
            }
            /* Non-zero winding fill across 4 sub-columns per pixel */
            int32_t winding = 0;
            for (uint32_t a = 0U; a + 1U < nc; ++a) {
                winding += (int32_t)g_ScratchCrossings[a].Dir;
                if (winding != 0) {
                    int32_t x_start = g_ScratchCrossings[a].X - origin_x_sub;
                    int32_t x_end   = g_ScratchCrossings[a + 1U].X - origin_x_sub;
                    int32_t c0 = (x_start + 8) >> 4;
                    int32_t c1 = (x_end + 8) >> 4;
                    if (c0 < 0) c0 = 0;
                    if (c1 > (int32_t)(bw * 4U)) c1 = (int32_t)(bw * 4U);
                    for (int32_t c = c0; c < c1; ++c) {
                        g_ScratchRowCov[(uint32_t)c >> 2]++;
                    }
                }
            }
        }
        ttf_copy(cov16_out + row * bw, g_ScratchRowCov, bw);
    }
    return TRUE;
}

/* ---- Win32 Public Metrics & Outline APIs ---- */
void TtfGdiFillTextMetrics(uint32_t face_idx, int32_t px_height, APEX_GDI_TEXTMETRICW *tm) {
    if (!tm) return;
    ttf_zero(tm, sizeof(*tm));
    px_height = TtfGdiResolvePixelHeight(px_height);

    const TTF_FACE *f = ttf_get_face(face_idx);
    if (!f) {
        tm->tmHeight           = px_height;
        tm->tmAscent           = (px_height * 4) / 5;
        tm->tmDescent          = px_height - tm->tmAscent;
        tm->tmInternalLeading  = 1;
        tm->tmExternalLeading  = 0;
        tm->tmAveCharWidth     = (px_height + 1) / 2;
        tm->tmMaxCharWidth     = px_height;
        tm->tmWeight           = (face_idx == APEX_TTF_FACE_SANS_BOLD) ? 700 : 400;
        tm->tmDigitizedAspectX = 96;
        tm->tmDigitizedAspectY = 96;
        tm->tmFirstChar        = 0x0020U;
        tm->tmLastChar         = 0x007EU;
        tm->tmDefaultChar      = 0x003FU;
        tm->tmBreakChar        = 0x0020U;
        tm->tmPitchAndFamily   = (face_idx == APEX_TTF_FACE_MONO_REGULAR) ? 0x35U : 0x26U;
        tm->tmCharSet          = 0U;
        return;
    }

    int32_t asc = scale_funits_round((int32_t)f->WinAscent, px_height, f->UnitsPerEm);
    int32_t des = scale_funits_round((int32_t)f->WinDescent, px_height, f->UnitsPerEm);
    if (asc < 1) asc = (px_height * 4) / 5;
    if (des < 1) des = px_height / 5;
    int32_t h = asc + des;
    int32_t il = (h > px_height) ? (h - px_height) : 0;
    int32_t ave = scale_funits_round((int32_t)f->AvgCharWidth, px_height, f->UnitsPerEm);
    int32_t maxw = scale_funits_round((int32_t)(f->XMax - f->XMin), px_height, f->UnitsPerEm);
    if (ave < 4) ave = (px_height + 1) / 2;
    if (maxw < ave) maxw = ave;

    tm->tmHeight           = h;
    tm->tmAscent           = asc;
    tm->tmDescent          = des;
    tm->tmInternalLeading  = il;
    tm->tmExternalLeading  = scale_funits_round((int32_t)f->LineGap, px_height, f->UnitsPerEm);
    tm->tmAveCharWidth     = ave;
    tm->tmMaxCharWidth     = maxw;
    tm->tmWeight           = (face_idx == APEX_TTF_FACE_SANS_BOLD) ? 700 : 400;
    tm->tmOverhang         = 0;
    tm->tmDigitizedAspectX = 96;
    tm->tmDigitizedAspectY = 96;
    tm->tmFirstChar        = 0x0020U;
    tm->tmLastChar         = 0xFFFDU;
    tm->tmDefaultChar      = 0x003FU;
    tm->tmBreakChar        = 0x0020U;
    /* TMPF_TRUETYPE (0x04) | TMPF_VECTOR (0x02) | TMPF_FIXED_PITCH (0x01 for variable!) */
    tm->tmPitchAndFamily   = (face_idx == APEX_TTF_FACE_MONO_REGULAR)
                                 ? (uint8_t)(0x30U | 0x04U | 0x02U)
                                 : (uint8_t)(0x20U | 0x04U | 0x02U | 0x01U);
    tm->tmCharSet          = 0U; /* ANSI_CHARSET */
}

uint32_t TtfGdiFillOutlineTextMetrics(uint32_t face_idx, int32_t px_height,
                                      uint32_t cj_copy, uint8_t *out_buf) {
    const TTF_FACE *f = ttf_get_face(face_idx);
    if (!f) return 0U;
    px_height = TtfGdiResolvePixelHeight(px_height);

    const char *fam = (face_idx == APEX_TTF_FACE_MONO_REGULAR) ? "DejaVu Sans Mono" : "DejaVu Sans";
    const char *sty = (face_idx == APEX_TTF_FACE_SANS_BOLD)    ? "Bold" : "Regular";
    const char *ful = (face_idx == APEX_TTF_FACE_MONO_REGULAR) ? "DejaVu Sans Mono" :
                      (face_idx == APEX_TTF_FACE_SANS_BOLD)    ? "DejaVu Sans Bold" : "DejaVu Sans";

    uint32_t fam_len = 0U, sty_len = 0U, ful_len = 0U;
    while (fam[fam_len]) ++fam_len;
    while (sty[sty_len]) ++sty_len;
    while (ful[ful_len]) ++ful_len;

    uint32_t off_fam = (uint32_t)sizeof(APEX_GDI_OUTLINETEXTMETRICW);
    uint32_t off_fac = off_fam + (fam_len + 1U) * 2U;
    uint32_t off_sty = off_fac + (fam_len + 1U) * 2U;
    uint32_t off_ful = off_sty + (sty_len + 1U) * 2U;
    uint32_t total   = off_ful + (ful_len + 1U) * 2U;

    if (!out_buf || cj_copy == 0U) return total;

    APEX_GDI_OUTLINETEXTMETRICW otm;
    ttf_zero(&otm, sizeof(otm));
    otm.otmSize = total;
    TtfGdiFillTextMetrics(face_idx, px_height, &otm.otmTextMetrics);
    otm.otmfsSelection         = (face_idx == APEX_TTF_FACE_SANS_BOLD) ? 0x0020U : 0x0040U;
    otm.otmfsType              = 0U;
    otm.otmsCharSlopeRise      = 1;
    otm.otmsCharSlopeRun       = 0;
    otm.otmItalicAngle         = 0;
    otm.otmEMSquare            = (uint32_t)f->UnitsPerEm;
    otm.otmAscent              = scale_funits_round((int32_t)f->TypoAscent, px_height, f->UnitsPerEm);
    otm.otmDescent             = scale_funits_round((int32_t)f->TypoDescent, px_height, f->UnitsPerEm);
    otm.otmLineGap             = (uint32_t)scale_funits_round((int32_t)f->TypoLineGap, px_height, f->UnitsPerEm);
    otm.otmsCapEmHeight        = (uint32_t)scale_funits_round((int32_t)f->CapHeight, px_height, f->UnitsPerEm);
    otm.otmsXHeight            = (uint32_t)scale_funits_round((int32_t)f->XHeight, px_height, f->UnitsPerEm);
    otm.otmrcFontBox.left      = scale_funits_round((int32_t)f->XMin, px_height, f->UnitsPerEm);
    otm.otmrcFontBox.bottom    = scale_funits_round((int32_t)f->YMin, px_height, f->UnitsPerEm);
    otm.otmrcFontBox.right     = scale_funits_round((int32_t)f->XMax, px_height, f->UnitsPerEm);
    otm.otmrcFontBox.top       = scale_funits_round((int32_t)f->YMax, px_height, f->UnitsPerEm);
    otm.otmMacAscent           = scale_funits_round((int32_t)f->Ascent, px_height, f->UnitsPerEm);
    otm.otmMacDescent          = scale_funits_round((int32_t)f->Descent, px_height, f->UnitsPerEm);
    otm.otmMacLineGap          = (uint32_t)scale_funits_round((int32_t)f->LineGap, px_height, f->UnitsPerEm);
    otm.otmusMinimumPPEM       = 8U;
    otm.otmsStrikeoutSize      = (px_height >= 16) ? 2U : 1U;
    otm.otmsStrikeoutPosition  = (int32_t)(otm.otmsXHeight / 2U);
    otm.otmsUnderscoreSize     = (px_height >= 16) ? 2U : 1U;
    otm.otmsUnderscorePosition = -2;
    otm.otmpFamilyName         = (uint64_t)off_fam;
    otm.otmpFaceName           = (uint64_t)off_fac;
    otm.otmpStyleName          = (uint64_t)off_sty;
    otm.otmpFullName           = (uint64_t)off_ful;

    uint32_t copy_n = (cj_copy < total) ? cj_copy : total;
    uint32_t hdr_n  = (copy_n < (uint32_t)sizeof(otm)) ? copy_n : (uint32_t)sizeof(otm);
    ttf_copy(out_buf, &otm, hdr_n);

    if (copy_n > (uint32_t)sizeof(otm)) {
        /* Append UTF-16LE strings at exact byte offsets */
        uint8_t str_tmp[256];
        ttf_zero(str_tmp, sizeof(str_tmp));
        uint32_t str_total = total - (uint32_t)sizeof(otm);
        if (str_total <= sizeof(str_tmp)) {
            ascii_to_wstr(fam, (uint16_t *)(str_tmp + (off_fam - (uint32_t)sizeof(otm))), fam_len + 1U);
            ascii_to_wstr(fam, (uint16_t *)(str_tmp + (off_fac - (uint32_t)sizeof(otm))), fam_len + 1U);
            ascii_to_wstr(sty, (uint16_t *)(str_tmp + (off_sty - (uint32_t)sizeof(otm))), sty_len + 1U);
            ascii_to_wstr(ful, (uint16_t *)(str_tmp + (off_ful - (uint32_t)sizeof(otm))), ful_len + 1U);
            ttf_copy(out_buf + sizeof(otm), str_tmp, copy_n - (uint32_t)sizeof(otm));
        }
    }
    return copy_n;
}

uint32_t TtfGdiGetFontData(uint32_t face_idx, uint32_t dw_table, uint32_t dw_offset,
                           uint8_t *out_buf, uint32_t cj_buf) {
    const TTF_FACE *f = ttf_get_face(face_idx);
    if (!f) return APEX_GDI_ERROR;

    uint32_t tab_off = 0U;
    uint32_t tab_len = f->Size;

    if (dw_table != 0U) {
        /* Win32 GetFontData passes dwTable in little-endian byte order; SFNT is big-endian */
        uint32_t want_be = bswap32(dw_table);
        uint16_t num_tables = rd_u16(f->Data + 4U);
        BOOLEAN found = FALSE;
        for (uint16_t i = 0U; i < num_tables; ++i) {
            const uint8_t *rec = f->Data + 12U + (uint32_t)i * 16U;
            if (rd_u32(rec) == want_be) {
                tab_off = rd_u32(rec + 8U);
                tab_len = rd_u32(rec + 12U);
                found = TRUE;
                break;
            }
        }
        if (!found || tab_off > f->Size || tab_len > f->Size - tab_off) {
            return APEX_GDI_ERROR;
        }
    }

    if (dw_offset >= tab_len) return 0U;
    uint32_t avail = tab_len - dw_offset;
    if (!out_buf || cj_buf == 0U) return avail;

    uint32_t to_copy = (cj_buf < avail) ? cj_buf : avail;
    ttf_copy(out_buf, f->Data + tab_off + dw_offset, to_copy);
    return to_copy;
}

uint32_t TtfGdiGetGlyphOutline(uint32_t face_idx, int32_t px_height,
                               uint32_t u_char, uint32_t fu_format,
                               APEX_GDI_GLYPHMETRICS *gm,
                               uint8_t *out_buf, uint32_t cj_buf) {
    const TTF_FACE *f = ttf_get_face(face_idx);
    if (!f) return APEX_GDI_ERROR;
    px_height = TtfGdiResolvePixelHeight(px_height);

    uint16_t gid = ((fu_format & APEX_GGO_GLYPH_INDEX) != 0U)
                       ? (uint16_t)(u_char & 0xFFFFU)
                       : ttf_map_codepoint(f, u_char);
    if (gid >= f->NumGlyphs) gid = 0U;

    uint32_t fmt = fu_format & 0x000FU;
    if (fmt == APEX_GGO_NATIVE || fmt == APEX_GGO_BEZIER) {
        return APEX_GDI_ERROR;
    }

    BOOLEAN need_pixels = (fmt != APEX_GGO_METRICS && out_buf != NULL && cj_buf > 0U);
    uint32_t bw = 0U, bh = 0U;
    APEX_GDI_GLYPHMETRICS local_gm;
    ttf_zero(&local_gm, sizeof(local_gm));

    if (!ttf_rasterize_glyph(f, gid, px_height, &local_gm,
                             need_pixels ? g_ScratchGlyphAlpha : NULL, &bw, &bh)) {
        return APEX_GDI_ERROR;
    }
    if (gm) *gm = local_gm;

    if (fmt == APEX_GGO_METRICS || bw == 0U || bh == 0U) {
        return 0U;
    }

    if (fmt == APEX_GGO_BITMAP) {
        uint32_t stride = ((bw + 31U) / 32U) * 4U;
        uint32_t needed = stride * bh;
        if (!out_buf || cj_buf == 0U) return needed;
        if (cj_buf < needed) return APEX_GDI_ERROR;
        ttf_zero(out_buf, needed);
        for (uint32_t y = 0U; y < bh; ++y) {
            uint8_t *dst = out_buf + y * stride;
            const uint8_t *src = g_ScratchGlyphAlpha + y * bw;
            for (uint32_t x = 0U; x < bw; ++x) {
                if (src[x] >= 8U) {
                    dst[x >> 3] |= (uint8_t)(0x80U >> (x & 7U));
                }
            }
        }
        return needed;
    }

    /* GGO_GRAY8_BITMAP (0..64), GGO_GRAY4_BITMAP (0..16), GGO_GRAY2_BITMAP (0..4) */
    uint32_t stride = (bw + 3U) & ~3U;
    uint32_t needed = stride * bh;
    if (!out_buf || cj_buf == 0U) return needed;
    if (cj_buf < needed) return APEX_GDI_ERROR;
    ttf_zero(out_buf, needed);

    for (uint32_t y = 0U; y < bh; ++y) {
        uint8_t *dst = out_buf + y * stride;
        const uint8_t *src = g_ScratchGlyphAlpha + y * bw;
        for (uint32_t x = 0U; x < bw; ++x) {
            uint8_t c16 = src[x];
            if (fmt == APEX_GGO_GRAY8_BITMAP) {
                dst[x] = (uint8_t)(c16 * 4U); /* 0..64 inclusive */
            } else if (fmt == APEX_GGO_GRAY4_BITMAP) {
                dst[x] = c16;                 /* 0..16 inclusive */
            } else {
                dst[x] = (uint8_t)((c16 + 2U) / 4U); /* 0..4 inclusive */
            }
        }
    }
    return needed;
}

BOOLEAN TtfGdiGetCharAbc(uint32_t face_idx, int32_t px_height,
                         uint32_t codepoint, APEX_GDI_ABC *abc) {
    if (!abc) return FALSE;
    const TTF_FACE *f = ttf_get_face(face_idx);
    px_height = TtfGdiResolvePixelHeight(px_height);
    if (!f) {
        abc->abcA = 0;
        abc->abcB = (uint32_t)((px_height + 1) / 2);
        abc->abcC = 0;
        return TRUE;
    }

    uint16_t gid = ttf_map_codepoint(f, codepoint);
    uint16_t adv_fu = 0U;
    int16_t  lsb_fu = 0;
    ttf_get_hmetrics(f, gid, &adv_fu, &lsb_fu);

    int32_t adv_px = scale_funits_round((int32_t)adv_fu, px_height, f->UnitsPerEm);
    int32_t a_px   = scale_funits_round((int32_t)lsb_fu, px_height, f->UnitsPerEm);
    uint32_t goff = 0U, glen = 0U;
    int32_t b_px = adv_px - a_px;
    if (ttf_get_glyf_slice(f, gid, &goff, &glen) && glen >= 10U) {
        const uint8_t *g = f->Data + goff;
        int16_t x0 = rd_i16(g + 2U);
        int16_t x1 = rd_i16(g + 6U);
        b_px = scale_funits_round((int32_t)(x1 - x0), px_height, f->UnitsPerEm);
    } else {
        a_px = 0;
        b_px = 0;
    }
    if (b_px < 0) b_px = 0;
    abc->abcA = a_px;
    abc->abcB = (uint32_t)b_px;
    abc->abcC = adv_px - a_px - b_px;
    return TRUE;
}

int32_t TtfGdiGetGlyphAdvance(uint32_t face_idx, int32_t px_height, uint16_t gid) {
    const TTF_FACE *f = ttf_get_face(face_idx);
    px_height = TtfGdiResolvePixelHeight(px_height);
    if (!f) return (px_height + 1) / 2;
    uint16_t adv_fu = 0U;
    int16_t  lsb_fu = 0;
    ttf_get_hmetrics(f, gid, &adv_fu, &lsb_fu);
    return scale_funits_round((int32_t)adv_fu, px_height, f->UnitsPerEm);
}

uint32_t TtfGdiGetEnumCount(void) {
    return TTF_ENUM_SPEC_COUNT;
}

BOOLEAN TtfGdiGetEnumEntry(uint32_t index, APEX64_ENUM_FONT_ENTRY *out_entry) {
    if (!out_entry || index >= TTF_ENUM_SPEC_COUNT) return FALSE;
    ttf_zero(out_entry, sizeof(*out_entry));
    const TTF_ENUM_SPEC *sp = &g_EnumSpecs[index];

    out_entry->Elf.elfLogFont.lfHeight         = -16;
    out_entry->Elf.elfLogFont.lfWeight         = sp->Weight;
    out_entry->Elf.elfLogFont.lfCharSet        = 0U; /* ANSI_CHARSET */
    out_entry->Elf.elfLogFont.lfOutPrecision   = 3U; /* OUT_STROKE_PRECIS */
    out_entry->Elf.elfLogFont.lfClipPrecision  = 2U; /* CLIP_STROKE_PRECIS */
    out_entry->Elf.elfLogFont.lfQuality        = 4U; /* ANTIALIASED_QUALITY */
    out_entry->Elf.elfLogFont.lfPitchAndFamily = sp->PitchAndFamily;
    ascii_to_wstr(sp->Family,   out_entry->Elf.elfLogFont.lfFaceName, 32U);
    ascii_to_wstr(sp->FullName, out_entry->Elf.elfFullName,           64U);
    ascii_to_wstr(sp->Style,    out_entry->Elf.elfStyle,              32U);
    ascii_to_wstr("Western",    out_entry->Elf.elfScript,             32U);

    APEX_GDI_TEXTMETRICW tm;
    TtfGdiFillTextMetrics(sp->FaceIdx, 16, &tm);
    ttf_copy(&out_entry->Ntm.ntmTm, &tm, sizeof(tm));
    out_entry->Ntm.ntmTm.ntmFlags      = (sp->Weight >= 700) ? 0x00000020U : 0x00000040U;
    out_entry->Ntm.ntmTm.ntmSizeEM     = 2048U;
    out_entry->Ntm.ntmTm.ntmCellHeight = (uint32_t)tm.tmHeight;
    out_entry->Ntm.ntmTm.ntmAvgWidth   = (uint32_t)tm.tmAveCharWidth;
    out_entry->Ntm.ntmFontSig.fsUsb[0] = 0x00000003U; /* Basic Latin + Latin-1 */
    out_entry->Ntm.ntmFontSig.fsCsb[0] = 0x00000001U; /* Latin 1 (1252) */
    out_entry->FontType                = APEX_TRUETYPE_FONTTYPE;
    return TRUE;
}

uint32_t TtfGdiGetFaceNameW(uint32_t face_idx, uint16_t *out_name, uint32_t cap_chars) {
    const char *name = (face_idx == APEX_TTF_FACE_MONO_REGULAR) ? "DejaVu Sans Mono" : "DejaVu Sans";
    uint32_t len = 0U;
    while (name[len]) ++len;
    if (!out_name || cap_chars == 0U) return len + 1U;
    uint32_t n = ascii_to_wstr(name, out_name, cap_chars);
    return n + 1U;
}

int32_t TtfGdiMeasureTextW(uint32_t face_idx, int32_t px_height,
                           const uint16_t *str, uint32_t count, BOOLEAN is_glyph_index) {
    if (!str || count == 0U) return 0;
    const TTF_FACE *f = ttf_get_face(face_idx);
    px_height = TtfGdiResolvePixelHeight(px_height);
    if (!f) return (int32_t)(count * (uint32_t)((px_height + 1) / 2));

    int32_t total = 0;
    for (uint32_t i = 0U; i < count; ++i) {
        uint16_t gid = is_glyph_index ? str[i] : ttf_map_codepoint(f, (uint32_t)str[i]);
        uint16_t adv_fu = 0U;
        ttf_get_hmetrics(f, gid, &adv_fu, NULL);
        total += scale_funits_round((int32_t)adv_fu, px_height, f->UnitsPerEm);
    }
    return total;
}

/* ---- Direct Alpha-Blended TrueType Rendering into 32-bit DIBs ---- */
static uint32_t ttf_blend_px(uint32_t dst, uint32_t fg, uint8_t alpha) {
    if (alpha == 0U) return dst;
    if (alpha == 255U) return fg | 0xFF000000U;
    uint32_t inv = 255U - (uint32_t)alpha;
    uint32_t sr = (fg  >> 16) & 0xFFU;
    uint32_t sg = (fg  >> 8)  & 0xFFU;
    uint32_t sb =  fg         & 0xFFU;
    uint32_t dr = (dst >> 16) & 0xFFU;
    uint32_t dg = (dst >> 8)  & 0xFFU;
    uint32_t db =  dst        & 0xFFU;
    uint32_t or_c = (sr * alpha + dr * inv) / 255U;
    uint32_t og_c = (sg * alpha + dg * inv) / 255U;
    uint32_t ob_c = (sb * alpha + db * inv) / 255U;
    return 0xFF000000U | (or_c << 16) | (og_c << 8) | ob_c;
}

void TtfGdiDrawTextToBuffer(uint32_t *buf, LONG bw, LONG bh, BOOLEAN bottom_up,
                            LONG clip_x0, LONG clip_y0, LONG clip_x1, LONG clip_y1,
                            LONG x, LONG y, uint32_t text_align,
                            uint32_t face_idx, int32_t px_height,
                            const uint16_t *str, uint32_t count,
                            BOOLEAN is_glyph_index,
                            uint32_t fg_argb, uint32_t bg_argb) {
    if (!buf || bw <= 0 || bh <= 0 || !str || count == 0U) return;
    const TTF_FACE *f = ttf_get_face(face_idx);
    if (!f) return;

    px_height = ttf_resolve_raster_height(px_height);
    if (clip_x0 < 0) clip_x0 = 0;
    if (clip_y0 < 0) clip_y0 = 0;
    if (clip_x1 > bw) clip_x1 = bw;
    if (clip_y1 > bh) clip_y1 = bh;
    if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) return;

    APEX_GDI_TEXTMETRICW tm;
    TtfGdiFillTextMetrics(face_idx, px_height, &tm);

    LONG baseline_y;
    if ((text_align & APEX_TA_BASELINE) == APEX_TA_BASELINE) {
        baseline_y = y;
    } else if ((text_align & APEX_TA_BOTTOM) == APEX_TA_BOTTOM) {
        baseline_y = y - tm.tmDescent;
    } else {
        baseline_y = y + tm.tmAscent;
    }

    if (bg_argb != 0U) {
        LONG text_w = TtfGdiMeasureTextW(face_idx, px_height, str, count, is_glyph_index);
        LONG top_y  = baseline_y - tm.tmAscent;
        LONG bot_y  = top_y + tm.tmHeight;
        LONG rx0 = (x > clip_x0) ? x : clip_x0;
        LONG ry0 = (top_y > clip_y0) ? top_y : clip_y0;
        LONG rx1 = (x + text_w < clip_x1) ? (x + text_w) : clip_x1;
        LONG ry1 = (bot_y < clip_y1) ? bot_y : clip_y1;
        for (LONG py = ry0; py < ry1; ++py) {
            LONG dy = bottom_up ? (bh - 1 - py) : py;
            uint32_t *row = buf + dy * bw;
            for (LONG px = rx0; px < rx1; ++px) row[px] = bg_argb | 0xFF000000U;
        }
    }

    LONG pen_x = x;
    for (uint32_t i = 0U; i < count; ++i) {
        uint16_t gid = is_glyph_index ? str[i] : ttf_map_codepoint(f, (uint32_t)str[i]);
        APEX_GDI_GLYPHMETRICS gm;
        uint32_t gw = 0U, gh = 0U;
        if (!ttf_rasterize_glyph(f, gid, px_height, &gm, g_ScratchGlyphAlpha, &gw, &gh)) {
            continue;
        }
        LONG gx0 = pen_x + gm.gmptGlyphOrigin.x;
        LONG gy0 = baseline_y - gm.gmptGlyphOrigin.y;
        for (uint32_t gy = 0U; gy < gh; ++gy) {
            LONG py = gy0 + (LONG)gy;
            if (py < clip_y0 || py >= clip_y1) continue;
            LONG dy = bottom_up ? (bh - 1 - py) : py;
            uint32_t *row = buf + dy * bw;
            const uint8_t *src = g_ScratchGlyphAlpha + gy * gw;
            for (uint32_t gx = 0U; gx < gw; ++gx) {
                uint8_t c16 = src[gx];
                if (c16 == 0U) continue;
                LONG px = gx0 + (LONG)gx;
                if (px < clip_x0 || px >= clip_x1) continue;
                uint8_t alpha = (c16 >= 16U) ? 255U : (uint8_t)(c16 * 16U);
                row[px] = ttf_blend_px(row[px], fg_argb, alpha);
            }
        }
        pen_x += gm.gmCellIncX;
    }
}
