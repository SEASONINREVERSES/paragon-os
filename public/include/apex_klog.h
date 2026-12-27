#ifndef APEX_KLOG_H
#define APEX_KLOG_H

#include "apex_types.h"

/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — Kernel Telemetry Ring Buffer (klog64)
 *
 * - Static 256 KiB non-paged .bss ring buffer initialized before M65 VM/heap
 *   setup; strictly zero ExAllocatePool / heap allocations.
 * - IRQ-disabled spinlock safe at every IRQL (PASSIVE, DISPATCH, DIRQL, NMI).
 * - Overwrite-oldest semantics on burst overflow, incrementing dropped_count.
 * - Locked fixed-width APEX_KLOG_RECORD ABI shared by Ring 0, KLOG.EXE, and
 *   v0.5.4 PRGNMON.EXE.
 * ============================================================================ */

#define APEX_KLOG_TAG_MAX        12U
#define APEX_KLOG_TEXT_MAX       192U
#define APEX_KLOG_RECORD_SIZE    256U
#define APEX_KLOG_RING_BYTES     (256U * 1024U)
#define APEX_KLOG_CAPACITY       (APEX_KLOG_RING_BYTES / APEX_KLOG_RECORD_SIZE) /* 1024 records */
#define APEX_KLOG_CRASH_TAIL_MAX (16U * 1024U)

/* Severity / Phase Levels */
#define APEX_KLOG_LVL_DEBUG      0U
#define APEX_KLOG_LVL_INFO       1U
#define APEX_KLOG_LVL_OK         2U
#define APEX_KLOG_LVL_WARN       3U
#define APEX_KLOG_LVL_ERROR      4U
#define APEX_KLOG_LVL_FATAL      5U

/* Locked fixed-width telemetry record (exact 256 bytes) */
typedef struct _APEX_KLOG_RECORD {
    uint64_t seq_id;
    uint32_t boot_ms;
    uint8_t  irql;
    uint8_t  level;
    uint16_t flags;
    uint32_t pid;
    uint32_t tid;
    char     tag[APEX_KLOG_TAG_MAX];
    char     text[APEX_KLOG_TEXT_MAX];
    uint8_t  reserved[28];
} APEX_KLOG_RECORD;

/* Syscall / NtQueryKlogRecords request & output metadata */
typedef struct _APEX_KLOG_QUERY_REQ {
    uint64_t CursorSeq;      /* in: last seen seq_id (0 = start from oldest available) */
    uint32_t WaitTimeoutMs;  /* in: 0 = non-blocking, >0 = wait up to N ms for new record */
    uint32_t ReturnedCount;  /* out: number of records written to out_buf */
    uint64_t NextSeq;        /* out: next cursor seq_id */
    uint64_t DroppedCount;   /* out: cumulative overwritten records */
    uint64_t TotalWritten;   /* out: cumulative records ever written */
} APEX_KLOG_QUERY_REQ;

/* Boot-log persistence paths */
#define APEX_NTBTLOG_PATH        "\\APEX\\NTBTLOG.TXT"
#define APEX_NTBTLOG_OLD_PATH    "\\APEX\\NTBTLOG.OLD"

/* Public Kernel + Host API */
void     KlogInitialize(void);
void     KlogSetVerboseBoot(BOOLEAN enabled);
BOOLEAN  KlogIsVerboseBoot(void);

/* Structured write (safe at any IRQL, zero heap allocations) */
void     KlogWrite(uint8_t level, const char *tag, uint32_t pid, uint32_t tid, const char *text);

/* Line-buffered capture hooked from Hal64PutChar (never alters COM1 output) */
void     KlogFeedSerialChar(char c);

/* Read-only cursor query (safe for Ring 3 syscall & in-kernel replay) */
NTSTATUS KlogQueryRecords(uint64_t cursor_seq,
                          APEX_KLOG_RECORD *out_buf,
                          uint32_t max_count,
                          uint64_t *out_next_seq,
                          uint64_t *out_dropped,
                          uint32_t *out_count);

uint64_t KlogGetLatestSeq(void);
uint64_t KlogGetDroppedCount(void);
uint64_t KlogGetTotalWritten(void);
uint32_t KlogGetBootMs(void);

/* Crash-dump tail capture: copies trailing <=16 KiB formatted text from static .bss ring */
void     KlogCopyCrashTail(uint8_t *dst, uint32_t dst_cap, uint32_t *out_bytes);

/* Post-mount boot log flush: rotates NTBTLOG.TXT -> NTBTLOG.OLD and writes current boot log */
#ifndef APEX_HOST_BUILD
NTSTATUS KlogFlushBootLogToDisk(void);
void     KlogDumpSerialSummary(uint32_t max_lines);
#endif

#endif /* APEX_KLOG_H */
