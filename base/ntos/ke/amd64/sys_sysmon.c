/* ============================================================================
 * Paragon OS Milestone 66 — Modular Sysmon & Crypto Syscall Dispatchers
 * Extracted from base/ntos/ke/amd64/arch64.c.
 * ============================================================================ */
#include "arch/amd64/apex_arch64.h"
#include "apex_sysmon.h"
#include "apex_csprng.h"
#include "apex_io.h"
#include "apex_klog.h"
#include "apex_mm65.h"

NTSTATUS Sys64DispatchSysmon(uint64_t ordinal, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    (void)a3;
    switch (ordinal) {
        case SYSCALL64_SYSMON_SNAPSHOT: {
            APEX_SYSMON_SNAPSHOT snap;
            if (a0 == 0ULL) return STATUS_INVALID_PARAMETER;
            NTSTATUS st = SysmonGetSnapshot(&snap);
            if (!NT_SUCCESS(st)) return st;
            return Arch64CopyToUser(a0, &snap, sizeof(snap)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        case SYSCALL64_SYSMON_ENUM_PROCS: {
            APEX_PROC_ENTRY ents[APEX_SYSMON_MAX_PROCS];
            uint32_t max_e = (uint32_t)a1;
            if (max_e > APEX_SYSMON_MAX_PROCS) max_e = APEX_SYSMON_MAX_PROCS;
            uint32_t cnt = 0U;
            NTSTATUS st = SysmonEnumProcesses(ents, max_e, &cnt);
            if (!NT_SUCCESS(st)) return st;
            if (a0 != 0ULL && cnt > 0U) {
                if (!Arch64CopyToUser(a0, ents, (SIZE_T)cnt * sizeof(APEX_PROC_ENTRY))) {
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            if (a2 != 0ULL) {
                if (!Arch64CopyToUser(a2, &cnt, sizeof(cnt))) {
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            return STATUS_SUCCESS;
        }
        case SYSCALL64_SYSMON_TERMINATE:
            return SysmonTerminateProcess((uint32_t)a0);
        case SYSCALL64_SHELL_EXEC: {
            char kpath[128];
            ULONG attr = 0U;
            (void)a1;
            if (!Arch64CopyUserCstr(a0, kpath, sizeof(kpath))) return STATUS_ACCESS_VIOLATION;
            if (kpath[0] == '\0') return STATUS_INVALID_PARAMETER;
            if (!NT_SUCCESS(Fat32GetAttributes(kpath, &attr, NULL))) {
                return STATUS_OBJECT_NAME_NOT_FOUND;
            }
            return SysmonRecordShellExec(kpath);
        }
        case SYSCALL64_KLOG_QUERY: {
            APEX_KLOG_QUERY_REQ req;
            if (a0 == 0ULL) return STATUS_INVALID_PARAMETER;
            if (!Arch64CopyFromUser(a0, &req, sizeof(req))) return STATUS_ACCESS_VIOLATION;
            uint32_t max_c = (uint32_t)a2;
            if (max_c > 32U) max_c = 32U;

            /* Zero-spin interrupt-driven wait when tailing and no new records yet */
            if (req.WaitTimeoutMs > 0U && req.CursorSeq >= KlogGetLatestSeq()) {
                uint32_t start_ms = KlogGetBootMs();
                uint32_t lim_ms = (req.WaitTimeoutMs > 5000U) ? 5000U : req.WaitTimeoutMs;
                while (req.CursorSeq >= KlogGetLatestSeq()) {
                    if ((KlogGetBootMs() - start_ms) >= lim_ms) break;
                    __asm__ __volatile__ ("sti; hlt" ::: "memory");
                }
            }

            APEX_KLOG_RECORD kbatch[32];
            uint32_t cnt = 0U;
            uint64_t next_seq = req.CursorSeq;
            uint64_t dropped = 0ULL;
            NTSTATUS st = KlogQueryRecords(req.CursorSeq,
                                           (a1 != 0ULL && max_c > 0U) ? kbatch : NULL,
                                           max_c, &next_seq, &dropped, &cnt);
            if (!NT_SUCCESS(st)) return st;
            if (a1 != 0ULL && cnt > 0U) {
                if (!Arch64CopyToUser(a1, kbatch, (SIZE_T)cnt * sizeof(APEX_KLOG_RECORD))) {
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            req.ReturnedCount = cnt;
            req.NextSeq       = next_seq;
            req.DroppedCount  = dropped;
            req.TotalWritten  = KlogGetTotalWritten();
            return Arch64CopyToUser(a0, &req, sizeof(req)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        case SYSCALL64_KLOG_WRITE_DBG: {
            char kmsg[APEX_KLOG_TEXT_MAX];
            if (a0 == 0ULL) return STATUS_INVALID_PARAMETER;
            if (!Arch64CopyUserCstr(a0, kmsg, sizeof(kmsg))) return STATUS_ACCESS_VIOLATION;
            KlogWrite(APEX_KLOG_LVL_DEBUG, "DBGSTR", (uint32_t)a1, 0U, kmsg);
            return STATUS_SUCCESS;
        }
        case SYSCALL64_SYSMON_POOL_TAGS: {
            APEX_POOL_TAG_ENTRY tags[APEX_MAX_POOL_TAGS];
            uint32_t max_e = (uint32_t)a1;
            if (max_e > APEX_MAX_POOL_TAGS) max_e = APEX_MAX_POOL_TAGS;
            uint32_t cnt = 0U;
            ExQueryPoolTagStats(tags, max_e, &cnt);
            uint32_t cp = (cnt < max_e) ? cnt : max_e;
            if (a0 != 0ULL && cp > 0U) {
                if (!Arch64CopyToUser(a0, tags, (SIZE_T)cp * sizeof(APEX_POOL_TAG_ENTRY))) {
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            if (a2 != 0ULL) {
                if (!Arch64CopyToUser(a2, &cp, sizeof(cp))) {
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            return STATUS_SUCCESS;
        }
        default:
            return STATUS_INVALID_SYSTEM_SERVICE;
    }
}

NTSTATUS Sys64DispatchCrypto(uint64_t ordinal, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    (void)a2;
    (void)a3;
    switch (ordinal) {
        case SYSCALL64_CSPRNG_GEN: {
            uint8_t kbuf[256];
            SIZE_T req = (SIZE_T)a1;
            if (a0 == 0ULL || req == 0U || req > APEX_CSPRNG_MAX_REQUEST) {
                return STATUS_INVALID_PARAMETER;
            }
            SIZE_T off = 0U;
            while (off < req) {
                SIZE_T chunk = req - off;
                if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
                NTSTATUS st = CsprngGenerateBytes(kbuf, chunk);
                if (!NT_SUCCESS(st)) return st;
                if (!Arch64CopyToUser(a0 + (uint64_t)off, kbuf, chunk)) {
                    return STATUS_ACCESS_VIOLATION;
                }
                off += chunk;
            }
            return STATUS_SUCCESS;
        }
        case SYSCALL64_CSPRNG_INFO: {
            APEX_CSPRNG_INFO info;
            if (a0 == 0ULL) return STATUS_INVALID_PARAMETER;
            NTSTATUS st = CsprngGetInfo(&info);
            if (!NT_SUCCESS(st)) return st;
            return Arch64CopyToUser(a0, &info, sizeof(info)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        default:
            return STATUS_INVALID_SYSTEM_SERVICE;
    }
}
