/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — Ring 3 Kernel Telemetry Console (KLOG.EXE)
 *
 * Reads the Ring 0 non-paged klog64 ring buffer via NtQueryKlogRecords
 * (SYSCALL64_KLOG_QUERY) and live MM/Pool/Exec/RDTSC snapshots via
 * sys_sysmon.c without touching COM1 CI markers.
 *
 * Usage:
 *   KLOG.EXE --boot [--tag T1,T2] [--min-level debug|info|ok|warn|error|fatal]
 *   KLOG.EXE -f [--tag T1,T2] [--min-level LVL] [--stats MS] [--max-iters N]
 *   KLOG.EXE --stats MS [--once] [--max-iters N]
 * ============================================================================ */
#include <stdint.h>
#include <stddef.h>

#define SYSCALL64_SYSMON_SNAPSHOT      0x2020ULL
#define SYSCALL64_KLOG_QUERY           0x2026ULL
#define SYSCALL64_SYSMON_POOL_TAGS     0x2028ULL
#define SYSCALL64_MM_QUERY_STATS       0x2049ULL
#define SYSCALL64_M66_QUERY_EXEC_STATS 0x2056ULL

#define APEX_KLOG_TAG_MAX              12U
#define APEX_KLOG_TEXT_MAX             192U
#define APEX_KLOG_LVL_DEBUG            0U
#define APEX_KLOG_LVL_INFO             1U
#define APEX_KLOG_LVL_OK               2U
#define APEX_KLOG_LVL_WARN             3U
#define APEX_KLOG_LVL_ERROR            4U
#define APEX_KLOG_LVL_FATAL            5U

#define STD_OUTPUT_HANDLE              ((uint32_t)-11)

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef int32_t  NTSTATUS;

__declspec(dllimport) HANDLE __stdcall GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   __stdcall WriteFile(HANDLE hFile, const void *buf, DWORD nBytes, DWORD *nWritten, void *ov);
__declspec(dllimport) const char * __stdcall GetCommandLineA(void);
__declspec(dllimport) void   __stdcall Sleep(DWORD dwMilliseconds);
__declspec(dllimport) void   __stdcall ExitProcess(DWORD uExitCode);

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

typedef struct _APEX_KLOG_QUERY_REQ {
    uint64_t CursorSeq;
    uint32_t WaitTimeoutMs;
    uint32_t ReturnedCount;
    uint64_t NextSeq;
    uint64_t DroppedCount;
    uint64_t TotalWritten;
} APEX_KLOG_QUERY_REQ;

typedef struct _APEX_SYSMON_SNAPSHOT {
    uint64_t UptimeTicks;
    uint64_t TotalRamBytes;
    uint64_t ActivePfnPages;
    uint64_t PoolTotalBytes;
    uint64_t PoolUsedBytes;
    uint64_t PoolFreeBytes;
    uint32_t ActivePoolAllocs;
    uint32_t ProcessCount;
    uint32_t ThreadCount;
    uint32_t ShellExecCount;
} APEX_SYSMON_SNAPSHOT;

typedef struct _APEX_MM_PFN_STATS {
    uint64_t TotalPages;
    uint64_t FreePages;
    uint64_t ZeroedPages;
    uint64_t ActivePages;
    uint64_t StandbyPages;
    uint64_t AllocatedTotal;
    uint64_t FreedTotal;
    uint64_t StandbyReclaimed;
    uint64_t CommitChargePages;
    uint64_t CommitLimitPages;
    uint64_t ProcessWorkingSetPages;
    uint64_t ProcessPrivatePages;
    uint64_t DemandZeroFaults;
    uint64_t GuardPageFaults;
    uint64_t CowFaults;
    uint64_t ActiveVads;
    uint64_t ActiveSections;
} APEX_MM_PFN_STATS;

typedef struct _M66_EXEC_STATS {
    uint64_t TotalTsc;
    uint64_t InterruptCycles;
    uint64_t DpcCycles;
    uint64_t ThreadCycles;
    uint64_t ContextSwitches;
    uint64_t PriorityBoosts;
    uint64_t PriorityDecays;
    uint64_t ActiveIocps;
    uint64_t IocpPacketsPosted;
    uint64_t IocpPacketsDequeued;
    uint64_t IocpBypassedByEventBit;
    uint64_t CancelledSyncIos;
    uint64_t IoTimerExpirations;
    uint64_t WdmActiveDevices;
    uint64_t VerifierFaultsCaught;
    uint64_t VerifierOomInjected;
    uint64_t LoaderHintHits;
    uint64_t LoaderHintMisses;
} M66_EXEC_STATS;

typedef struct _APEX_POOL_TAG_ENTRY {
    uint32_t Tag;
    char     TagStr[8];
    uint32_t Allocs;
    uint32_t Frees;
    uint64_t BytesInUse;
    uint64_t PeakBytes;
} APEX_POOL_TAG_ENTRY;

static inline uint64_t apex_syscall3(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2) {
    uint64_t ret;
    register uint64_t r10 __asm__("r10") = a0;
    register uint64_t rdx __asm__("rdx") = a1;
    register uint64_t r8  __asm__("r8")  = a2;
    __asm__ __volatile__ (
        "syscall"
        : "=a"(ret)
        : "a"(num), "r"(r10), "r"(rdx), "r"(r8)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static HANDLE g_Out = NULL;

static void out_write(const char *s, uint32_t len) {
    if (!g_Out || !s || len == 0U) return;
    DWORD wr = 0U;
    (void)WriteFile(g_Out, s, len, &wr, NULL);
}

static void out_puts(const char *s) {
    if (!s) return;
    uint32_t n = 0U;
    while (s[n]) n++;
    out_write(s, n);
}

static void out_u64(uint64_t v) {
    char buf[24];
    uint32_t n = 0U;
    if (v == 0ULL) {
        buf[n++] = '0';
    } else {
        while (v > 0ULL && n < 23U) {
            buf[n++] = (char)('0' + (v % 10ULL));
            v /= 10ULL;
        }
    }
    char rev[24];
    for (uint32_t i = 0U; i < n; ++i) rev[i] = buf[n - 1U - i];
    out_write(rev, n);
}

static int ci_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = *a++, cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static uint32_t parse_u32(const char *s) {
    uint32_t v = 0U;
    if (!s) return 0U;
    while (*s >= '0' && *s <= '9') {
        v = v * 10U + (uint32_t)(*s - '0');
        s++;
    }
    return v;
}

static uint8_t parse_level(const char *s) {
    if (ci_eq(s, "debug") || ci_eq(s, "dbg") || ci_eq(s, "0")) return APEX_KLOG_LVL_DEBUG;
    if (ci_eq(s, "info")  || ci_eq(s, "1")) return APEX_KLOG_LVL_INFO;
    if (ci_eq(s, "ok")    || ci_eq(s, "2")) return APEX_KLOG_LVL_OK;
    if (ci_eq(s, "warn")  || ci_eq(s, "warning") || ci_eq(s, "3")) return APEX_KLOG_LVL_WARN;
    if (ci_eq(s, "error") || ci_eq(s, "err") || ci_eq(s, "fail") || ci_eq(s, "4")) return APEX_KLOG_LVL_ERROR;
    if (ci_eq(s, "fatal") || ci_eq(s, "5")) return APEX_KLOG_LVL_FATAL;
    return APEX_KLOG_LVL_DEBUG;
}

static const char *level_name(uint8_t lvl) {
    switch (lvl) {
        case APEX_KLOG_LVL_DEBUG: return "DBG ";
        case APEX_KLOG_LVL_OK:    return " OK ";
        case APEX_KLOG_LVL_WARN:  return "WARN";
        case APEX_KLOG_LVL_ERROR: return "FAIL";
        case APEX_KLOG_LVL_FATAL: return "FATL";
        default:                  return "INFO";
    }
}

static int tag_matches_filter(const char *tag, const char *filter_csv) {
    if (!filter_csv || !filter_csv[0]) return 1;
    const char *p = filter_csv;
    while (*p) {
        char tok[32];
        uint32_t ti = 0U;
        while (*p && *p != ',' && ti + 1U < sizeof(tok)) {
            tok[ti++] = *p++;
        }
        tok[ti] = '\0';
        if (*p == ',') p++;
        if (ti > 0U && ci_eq(tag, tok)) return 1;
    }
    return 0;
}

static void print_record(const APEX_KLOG_RECORD *r) {
    out_puts("#"); out_u64(r->seq_id);
    out_puts(" ["); out_u64((uint64_t)r->boot_ms); out_puts("ms][");
    out_puts(level_name(r->level));
    out_puts("]["); out_puts(r->tag);
    out_puts("] "); out_puts(r->text);
    out_puts("\n");
}

static void print_stats_snapshot(void) {
    APEX_SYSMON_SNAPSHOT snap;
    APEX_MM_PFN_STATS    mm;
    M66_EXEC_STATS       ex;
    APEX_POOL_TAG_ENTRY  tags[16];
    uint32_t             tag_cnt = 0U;

    for (size_t i = 0; i < sizeof(snap); ++i) ((uint8_t *)&snap)[i] = 0U;
    for (size_t i = 0; i < sizeof(mm); ++i)   ((uint8_t *)&mm)[i]   = 0U;
    for (size_t i = 0; i < sizeof(ex); ++i)   ((uint8_t *)&ex)[i]   = 0U;

    (void)apex_syscall3(SYSCALL64_SYSMON_SNAPSHOT, (uint64_t)(uintptr_t)&snap, 0ULL, 0ULL);
    (void)apex_syscall3(SYSCALL64_MM_QUERY_STATS, (uint64_t)(uintptr_t)&mm, 0ULL, 0ULL);
    (void)apex_syscall3(SYSCALL64_M66_QUERY_EXEC_STATS, (uint64_t)(uintptr_t)&ex, 0ULL, 0ULL);
    (void)apex_syscall3(SYSCALL64_SYSMON_POOL_TAGS, (uint64_t)(uintptr_t)tags, 16ULL, (uint64_t)(uintptr_t)&tag_cnt);

    uint64_t total_cyc = ex.InterruptCycles + ex.DpcCycles + ex.ThreadCycles;
    uint64_t irq_pct   = (total_cyc > 0ULL) ? ((ex.InterruptCycles * 100ULL) / total_cyc) : 0ULL;
    uint64_t dpc_pct   = (total_cyc > 0ULL) ? ((ex.DpcCycles * 100ULL) / total_cyc) : 0ULL;
    uint64_t thr_pct   = (total_cyc > 0ULL) ? ((ex.ThreadCycles * 100ULL) / total_cyc) : 0ULL;

    out_puts("[KLOG_STATS] mm_active_pfn="); out_u64(mm.ActivePages);
    out_puts(" mm_free_pfn="); out_u64(mm.FreePages);
    out_puts(" vads="); out_u64(mm.ActiveVads);
    out_puts(" pool_used="); out_u64(snap.PoolUsedBytes);
    out_puts(" pool_allocs="); out_u64((uint64_t)snap.ActivePoolAllocs);
    out_puts(" procs="); out_u64((uint64_t)snap.ProcessCount);
    out_puts(" ctx_sw="); out_u64(ex.ContextSwitches);
    out_puts(" cpu_thr_pct="); out_u64(thr_pct);
    out_puts(" irq_pct="); out_u64(irq_pct);
    out_puts(" dpc_pct="); out_u64(dpc_pct);
    out_puts(" pool_tags="); out_u64((uint64_t)tag_cnt);
    out_puts("\n");

    uint32_t show_tags = (tag_cnt > 5U) ? 5U : tag_cnt;
    for (uint32_t i = 0U; i < show_tags; ++i) {
        out_puts("  [POOL_TAG] tag="); out_puts(tags[i].TagStr);
        out_puts(" allocs="); out_u64((uint64_t)tags[i].Allocs);
        out_puts(" frees="); out_u64((uint64_t)tags[i].Frees);
        out_puts(" bytes="); out_u64(tags[i].BytesInUse);
        out_puts(" peak="); out_u64(tags[i].PeakBytes);
        out_puts("\n");
    }
}

static uint32_t split_cmdline(const char *cmd, char argv_buf[][64], uint32_t max_args) {
    uint32_t argc = 0U;
    if (!cmd) return 0U;
    const char *p = cmd;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        uint32_t len = 0U;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && len + 1U < 64U) argv_buf[argc][len++] = *p++;
            if (*p == '"') p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && len + 1U < 64U) argv_buf[argc][len++] = *p++;
        }
        argv_buf[argc][len] = '\0';
        argc++;
    }
    return argc;
}

void mainCRTStartup(void) {
    g_Out = GetStdHandle(STD_OUTPUT_HANDLE);

    char args[16][64];
    uint32_t argc = split_cmdline(GetCommandLineA(), args, 16U);

    int      opt_boot      = 0;
    int      opt_follow    = 0;
    int      opt_once      = 0;
    uint32_t opt_stats_ms  = 0U;
    uint32_t opt_max_iters = 0U;
    uint8_t  opt_min_lvl   = APEX_KLOG_LVL_DEBUG;
    const char *opt_tags   = NULL;

    for (uint32_t i = 1U; i < argc; ++i) {
        if (ci_eq(args[i], "--boot")) {
            opt_boot = 1;
        } else if (ci_eq(args[i], "-f") || ci_eq(args[i], "--follow")) {
            opt_follow = 1;
        } else if (ci_eq(args[i], "--once")) {
            opt_once = 1;
        } else if (ci_eq(args[i], "--tag") && i + 1U < argc) {
            opt_tags = args[++i];
        } else if (ci_eq(args[i], "--min-level") && i + 1U < argc) {
            opt_min_lvl = parse_level(args[++i]);
        } else if (ci_eq(args[i], "--stats") && i + 1U < argc) {
            opt_stats_ms = parse_u32(args[++i]);
            if (opt_stats_ms == 0U) opt_stats_ms = 1000U;
        } else if (ci_eq(args[i], "--max-iters") && i + 1U < argc) {
            opt_max_iters = parse_u32(args[++i]);
        } else if (ci_eq(args[i], "--help") || ci_eq(args[i], "-h")) {
            out_puts("Paragon OS KLOG.EXE — Kernel Telemetry Console\n");
            out_puts("Usage: KLOG.EXE [--boot] [-f] [--tag T1,T2] [--min-level LVL] [--stats MS] [--max-iters N]\n");
            ExitProcess(0U);
        }
    }

    /* Default to --boot dump if neither -f nor --stats was given */
    if (!opt_boot && !opt_follow && opt_stats_ms == 0U) {
        opt_boot = 1;
    }

    APEX_KLOG_RECORD batch[32];
    APEX_KLOG_QUERY_REQ req;
    uint64_t cursor = 0ULL;
    uint64_t printed = 0ULL;
    uint64_t dropped = 0ULL;

    if (opt_boot || opt_follow) {
        for (;;) {
            req.CursorSeq     = cursor;
            req.WaitTimeoutMs = 0U;
            req.ReturnedCount = 0U;
            req.NextSeq       = cursor;
            req.DroppedCount  = 0ULL;
            req.TotalWritten  = 0ULL;
            uint64_t st = apex_syscall3(SYSCALL64_KLOG_QUERY,
                                        (uint64_t)(uintptr_t)&req,
                                        (uint64_t)(uintptr_t)batch,
                                        32ULL);
            if (st != 0ULL || req.ReturnedCount == 0U) {
                dropped = req.DroppedCount;
                break;
            }
            for (uint32_t i = 0U; i < req.ReturnedCount; ++i) {
                if (batch[i].level >= opt_min_lvl && tag_matches_filter(batch[i].tag, opt_tags)) {
                    print_record(&batch[i]);
                    printed++;
                }
            }
            cursor  = req.NextSeq;
            dropped = req.DroppedCount;
            if (req.ReturnedCount < 32U) break;
        }
    }

    if (opt_stats_ms > 0U) {
        print_stats_snapshot();
    }

    if (opt_follow && !opt_once) {
        uint32_t max_loops = (opt_max_iters > 0U) ? opt_max_iters : 3U;
        uint32_t wait_ms = (opt_stats_ms > 0U && opt_stats_ms < 500U) ? opt_stats_ms : 100U;
        for (uint32_t iter = 0U; iter < max_loops; ++iter) {
            req.CursorSeq     = cursor;
            req.WaitTimeoutMs = wait_ms;
            req.ReturnedCount = 0U;
            req.NextSeq       = cursor;
            req.DroppedCount  = 0ULL;
            req.TotalWritten  = 0ULL;
            uint64_t st = apex_syscall3(SYSCALL64_KLOG_QUERY,
                                        (uint64_t)(uintptr_t)&req,
                                        (uint64_t)(uintptr_t)batch,
                                        32ULL);
            if (st == 0ULL && req.ReturnedCount > 0U) {
                for (uint32_t i = 0U; i < req.ReturnedCount; ++i) {
                    if (batch[i].level >= opt_min_lvl && tag_matches_filter(batch[i].tag, opt_tags)) {
                        print_record(&batch[i]);
                        printed++;
                    }
                }
                cursor  = req.NextSeq;
                dropped = req.DroppedCount;
            }
            if (opt_stats_ms > 0U) {
                print_stats_snapshot();
            }
        }
    }

    out_puts("[KLOG] DONE printed="); out_u64(printed);
    out_puts(" dropped="); out_u64(dropped);
    out_puts(" next_seq="); out_u64(cursor);
    out_puts("\n");
    ExitProcess(0U);
}
