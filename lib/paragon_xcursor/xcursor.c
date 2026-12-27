/* ============================================================================
 * Paragon OS Milestone 69 — Standalone Xcursor Binary Parser (Clean MIT)
 * Zero X11 dependencies; strict bounds, alignment, and overflow checks.
 * ============================================================================ */

#include "paragon_xcursor.h"

#ifdef APEX_HOST_BUILD
#include <stdlib.h>
#include <string.h>
static void *xc_alloc(SIZE_T n) { return calloc(1U, n); }
static void  xc_free(void *p)   { free(p); }
#else
#include "apex_ke.h"
static void *xc_alloc(SIZE_T n) { return ExAllocatePoolWithTag(n, 0x39367243U /* 'Cr69' */); }
static void  xc_free(void *p)   { if (p) ExFreePoolWithTag(p, 0x39367243U); }
#endif

static uint32_t xc_rd32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void xc_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t xc_abs_diff(uint32_t a, uint32_t b) {
    return (a >= b) ? (a - b) : (b - a);
}

void ParagonXcursorFree(PARAGON_XCURSOR_IMAGE *img) {
    if (!img) return;
    for (uint32_t i = 0U; i < PARAGON_XCURSOR_MAX_FRAMES; ++i) {
        if (img->Frames[i].Pixels) {
            xc_free(img->Frames[i].Pixels);
            img->Frames[i].Pixels = NULL;
        }
    }
    img->NominalSize = 0U;
    img->FrameCount = 0U;
}

NTSTATUS ParagonXcursorParse(const uint8_t *buf, SIZE_T buf_len,
                             uint32_t target_size,
                             PARAGON_XCURSOR_IMAGE *out_img) {
    if (!buf || !out_img || buf_len < 16U) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Zero output structure */
    uint8_t *oz = (uint8_t *)out_img;
    for (SIZE_T i = 0U; i < sizeof(*out_img); ++i) oz[i] = 0U;

    /* File Header: magic(4), header_size(4), version(4), ntoc(4) */
    uint32_t magic   = xc_rd32(buf + 0U);
    uint32_t hdr_sz  = xc_rd32(buf + 4U);
    uint32_t version = xc_rd32(buf + 8U);
    uint32_t ntoc    = xc_rd32(buf + 12U);

    if (magic != PARAGON_XCURSOR_MAGIC) {
        return STATUS_INVALID_PARAMETER;
    }
    if (hdr_sz < 16U || hdr_sz > buf_len || version == 0U) {
        return STATUS_INVALID_PARAMETER;
    }
    if (ntoc == 0U || ntoc > 4096U) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validate TOC bounds: hdr_sz + ntoc * 12 <= buf_len */
    SIZE_T toc_bytes = (SIZE_T)ntoc * 12U;
    if (toc_bytes > buf_len - (SIZE_T)hdr_sz) {
        return STATUS_INVALID_PARAMETER;
    }

    if (target_size == 0U) target_size = 32U;

    /* Pass 1: find closest nominal size among image chunks */
    BOOLEAN  found_size = FALSE;
    uint32_t best_size  = 0U;
    uint32_t best_diff  = 0xFFFFFFFFU;

    for (uint32_t i = 0U; i < ntoc; ++i) {
        SIZE_T off = (SIZE_T)hdr_sz + (SIZE_T)i * 12U;
        uint32_t type    = xc_rd32(buf + off + 0U);
        uint32_t subtype = xc_rd32(buf + off + 4U);
        uint32_t pos     = xc_rd32(buf + off + 8U);
        if (type != PARAGON_XCURSOR_TYPE_IMAGE) continue;
        if (subtype == 0U || subtype > 512U) continue;
        if ((SIZE_T)pos > buf_len || buf_len - (SIZE_T)pos < 36U) continue;
        uint32_t d = xc_abs_diff(subtype, target_size);
        if (!found_size || d < best_diff || (d == best_diff && subtype > best_size)) {
            found_size = TRUE;
            best_size  = subtype;
            best_diff  = d;
        }
    }

    if (!found_size) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Pass 2: extract all frames matching best_size */
    uint32_t frame_count = 0U;
    for (uint32_t i = 0U; i < ntoc && frame_count < PARAGON_XCURSOR_MAX_FRAMES; ++i) {
        SIZE_T off = (SIZE_T)hdr_sz + (SIZE_T)i * 12U;
        uint32_t type    = xc_rd32(buf + off + 0U);
        uint32_t subtype = xc_rd32(buf + off + 4U);
        uint32_t pos     = xc_rd32(buf + off + 8U);
        if (type != PARAGON_XCURSOR_TYPE_IMAGE || subtype != best_size) continue;

        /* Image chunk header is 36 bytes:
         * c_hdr(4), c_type(4), c_subtype(4), c_ver(4),
         * width(4), height(4), xhot(4), yhot(4), delay(4) */
        if ((SIZE_T)pos > buf_len || buf_len - (SIZE_T)pos < 36U) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }
        const uint8_t *ch = buf + pos;
        uint32_t c_hdr     = xc_rd32(ch + 0U);
        uint32_t c_type    = xc_rd32(ch + 4U);
        uint32_t c_subtype = xc_rd32(ch + 8U);
        uint32_t width     = xc_rd32(ch + 16U);
        uint32_t height    = xc_rd32(ch + 20U);
        uint32_t xhot      = xc_rd32(ch + 24U);
        uint32_t yhot      = xc_rd32(ch + 28U);
        uint32_t delay_ms  = xc_rd32(ch + 32U);

        if (c_hdr < 36U || c_type != PARAGON_XCURSOR_TYPE_IMAGE || c_subtype != best_size) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }
        if (width == 0U || height == 0U ||
            width > PARAGON_XCURSOR_MAX_DIM || height > PARAGON_XCURSOR_MAX_DIM) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }
        if (xhot >= width || yhot >= height) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }
        if ((SIZE_T)c_hdr > buf_len - (SIZE_T)pos) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }

        SIZE_T px_count = (SIZE_T)width * (SIZE_T)height;
        SIZE_T px_bytes = px_count * 4U;
        if (px_bytes > (buf_len - (SIZE_T)pos) - (SIZE_T)c_hdr) {
            ParagonXcursorFree(out_img);
            return STATUS_INVALID_PARAMETER;
        }

        uint32_t *pixels = (uint32_t *)xc_alloc(px_bytes);
        if (!pixels) {
            ParagonXcursorFree(out_img);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        const uint8_t *src_px = ch + c_hdr;
        for (SIZE_T p = 0U; p < px_count; ++p) {
            pixels[p] = xc_rd32(src_px + p * 4U);
        }

        PARAGON_XCURSOR_FRAME *fr = &out_img->Frames[frame_count++];
        fr->Width    = width;
        fr->Height   = height;
        fr->HotspotX = xhot;
        fr->HotspotY = yhot;
        fr->DelayMs  = delay_ms;
        fr->Pixels   = pixels;
    }

    if (frame_count == 0U) {
        ParagonXcursorFree(out_img);
        return STATUS_INVALID_PARAMETER;
    }

    out_img->NominalSize = best_size;
    out_img->FrameCount  = frame_count;
    return STATUS_SUCCESS;
}

SIZE_T ParagonXcursorEncodeSingle(uint8_t *out_buf, SIZE_T out_cap,
                                  uint32_t nominal_size,
                                  uint32_t width, uint32_t height,
                                  uint32_t xhot, uint32_t yhot,
                                  uint32_t delay_ms,
                                  const uint32_t *argb_pixels) {
    if (!out_buf || !argb_pixels || width == 0U || height == 0U ||
        width > PARAGON_XCURSOR_MAX_DIM || height > PARAGON_XCURSOR_MAX_DIM ||
        xhot >= width || yhot >= height) {
        return 0U;
    }
    SIZE_T px_count = (SIZE_T)width * (SIZE_T)height;
    SIZE_T total    = 16U + 12U + 36U + px_count * 4U;
    if (out_cap < total) return 0U;

    /* File header */
    xc_wr32(out_buf + 0U, PARAGON_XCURSOR_MAGIC);
    xc_wr32(out_buf + 4U, 16U);
    xc_wr32(out_buf + 8U, 0x00010000U);
    xc_wr32(out_buf + 12U, 1U);

    /* Single TOC entry pointing to offset 28 */
    xc_wr32(out_buf + 16U, PARAGON_XCURSOR_TYPE_IMAGE);
    xc_wr32(out_buf + 20U, nominal_size ? nominal_size : width);
    xc_wr32(out_buf + 24U, 28U);

    /* Image chunk header */
    uint8_t *ch = out_buf + 28U;
    xc_wr32(ch + 0U, 36U);
    xc_wr32(ch + 4U, PARAGON_XCURSOR_TYPE_IMAGE);
    xc_wr32(ch + 8U, nominal_size ? nominal_size : width);
    xc_wr32(ch + 12U, 1U);
    xc_wr32(ch + 16U, width);
    xc_wr32(ch + 20U, height);
    xc_wr32(ch + 24U, xhot);
    xc_wr32(ch + 28U, yhot);
    xc_wr32(ch + 32U, delay_ms);

    uint8_t *dst_px = ch + 36U;
    for (SIZE_T p = 0U; p < px_count; ++p) {
        xc_wr32(dst_px + p * 4U, argb_pixels[p]);
    }
    return total;
}
