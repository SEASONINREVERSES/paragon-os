#ifndef APEX_FBCON_H
#define APEX_FBCON_H

#include "apex_types.h"
#include "apex_klog.h"

/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — RAM-Buffered Verbose Boot Console (fbcon)
 *
 * - Pixel-mode 8x16 monospace cell grid + RAM 32-bpp row shadow surface.
 * - Strictly zero VRAM readbacks; sequential write-only LFB flushes via
 *   VideoPresentRect; completely decoupled from win32k.sys locks.
 * - Supports apex_verbose=1 (/SOS) and Esc/Tab live splash-to-console replay.
 * ============================================================================ */

#define FBCON_CELL_W        8U
#define FBCON_CELL_H        16U
#define FBCON_MAX_COLS      160U
#define FBCON_MAX_ROWS      60U
#define FBCON_HEADER_ROWS   2U

typedef struct _FBCON_STATS {
    BOOLEAN  Active;
    uint32_t Width;
    uint32_t Height;
    uint32_t Cols;
    uint32_t Rows;
    uint32_t RecordsRendered;
    uint32_t ScrollCount;
    uint32_t FlushCount;
    uint32_t VramReadbacks; /* Always 0 by design */
} FBCON_STATS;

void    FbconInitialize(const char *fw_name, const char *fb_name,
                        uint32_t width, uint32_t height, uint32_t mem_mb);
void    FbconDeactivate(void);
BOOLEAN FbconIsActive(void);
void    FbconAppendRecord(const APEX_KLOG_RECORD *rec);
void    FbconFlush(void);
void    FbconReplayFromKlog(void);
void    FbconGetStats(FBCON_STATS *out_stats);
/* M72: Lock-free read-only hang dump (zero heap alloc, zero win32k locks) */
uint32_t FbconHangDumpLastKlog(uint32_t max_lines);

#ifdef APEX_HOST_BUILD
void    FbconHostAttachSurface(uint32_t *ram_lfb, uint32_t width, uint32_t height);
#endif

#endif /* APEX_FBCON_H */
