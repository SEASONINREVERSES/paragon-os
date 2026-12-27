/* ============================================================================
 * Paragon OS v0.5.3.1 (Rev 4) — Host ASan/UBSan Test for klog64, fbcon, and
 * 16 KiB 'MDMP' Crash Tail Capture
 * ============================================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "apex_klog.h"
#include "apex_fbcon.h"
#include "apex_m68.h"

extern void KlogHostSetMockClock(uint32_t ms, uint8_t irql);

static int g_Fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[HOST_KLOG_FBCON] FAIL: %s (line %d)\n", (msg), __LINE__); \
        g_Fail++; \
    } \
} while (0)

static void feed_str(const char *s) {
    while (*s) KlogFeedSerialChar(*s++);
}

int main(void) {
    /* 1. Verify locked 256-byte APEX_KLOG_RECORD ABI & 256 KiB capacity */
    CHECK(sizeof(APEX_KLOG_RECORD) == 256U, "APEX_KLOG_RECORD must be exactly 256 bytes");
    CHECK(APEX_KLOG_CAPACITY == 1024U, "256 KiB ring buffer must hold exactly 1024 records");

    /* 2. Test klog64 initialization, serial line capture, tag & level classification */
    KlogInitialize();
    KlogHostSetMockClock(10U, 0U);
    feed_str("[BOOT64] Multiboot v1 -> 4-level PML4 Long Mode verified.\n");
    KlogHostSetMockClock(25U, 2U);
    feed_str("[MM64] WARN: low standby list\n");
    KlogHostSetMockClock(40U, 0U);
    feed_str("[AHCI] FAIL: port 3 link timeout\n");
    KlogWrite(APEX_KLOG_LVL_DEBUG, "DBGSTR", 1000U, 1U, "OutputDebugStringA hello");

    APEX_KLOG_RECORD recs[8];
    uint64_t next_seq = 0ULL, dropped = 0ULL;
    uint32_t cnt = 0U;
    NTSTATUS st = KlogQueryRecords(0ULL, recs, 8U, &next_seq, &dropped, &cnt);
    CHECK(st == STATUS_SUCCESS, "KlogQueryRecords returned SUCCESS");
    CHECK(cnt == 4U, "Expected 4 records");
    CHECK(dropped == 0ULL, "Expected 0 dropped records before wrap");
    CHECK(next_seq == 4ULL, "Expected next_seq == 4");
    CHECK(strcmp(recs[0].tag, "BOOT64") == 0 && recs[0].level == APEX_KLOG_LVL_OK, "BOOT64 OK classification");
    CHECK(strcmp(recs[1].tag, "MM64") == 0 && recs[1].level == APEX_KLOG_LVL_WARN && recs[1].irql == 2U, "MM64 WARN + IRQL=2");
    CHECK(strcmp(recs[2].tag, "AHCI") == 0 && recs[2].level == APEX_KLOG_LVL_ERROR, "AHCI ERROR classification");
    CHECK(strcmp(recs[3].tag, "DBGSTR") == 0 && recs[3].pid == 1000U, "DBGSTR structured write");

    /* 3. Test overwrite-oldest burst overflow (write 1200 more records > 1024 cap) */
    for (uint32_t i = 0U; i < 1200U; ++i) {
        char msg[64];
        snprintf(msg, sizeof(msg), "burst_event_%u", i);
        KlogHostSetMockClock(50U + i, 0U);
        KlogWrite(APEX_KLOG_LVL_INFO, "BURST", 4U, 0U, msg);
    }
    CHECK(KlogGetTotalWritten() == 1204ULL, "TotalWritten == 1204");
    CHECK(KlogGetDroppedCount() == 180ULL, "DroppedCount == 1204 - 1024 == 180");

    st = KlogQueryRecords(0ULL, recs, 2U, &next_seq, &dropped, &cnt);
    CHECK(st == STATUS_SUCCESS && cnt == 2U, "Cursor 0 after wrap reads oldest available");
    CHECK(recs[0].seq_id == 181ULL, "Oldest available seq_id == 181 after 180 drops");
    CHECK(dropped == 180ULL, "Query reports dropped == 180");

    /* 4. Test fbcon RAM-buffered console, scrolling, replay, and zero VRAM readbacks */
    uint32_t *ram_lfb = (uint32_t *)calloc(800U * 600U, sizeof(uint32_t));
    CHECK(ram_lfb != NULL, "Host mock LFB allocated");
    FbconHostAttachSurface(ram_lfb, 800U, 600U);
    FbconInitialize("UEFI", "GOP", 800U, 600U, 256U);
    CHECK(FbconIsActive() == TRUE, "Fbcon active after init");
    FbconReplayFromKlog();

    FBCON_STATS fbs;
    FbconGetStats(&fbs);
    CHECK(fbs.RecordsRendered == 1024U, "Fbcon replayed all 1024 buffered records");
    CHECK(fbs.ScrollCount > 900U, "Fbcon scrolled cleanly in RAM cell grid");
    CHECK(fbs.FlushCount > 0U, "Fbcon flushed to LFB");
    CHECK(fbs.VramReadbacks == 0U, "Fbcon performed strictly 0 VRAM readbacks");

    /* Verify header bar pixels were written (not all zero) */
    uint32_t non_zero_px = 0U;
    for (uint32_t i = 0U; i < 800U * 600U; ++i) {
        if (ram_lfb[i] != 0U) non_zero_px++;
    }
    CHECK(non_zero_px == 800U * 600U || non_zero_px > 800U * 500U, "Fbcon rendered full framebuffer");
    FbconDeactivate();
    free(ram_lfb);

    /* 5. Test 16 KiB 'MDMP' crash tail capture (zero heap) */
    M68Initialize();
    M68_EXCEPTION_RECORD er;
    M68_CONTEXT cx;
    memset(&er, 0, sizeof(er));
    memset(&cx, 0, sizeof(cx));
    er.ExceptionCode = 0xC0000005U;
    cx.Rip = 0x140001234ULL;
    cx.Rsp = 0xDEADBEEF0003ULL;
    M68CrashCollectOutOfProcess(77U, "CRASHAPP", &er, &cx, NULL, 0U, TRUE);

    M68_CRASH_RECORD cr;
    CHECK(M68CrashGetLatest(&cr) == TRUE, "Crash record captured");
    M68_MINIDUMP_HDR mh;
    M68CrashBuildMinidumpHeader(&cr, 1U, &mh);
    CHECK(mh.Signature == M68_MINIDUMP_SIGNATURE, "MDMP signature valid");
    CHECK(mh.KlogTailOffset == sizeof(M68_MINIDUMP_HDR), "KlogTailOffset right after header");
    CHECK(mh.KlogTailBytes > 0U && mh.KlogTailBytes <= APEX_KLOG_CRASH_TAIL_MAX, "KlogTailBytes within (0, 16 KiB]");

    uint8_t tail_buf[APEX_KLOG_CRASH_TAIL_MAX + 1U];
    uint32_t tail_len = 0U;
    CHECK(M68CrashGetLastKlogTail(tail_buf, APEX_KLOG_CRASH_TAIL_MAX, &tail_len) == TRUE, "GetLastKlogTail succeeded");
    CHECK(tail_len == mh.KlogTailBytes, "Tail length matches header");
    tail_buf[tail_len] = '\0';
    CHECK(strstr((const char *)tail_buf, "burst_event_1199") != NULL, "Crash tail contains latest klog record");

    if (g_Fail == 0) {
        printf("[HOST_KLOG_FBCON] PASS (ring=256KiB cap=1024 dropped=180 fbcon_scrolls=%u vram_reads=0 mdmp_klog_tail=%uB)\n",
               fbs.ScrollCount, tail_len);
        return 0;
    }
    return 1;
}
