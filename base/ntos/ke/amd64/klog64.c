/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — Kernel Telemetry Ring Buffer (klog64.c)
 *
 * - 256 KiB static non-paged .bss ring buffer (1024 x 256-byte records).
 * - Zero ExAllocatePool / heap allocations.
 * - IRQ-disabled atomic spinlock safe at PASSIVE, DISPATCH, DIRQL, and NMI.
 * - Compiles cleanly for Ring 0 amd64 (-mno-sse -mno-mmx -mno-avx -Werror)
 *   and host ASan/UBSan (-DAPEX_HOST_BUILD).
 * ============================================================================ */
#include "apex_klog.h"
#include "apex_fbcon.h"

#ifndef APEX_HOST_BUILD
#include "arch/amd64/apex_arch64.h"
#include "apex_ke.h"
#include "apex_io.h"
#include "apex_drv.h"
#endif

typedef char apex_klog_record_size_check[(sizeof(APEX_KLOG_RECORD) == APEX_KLOG_RECORD_SIZE) ? 1 : -1];

/* Static 256 KiB non-paged .bss ring buffer */
static APEX_KLOG_RECORD g_KlogRing[APEX_KLOG_CAPACITY];
static uint64_t         g_KlogNextSeq      = 1ULL;
static uint64_t         g_KlogDroppedCount = 0ULL;
static uint64_t         g_KlogTotalWritten = 0ULL;
static volatile uint32_t g_KlogLock        = 0U;
static volatile uint32_t g_KlogInHook      = 0U;
static BOOLEAN          g_KlogInitialized  = FALSE;
static BOOLEAN          g_KlogVerboseBoot  = FALSE;

/* Static line assembler for Hal64PutChar capture (zero heap) */
static char             g_KlogLineBuf[APEX_KLOG_TEXT_MAX];
static uint32_t         g_KlogLineLen      = 0U;

/* Static scratch buffer for post-mount NTBTLOG.TXT flush (zero heap) */
#ifndef APEX_HOST_BUILD
static uint8_t          g_KlogFlushBuf[32U * 1024U];
#endif

#ifdef APEX_HOST_BUILD
__attribute__((weak)) BOOLEAN FbconIsActive(void) { return FALSE; }
__attribute__((weak)) void FbconAppendRecord(const APEX_KLOG_RECORD *rec) { (void)rec; }
static uint32_t g_HostMockBootMs = 0U;
static uint8_t  g_HostMockIrql   = 0U;
void KlogHostSetMockClock(uint32_t ms, uint8_t irql) {
    g_HostMockBootMs = ms;
    g_HostMockIrql   = irql;
}
#endif

static uint64_t klog_lock_irqsave(void) {
#ifdef APEX_HOST_BUILD
    return 0ULL;
#else
    uint64_t rflags = 0ULL;
    __asm__ __volatile__ ("pushfq; popq %0; cli" : "=r"(rflags) :: "memory");
    while (__atomic_exchange_n(&g_KlogLock, 1U, __ATOMIC_ACQUIRE) != 0U) {
        __asm__ __volatile__ ("pause");
    }
    return rflags;
#endif
}

static void klog_unlock_irqrestore(uint64_t rflags) {
#ifdef APEX_HOST_BUILD
    (void)rflags;
#else
    __atomic_store_n(&g_KlogLock, 0U, __ATOMIC_RELEASE);
    if (rflags & (1ULL << 9)) {
        __asm__ __volatile__ ("sti" ::: "memory");
    }
#endif
}

static void klog_zero(void *dst, SIZE_T n) {
    uint8_t *p = (uint8_t *)dst;
    for (SIZE_T i = 0U; i < n; ++i) p[i] = 0U;
}

static uint32_t klog_str_len(const char *s) {
    if (!s) return 0U;
    uint32_t n = 0U;
    while (s[n] != '\0') n++;
    return n;
}

static void klog_copy_str(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0U) return;
    uint32_t i = 0U;
    if (src) {
        while (i + 1U < cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static BOOLEAN klog_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return FALSE;
    uint32_t nlen = klog_str_len(needle);
    for (uint32_t i = 0U; hay[i] != '\0'; ++i) {
        uint32_t j = 0U;
        while (j < nlen && hay[i + j] != '\0') {
            char a = hay[i + j];
            char b = needle[j];
            if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
            if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
            if (a != b) break;
            j++;
        }
        if (j == nlen) return TRUE;
    }
    return FALSE;
}

uint32_t KlogGetBootMs(void) {
#ifdef APEX_HOST_BUILD
    return g_HostMockBootMs;
#else
    PKPCR64 pcr = KeGetPcr64();
    if (!pcr) return 0U;
    /* PIT runs at 100 Hz early and 200 Hz after subsystem init; 5 ms/tick approximation */
    return (uint32_t)(pcr->TickCount * 5ULL);
#endif
}

static uint8_t klog_get_irql(void) {
#ifdef APEX_HOST_BUILD
    return g_HostMockIrql;
#else
    uint64_t cr8 = 0ULL;
    __asm__ __volatile__ ("movq %%cr8, %0" : "=r"(cr8));
    return (uint8_t)(cr8 & 0x0FU);
#endif
}

void KlogInitialize(void) {
    uint64_t rf = klog_lock_irqsave();
    klog_zero(g_KlogRing, sizeof(g_KlogRing));
    g_KlogNextSeq      = 1ULL;
    g_KlogDroppedCount = 0ULL;
    g_KlogTotalWritten = 0ULL;
    g_KlogLineLen      = 0U;
    g_KlogLineBuf[0]   = '\0';
    g_KlogInitialized  = TRUE;
    klog_unlock_irqrestore(rf);
}

void KlogSetVerboseBoot(BOOLEAN enabled) {
    g_KlogVerboseBoot = enabled ? TRUE : FALSE;
}

BOOLEAN KlogIsVerboseBoot(void) {
    return g_KlogVerboseBoot;
}

static uint8_t klog_classify_level(const char *tag, const char *text) {
    if (klog_contains_ci(text, "BUGCHECK") || klog_contains_ci(text, "PANIC") ||
        klog_contains_ci(text, "FATAL")) {
        return APEX_KLOG_LVL_FATAL;
    }
    if (klog_contains_ci(text, "FAIL") || klog_contains_ci(text, "ERROR") ||
        klog_contains_ci(tag, "CRASH") || klog_contains_ci(tag, "ERR")) {
        return APEX_KLOG_LVL_ERROR;
    }
    if (klog_contains_ci(text, "WARN") || klog_contains_ci(text, "MISSING") ||
        klog_contains_ci(text, "FALLBACK")) {
        return APEX_KLOG_LVL_WARN;
    }
    if (klog_contains_ci(text, "PASS") || klog_contains_ci(text, "READY") ||
        klog_contains_ci(text, "VERIFIED") || klog_contains_ci(text, " OK")) {
        return APEX_KLOG_LVL_OK;
    }
    return APEX_KLOG_LVL_INFO;
}

static void klog_commit_locked(uint8_t level, const char *tag, uint32_t pid, uint32_t tid,
                               const char *text, APEX_KLOG_RECORD *out_copy) {
    if (!g_KlogInitialized) {
        g_KlogNextSeq = 1ULL;
        g_KlogDroppedCount = 0ULL;
        g_KlogTotalWritten = 0ULL;
        g_KlogInitialized = TRUE;
    }

    uint64_t seq = g_KlogNextSeq++;
    uint32_t slot = (uint32_t)((seq - 1ULL) & (APEX_KLOG_CAPACITY - 1U));
    if (g_KlogTotalWritten >= APEX_KLOG_CAPACITY) {
        g_KlogDroppedCount++;
    }
    g_KlogTotalWritten++;

    APEX_KLOG_RECORD *rec = &g_KlogRing[slot];
    klog_zero(rec, sizeof(*rec));
    rec->seq_id  = seq;
    rec->boot_ms = KlogGetBootMs();
    rec->irql    = klog_get_irql();
    rec->level   = level;
    rec->flags   = 0U;
    rec->pid     = pid;
    rec->tid     = tid;
    klog_copy_str(rec->tag, APEX_KLOG_TAG_MAX, (tag && tag[0]) ? tag : "KERNEL");
    klog_copy_str(rec->text, APEX_KLOG_TEXT_MAX, text ? text : "");

    if (out_copy) *out_copy = *rec;
}

void KlogWrite(uint8_t level, const char *tag, uint32_t pid, uint32_t tid, const char *text) {
    if (!text) return;
    APEX_KLOG_RECORD rec_copy;
    uint64_t rf = klog_lock_irqsave();
    klog_commit_locked(level, tag, pid, tid, text, &rec_copy);
    klog_unlock_irqrestore(rf);

    if (FbconIsActive()) {
        FbconAppendRecord(&rec_copy);
    }
}

static void klog_parse_and_commit_line(const char *line) {
    if (!line || line[0] == '\0') return;
    /* Skip decorative separator-only lines like "========" */
    BOOLEAN all_sep = TRUE;
    for (uint32_t i = 0U; line[i] != '\0'; ++i) {
        if (line[i] != '=' && line[i] != '-' && line[i] != ' ' && line[i] != '\t') {
            all_sep = FALSE;
            break;
        }
    }
    if (all_sep) return;

    char tag[APEX_KLOG_TAG_MAX];
    const char *body = line;
    tag[0] = '\0';

    /* Skip leading spaces */
    while (*body == ' ' || *body == '\t') body++;

    if (*body == '[') {
        const char *p = body + 1;
        uint32_t ti = 0U;
        while (*p && *p != ']' && ti + 1U < APEX_KLOG_TAG_MAX) {
            tag[ti++] = *p++;
        }
        tag[ti] = '\0';
        while (*p && *p != ']') p++;
        if (*p == ']') {
            p++;
            while (*p == ' ') p++;
            body = p;
        } else {
            tag[0] = '\0';
        }
    }
    if (tag[0] == '\0') {
        klog_copy_str(tag, sizeof(tag), "KERNEL");
    }

    uint8_t lvl = klog_classify_level(tag, body);
    KlogWrite(lvl, tag, 4U, 0U, body);
}

void KlogFeedSerialChar(char c) {
    if (c == '\r') return;
    if (__atomic_exchange_n(&g_KlogInHook, 1U, __ATOMIC_ACQUIRE) != 0U) {
        return;
    }

    if (c == '\n') {
        char line_copy[APEX_KLOG_TEXT_MAX];
        uint32_t len = g_KlogLineLen;
        if (len >= APEX_KLOG_TEXT_MAX) len = APEX_KLOG_TEXT_MAX - 1U;
        for (uint32_t i = 0U; i < len; ++i) line_copy[i] = g_KlogLineBuf[i];
        line_copy[len] = '\0';
        g_KlogLineLen = 0U;
        g_KlogLineBuf[0] = '\0';
        __atomic_store_n(&g_KlogInHook, 0U, __ATOMIC_RELEASE);
        if (len > 0U) {
            klog_parse_and_commit_line(line_copy);
        }
        return;
    }

    if (g_KlogLineLen + 1U < APEX_KLOG_TEXT_MAX) {
        g_KlogLineBuf[g_KlogLineLen++] = c;
        g_KlogLineBuf[g_KlogLineLen]   = '\0';
    }
    __atomic_store_n(&g_KlogInHook, 0U, __ATOMIC_RELEASE);
}

NTSTATUS KlogQueryRecords(uint64_t cursor_seq,
                          APEX_KLOG_RECORD *out_buf,
                          uint32_t max_count,
                          uint64_t *out_next_seq,
                          uint64_t *out_dropped,
                          uint32_t *out_count) {
    if (!out_count) return STATUS_INVALID_PARAMETER;

    uint64_t rf = klog_lock_irqsave();
    uint64_t total = g_KlogTotalWritten;
    uint64_t latest = (total > 0ULL) ? (g_KlogNextSeq - 1ULL) : 0ULL;
    uint64_t oldest = (total > APEX_KLOG_CAPACITY)
                          ? (latest - (uint64_t)APEX_KLOG_CAPACITY + 1ULL)
                          : (total > 0ULL ? 1ULL : 1ULL);

    uint64_t start_seq = (cursor_seq < oldest) ? oldest : (cursor_seq + 1ULL);
    if (cursor_seq == 0ULL) start_seq = oldest;

    uint32_t copied = 0U;
    uint64_t next_seq = cursor_seq;
    if (total > 0ULL && start_seq <= latest) {
        uint64_t avail = latest - start_seq + 1ULL;
        uint32_t want = (avail > (uint64_t)max_count) ? max_count : (uint32_t)avail;
        for (uint32_t i = 0U; i < want; ++i) {
            uint64_t seq = start_seq + (uint64_t)i;
            uint32_t slot = (uint32_t)((seq - 1ULL) & (APEX_KLOG_CAPACITY - 1U));
            if (out_buf) {
                out_buf[i] = g_KlogRing[slot];
            }
            copied++;
            next_seq = seq;
        }
    } else if (total > 0ULL && next_seq < latest) {
        next_seq = latest;
    }

    uint64_t dropped = g_KlogDroppedCount;
    klog_unlock_irqrestore(rf);

    if (out_next_seq) *out_next_seq = next_seq;
    if (out_dropped)  *out_dropped  = dropped;
    *out_count = copied;
    return STATUS_SUCCESS;
}

uint64_t KlogGetLatestSeq(void) {
    uint64_t rf = klog_lock_irqsave();
    uint64_t latest = (g_KlogTotalWritten > 0ULL) ? (g_KlogNextSeq - 1ULL) : 0ULL;
    klog_unlock_irqrestore(rf);
    return latest;
}

uint64_t KlogGetDroppedCount(void) {
    uint64_t rf = klog_lock_irqsave();
    uint64_t d = g_KlogDroppedCount;
    klog_unlock_irqrestore(rf);
    return d;
}

uint64_t KlogGetTotalWritten(void) {
    uint64_t rf = klog_lock_irqsave();
    uint64_t t = g_KlogTotalWritten;
    klog_unlock_irqrestore(rf);
    return t;
}

static const char *klog_level_str(uint8_t lvl) {
    switch (lvl) {
        case APEX_KLOG_LVL_DEBUG: return "DBG ";
        case APEX_KLOG_LVL_OK:    return " OK ";
        case APEX_KLOG_LVL_WARN:  return "WARN";
        case APEX_KLOG_LVL_ERROR: return "FAIL";
        case APEX_KLOG_LVL_FATAL: return "FATL";
        default:                  return "INFO";
    }
}

static uint32_t klog_fmt_u64(char *dst, uint32_t cap, uint64_t v) {
    char tmp[24];
    uint32_t n = 0U;
    if (v == 0ULL) {
        tmp[n++] = '0';
    } else {
        while (v > 0ULL && n < 23U) {
            tmp[n++] = (char)('0' + (v % 10ULL));
            v /= 10ULL;
        }
    }
    uint32_t out = 0U;
    while (n > 0U && out < cap) {
        dst[out++] = tmp[--n];
    }
    return out;
}

static uint32_t klog_format_record_line(const APEX_KLOG_RECORD *r, char *dst, uint32_t cap) {
    if (!r || !dst || cap < 32U) return 0U;
    uint32_t pos = 0U;
    #define EMIT_CH(ch) do { if (pos + 1U < cap) dst[pos++] = (ch); } while (0)
    #define EMIT_STR(s) do { const char *_p = (s); while (_p && *_p && pos + 1U < cap) dst[pos++] = *_p++; } while (0)

    EMIT_CH('[');
    pos += klog_fmt_u64(dst + pos, (pos + 1U < cap) ? (cap - pos - 1U) : 0U, (uint64_t)r->boot_ms);
    EMIT_STR("ms][");
    EMIT_STR(klog_level_str(r->level));
    EMIT_STR("][");
    EMIT_STR(r->tag);
    EMIT_STR("] ");
    EMIT_STR(r->text);
    EMIT_CH('\n');
    dst[pos] = '\0';

    #undef EMIT_CH
    #undef EMIT_STR
    return pos;
}

void KlogCopyCrashTail(uint8_t *dst, uint32_t dst_cap, uint32_t *out_bytes) {
    if (out_bytes) *out_bytes = 0U;
    if (!dst || dst_cap == 0U) return;
    if (dst_cap > APEX_KLOG_CRASH_TAIL_MAX) dst_cap = APEX_KLOG_CRASH_TAIL_MAX;

    uint64_t rf = klog_lock_irqsave();
    uint64_t total = g_KlogTotalWritten;
    if (total == 0ULL) {
        klog_unlock_irqrestore(rf);
        return;
    }

    uint64_t latest = g_KlogNextSeq - 1ULL;
    uint64_t oldest = (total > APEX_KLOG_CAPACITY)
                          ? (latest - (uint64_t)APEX_KLOG_CAPACITY + 1ULL)
                          : 1ULL;

    /* Walk backwards to determine how many recent records fit within dst_cap */
    char line[256];
    uint32_t needed = 0U;
    uint64_t start_seq = latest + 1ULL;
    for (uint64_t seq = latest; seq >= oldest; --seq) {
        uint32_t slot = (uint32_t)((seq - 1ULL) & (APEX_KLOG_CAPACITY - 1U));
        uint32_t llen = klog_format_record_line(&g_KlogRing[slot], line, sizeof(line));
        if (needed + llen > dst_cap) break;
        needed += llen;
        start_seq = seq;
        if (seq == oldest) break;
    }

    uint32_t pos = 0U;
    if (start_seq <= latest) {
        for (uint64_t seq = start_seq; seq <= latest; ++seq) {
            uint32_t slot = (uint32_t)((seq - 1ULL) & (APEX_KLOG_CAPACITY - 1U));
            uint32_t llen = klog_format_record_line(&g_KlogRing[slot], line, sizeof(line));
            if (pos + llen > dst_cap) break;
            for (uint32_t i = 0U; i < llen; ++i) dst[pos++] = (uint8_t)line[i];
        }
    }
    klog_unlock_irqrestore(rf);

    if (out_bytes) *out_bytes = pos;
}

#ifndef APEX_HOST_BUILD
NTSTATUS KlogFlushBootLogToDisk(void) {
    /* Rotate previous NTBTLOG.TXT -> NTBTLOG.OLD (1-boot history, never unbounded) */
    ULONG attr = 0U;
    if (NT_SUCCESS(Fat32GetAttributes(APEX_NTBTLOG_PATH, &attr, NULL))) {
        uint8_t *old_buf = NULL;
        SIZE_T old_sz = 0U;
        if (NT_SUCCESS(Fat32ReadWholeFile(APEX_NTBTLOG_PATH, &old_buf, &old_sz)) && old_buf) {
            (void)Fat32WriteWholeFile(APEX_NTBTLOG_OLD_PATH, old_buf, old_sz, 0U);
            ExFreePoolWithTag(old_buf, 0U);
        }
    }

    /* Format current boot log into static g_KlogFlushBuf (zero heap) */
    uint32_t pos = 0U;
    const char *hdr = "=== Paragon OS Boot Log (\\APEX\\NTBTLOG.TXT) ===\n";
    for (uint32_t i = 0U; hdr[i] && pos + 1U < sizeof(g_KlogFlushBuf); ++i) {
        g_KlogFlushBuf[pos++] = (uint8_t)hdr[i];
    }

    uint64_t cursor = 0ULL;
    uint64_t next_seq = 0ULL;
    uint64_t dropped = 0ULL;
    APEX_KLOG_RECORD batch[16];
    char line[256];
    for (;;) {
        uint32_t cnt = 0U;
        if (!NT_SUCCESS(KlogQueryRecords(cursor, batch, 16U, &next_seq, &dropped, &cnt)) || cnt == 0U) {
            break;
        }
        for (uint32_t i = 0U; i < cnt; ++i) {
            uint32_t llen = klog_format_record_line(&batch[i], line, sizeof(line));
            if (pos + llen >= sizeof(g_KlogFlushBuf)) {
                cursor = next_seq;
                goto write_out;
            }
            for (uint32_t k = 0U; k < llen; ++k) g_KlogFlushBuf[pos++] = (uint8_t)line[k];
        }
        cursor = next_seq;
        if (cnt < 16U) break;
    }

write_out:
    return Fat32WriteWholeFile(APEX_NTBTLOG_PATH, g_KlogFlushBuf, (SIZE_T)pos, 0U);
}

void KlogDumpSerialSummary(uint32_t max_lines) {
    uint64_t total = KlogGetTotalWritten();
    uint64_t dropped = KlogGetDroppedCount();
    Hal64Puts("[KLOG64] total="); Hal64PrintDec(total);
    Hal64Puts(" dropped="); Hal64PrintDec(dropped);
    Hal64Puts(" cap="); Hal64PrintDec((uint64_t)APEX_KLOG_CAPACITY);
    Hal64Puts("\n");
    if (max_lines == 0U) return;

    uint64_t cursor = 0ULL;
    uint64_t next_seq = 0ULL;
    uint64_t d2 = 0ULL;
    APEX_KLOG_RECORD batch[8];
    uint32_t shown = 0U;
    char line[256];
    while (shown < max_lines) {
        uint32_t cnt = 0U;
        uint32_t want = max_lines - shown;
        if (want > 8U) want = 8U;
        if (!NT_SUCCESS(KlogQueryRecords(cursor, batch, want, &next_seq, &d2, &cnt)) || cnt == 0U) {
            break;
        }
        for (uint32_t i = 0U; i < cnt; ++i) {
            (void)klog_format_record_line(&batch[i], line, sizeof(line));
            Hal64Puts("  ");
            Hal64Puts(line);
            shown++;
        }
        cursor = next_seq;
        if (cnt < want) break;
    }
}
#endif
