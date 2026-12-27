#ifndef PARAGON_XCURSOR_H
#define PARAGON_XCURSOR_H

#include "apex_types.h"

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AU)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND              ((NTSTATUS)0xC0000225U)
#endif
#ifndef STATUS_NO_MORE_ENTRIES
#define STATUS_NO_MORE_ENTRIES        ((NTSTATUS)0x8000001AU)
#endif
#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023U)
#endif

/* ============================================================================
 * Paragon OS Milestone 69 — Standalone Xcursor Binary Parser (Clean MIT)
 * Zero X11 dependencies; strict bounds and integer-overflow validation.
 * Parses Xcursor TOC headers, selects closest nominal cursor size (24/32/48px),
 * and extracts premultiplied 32-bpp ARGB frames, hotspots, and delays.
 * ============================================================================ */

#define PARAGON_XCURSOR_MAGIC        0x72756358U /* "Xcur" little-endian */
#define PARAGON_XCURSOR_TYPE_IMAGE   0xFFFD0002U
#define PARAGON_XCURSOR_MAX_FRAMES   32U
#define PARAGON_XCURSOR_MAX_DIM      128U

typedef struct _PARAGON_XCURSOR_FRAME {
    uint32_t  Width;
    uint32_t  Height;
    uint32_t  HotspotX;
    uint32_t  HotspotY;
    uint32_t  DelayMs;
    uint32_t *Pixels; /* Premultiplied 32-bpp ARGB (Width * Height entries) */
} PARAGON_XCURSOR_FRAME;

typedef struct _PARAGON_XCURSOR_IMAGE {
    uint32_t              NominalSize;
    uint32_t              FrameCount;
    PARAGON_XCURSOR_FRAME Frames[PARAGON_XCURSOR_MAX_FRAMES];
} PARAGON_XCURSOR_IMAGE;

/* Parse an Xcursor binary buffer, selecting the closest nominal size to target_size.
 * Caller releases frame pixel buffers via ParagonXcursorFree(). */
NTSTATUS ParagonXcursorParse(const uint8_t *buf, SIZE_T buf_len,
                             uint32_t target_size,
                             PARAGON_XCURSOR_IMAGE *out_img);

void     ParagonXcursorFree(PARAGON_XCURSOR_IMAGE *img);

/* Helper for tests/tools: build a minimal valid Xcursor binary into out_buf.
 * Returns total bytes written, or 0 on error/insufficient capacity. */
SIZE_T   ParagonXcursorEncodeSingle(uint8_t *out_buf, SIZE_T out_cap,
                                    uint32_t nominal_size,
                                    uint32_t width, uint32_t height,
                                    uint32_t xhot, uint32_t yhot,
                                    uint32_t delay_ms,
                                    const uint32_t *argb_pixels);

#endif /* PARAGON_XCURSOR_H */
