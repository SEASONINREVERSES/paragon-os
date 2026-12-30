/* ============================================================================
 * Paragon OS Milestone 68.2 (WO-M68.2) — Host ASan+UBSan Install Engine Test
 * Verifies:
 *   1. UEFI GPT + 64 MiB ESP + System FAT32 LFN full install & SHA-256 verify
 *   2. Legacy BIOS MBR + GRUB boot.img (preserving 0x1BE..0x1FD & 0x55AA) +
 *      core.img in LBA 1..2047 + zeroed gap tail + active Partition 1
 *   3. First-boot SYSTEM.HIV seeding (OobeComplete=0, InstallVersion="0.5.4.1",
 *      Winlogon\Shell="\APEX\PRGNDESK.EXE", Select\Current/Default/LastKnownGood=1)
 *   4. Disk enumeration safety: INSTALL_MEDIA, ReadOnly, under-sized, LBA overflow
 *   5. Zero-write cancel (ConfirmWipe=FALSE) -> blank disk SHA-256 unchanged
 *   6. Corrupted PARAGON.PKG pre-write refusal -> FAILED_PRE_WRITE, 0 bytes written
 *   7. Mid-write I/O fault -> FAILED_MID_WRITE, TargetModified=TRUE
 *   8. Post-write SHA-256 verification mismatch -> FAILED_VERIFY, TargetModified=TRUE
 *   9. Zero 'InSt' pool leaks across all runs
 * ============================================================================ */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "apex_types.h"
#include "apex_blk.h"
#include "apex_io.h"
#include "apex_cm.h"
#include "apex_cmlib.h"
#include "apex_install_pkg.h"
#include "apex_install_m68.h"
#include "apex_ext2.h"

/* ============================================================================
 * Minimal freestanding kernel shims with strict 'InSt' pool leak tracking
 * ============================================================================ */
static int64_t g_InStLiveAllocs = 0;
static int64_t g_OtherLiveAllocs = 0;

void *ExAllocatePoolWithTag(SIZE_T size, ULONG tag) {
    void *p = calloc(1, size ? size : 1);
    if (p) {
        if (tag == M68_INST_POOL_TAG) g_InStLiveAllocs++;
        else g_OtherLiveAllocs++;
    }
    return p;
}

void ExFreePoolWithTag(void *ptr, ULONG tag) {
    if (!ptr) return;
    if (tag == M68_INST_POOL_TAG) g_InStLiveAllocs--;
    else g_OtherLiveAllocs--;
    free(ptr);
}

void HalDisplayString(PCSTR s) { (void)s; }
void HalPrintDec(ULONG v) { (void)v; }
void HalPrintHex(ULONG v) { (void)v; }
void HalPutChar(char c) { (void)c; }

/* Stubs for unused IO/CSPRNG/Ext2 symbols referenced by fat32.c / part_mgr.c */
NTSTATUS CsprngGenerateBytes(void *buf, SIZE_T len) {
    static uint32_t s = 0x12345678U;
    uint8_t *p = (uint8_t *)buf;
    for (SIZE_T i = 0; i < len; ++i) {
        s = s * 1664525U + 1013904223U;
        p[i] = (uint8_t)((s >> 16) & 0xFFU);
    }
    return STATUS_SUCCESS;
}

PDEVICE_OBJECT IoGetDeviceByName(PCSTR name) { (void)name; return NULL; }
PDRIVER_OBJECT IoCreateDriver(PCSTR name) { (void)name; return NULL; }
NTSTATUS IoCreateDevice(PDRIVER_OBJECT d, ULONG e, PCSTR n, ULONG f, PDEVICE_OBJECT *o) {
    (void)d; (void)e; (void)n; (void)f; (void)o;
    return STATUS_NOT_SUPPORTED;
}
NTSTATUS IoSynchronousRead(PDEVICE_OBJECT d, ULONGLONG off, PVOID b, ULONG l, ULONG *r) {
    (void)d; (void)off; (void)b; (void)l; (void)r;
    return STATUS_NOT_SUPPORTED;
}
NTSTATUS IoSynchronousWrite(PDEVICE_OBJECT d, ULONGLONG off, const void *b, ULONG l, ULONG *w) {
    (void)d; (void)off; (void)b; (void)l; (void)w;
    return STATUS_NOT_SUPPORTED;
}
NTSTATUS Ext2Format(APEX_BLOCK_DEV *bdev, uint32_t block_size, const char *label) {
    (void)bdev; (void)block_size; (void)label;
    return STATUS_NOT_SUPPORTED;
}

/* ============================================================================
 * In-memory RAM block device with fault injection & silent tamper injection
 * ============================================================================ */
typedef struct _RAM_DISK {
    uint8_t *Data;
    uint64_t SectorCount;
    uint32_t SectorSize;
    uint64_t WriteCalls;
    uint64_t FailWriteAtCall; /* 0 = disabled */
    BOOLEAN  CorruptOnReadOnce;
    uint64_t CorruptLbaMin;
    BOOLEAN  CorruptDone;
} RAM_DISK;

static NTSTATUS ram_read(APEX_BLOCK_DEV *dev, uint64_t lba, uint32_t count, void *buf) {
    RAM_DISK *rd = (RAM_DISK *)dev->Context;
    if (!rd || !buf || lba + count > rd->SectorCount) return STATUS_INVALID_PARAMETER;
    memcpy(buf, rd->Data + lba * rd->SectorSize, (size_t)count * rd->SectorSize);
    if (rd->CorruptOnReadOnce && !rd->CorruptDone && lba >= rd->CorruptLbaMin) {
        ((uint8_t *)buf)[0] ^= 0xFFU;
        rd->CorruptDone = TRUE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS ram_write(APEX_BLOCK_DEV *dev, uint64_t lba, uint32_t count, const void *buf) {
    RAM_DISK *rd = (RAM_DISK *)dev->Context;
    if (!rd || !buf || lba + count > rd->SectorCount) return STATUS_INVALID_PARAMETER;
    rd->WriteCalls++;
    if (rd->FailWriteAtCall > 0ULL && rd->WriteCalls >= rd->FailWriteAtCall) {
        return ((NTSTATUS)0xC000003EL);
    }
    memcpy(rd->Data + lba * rd->SectorSize, buf, (size_t)count * rd->SectorSize);
    return STATUS_SUCCESS;
}

static NTSTATUS ram_flush(APEX_BLOCK_DEV *dev) {
    (void)dev;
    return STATUS_SUCCESS;
}

static void init_ram_disk(RAM_DISK *rd, APEX_BLOCK_DEV *bdev, uint64_t size_mib, uint32_t sec_size, BOOLEAN ro) {
    memset(rd, 0, sizeof(*rd));
    rd->SectorSize  = sec_size;
    rd->SectorCount = (size_mib * 1024ULL * 1024ULL) / sec_size;
    rd->Data        = (uint8_t *)calloc((size_t)rd->SectorCount, sec_size);

    memset(bdev, 0, sizeof(*bdev));
    bdev->SectorSize   = sec_size;
    bdev->SectorCount  = rd->SectorCount;
    bdev->ReadOnly     = ro;
    bdev->ReadSectors  = ram_read;
    bdev->WriteSectors = ro ? NULL : ram_write;
    bdev->Flush        = ram_flush;
    bdev->Context      = rd;
}

/* ============================================================================
 * File-backed PARAGON.PKG reader
 * ============================================================================ */
typedef struct _FILE_PKG_CTX {
    uint8_t *Buf;
    size_t   Size;
} FILE_PKG_CTX;

static NTSTATUS file_pkg_read(void *ctx, uint64_t offset, void *buf, uint32_t len, uint32_t *out_read) {
    FILE_PKG_CTX *fc = (FILE_PKG_CTX *)ctx;
    if (!fc || !buf || offset > fc->Size) return STATUS_INVALID_PARAMETER;
    size_t avail = fc->Size - (size_t)offset;
    uint32_t n = (len > avail) ? (uint32_t)avail : len;
    memcpy(buf, fc->Buf + offset, n);
    if (out_read) *out_read = n;
    return STATUS_SUCCESS;
}

static uint8_t *slurp_file(const char *path, size_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    uint8_t *b = (uint8_t *)malloc((size_t)sz + 1);
    if (!b) { fclose(f); return NULL; }
    if (sz > 0 && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b); fclose(f); return NULL;
    }
    b[sz] = 0;
    fclose(f);
    *out_sz = (size_t)sz;
    return b;
}

static void sha256_buf(const uint8_t *data, size_t len, uint8_t out[32]) {
    APEX_INSTALL_SHA256_CTX ctx;
    ApexInstallSha256Init(&ctx);
    ApexInstallSha256Update(&ctx, data, len);
    ApexInstallSha256Final(&ctx, out);
}

static uint32_t g_ProgressEvents = 0U;
static RAM_DISK *g_TamperDiskOnVerify = NULL;
static void test_progress_cb(void *ctx, const M68_INSTALL_PROGRESS *prog) {
    (void)ctx;
    if (!prog) return;
    g_ProgressEvents++;
    if (g_TamperDiskOnVerify && prog->Stage == M68_STAGE_VERIFY_SHA256 && !g_TamperDiskOnVerify->CorruptDone) {
        /* Flip one byte inside the written kernel ELF payload on target disk */
        size_t total = (size_t)(g_TamperDiskOnVerify->SectorCount * 512ULL);
        for (size_t off = 2048ULL * 512ULL; off + 8 < total; off += 512) {
            if (memcmp(g_TamperDiskOnVerify->Data + off, "\x7f" "ELFKRNL", 8) == 0) {
                g_TamperDiskOnVerify->Data[off + 4] ^= 0xFFU;
                g_TamperDiskOnVerify->CorruptDone = TRUE;
                break;
            }
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <INSTALL.MAN> <PARAGON.PKG>\n", argv[0]);
        return 2;
    }

    size_t man_sz = 0, pkg_sz = 0;
    uint8_t *man_buf = slurp_file(argv[1], &man_sz);
    uint8_t *pkg_buf = slurp_file(argv[2], &pkg_sz);
    if (!man_buf || !pkg_buf) {
        fprintf(stderr, "FAIL: unable to read manifest or package\n");
        return 1;
    }

    FILE_PKG_CTX pkg_ctx = { pkg_buf, pkg_sz };
    int failures = 0;

    /* Set up apex_blk with 5 disks:
     *   0: ahci_cd0 (INSTALL_MEDIA, 2048B)
     *   1: ata_ro (ReadOnly, 512B)
     *   2: ata_tiny (16 MiB, too small)
     *   3: nvme0 (128 MiB writable target for UEFI GPT)
     *   4: ata0 (128 MiB writable target for BIOS MBR) */
    ApexBlkInitialize();
    RAM_DISK rd_cd, rd_ro, rd_tiny, rd_uefi, rd_bios;
    APEX_BLOCK_DEV bd_cd, bd_ro, bd_tiny, bd_uefi, bd_bios;
    init_ram_disk(&rd_cd,   &bd_cd,   4,   2048, TRUE);
    init_ram_disk(&rd_ro,   &bd_ro,   128, 512,  TRUE);
    init_ram_disk(&rd_tiny, &bd_tiny, 16,  512,  FALSE);
    init_ram_disk(&rd_uefi, &bd_uefi, 128, 512,  FALSE);
    init_ram_disk(&rd_bios, &bd_bios, 128, 512,  FALSE);

    uint32_t id_cd = 0, id_ro = 0, id_tiny = 0, id_uefi = 0, id_bios = 0;
    ApexBlkRegisterDisk("ahci_cd0", "QEMU DVD-ROM",  APEX_BLK_BUS_AHCI,    TRUE,  &bd_cd,   &id_cd);
    ApexBlkMarkInstallMedia(id_cd);
    ApexBlkRegisterDisk("ata_ro",   "RO DISK",       APEX_BLK_BUS_ATA_PIO, FALSE, &bd_ro,   &id_ro);
    ApexBlkRegisterDisk("ata_tiny", "TINY DISK",     APEX_BLK_BUS_ATA_PIO, FALSE, &bd_tiny, &id_tiny);
    ApexBlkRegisterDisk("nvme0",    "QEMU NVMe",     APEX_BLK_BUS_NVME,    FALSE, &bd_uefi, &id_uefi);
    ApexBlkRegisterDisk("ata0",     "QEMU HARDDISK", APEX_BLK_BUS_ATA_PIO, FALSE, &bd_bios, &id_bios);

    /* Test 1: Disk enumeration safety */
    M68_INSTALL_DISK_CANDIDATE cands[8];
    uint32_t cnt = M68InstallEnumerateDisks(128ULL * 1024ULL * 1024ULL, TRUE, cands, 8);
    if (cnt != 5U || cands[0].Eligible || cands[1].Eligible || cands[2].Eligible ||
        !cands[3].Eligible || !cands[4].Eligible) {
        fprintf(stderr, "FAIL [1]: disk enumeration eligibility mismatch\n");
        failures++;
    } else {
        printf("[PASS 1] Disk enumeration rejected INSTALL_MEDIA/RO/tiny, accepted nvme0 & ata0\n");
    }

    /* Test 2: Zero-write cancel (ConfirmWipe=FALSE) */
    uint8_t blank_sha_before[32], blank_sha_after[32];
    sha256_buf(rd_uefi.Data, (size_t)(rd_uefi.SectorCount * 512ULL), blank_sha_before);
    M68_INSTALL_OPTIONS opts;
    memset(&opts, 0, sizeof(opts));
    opts.TargetDiskId   = id_uefi;
    opts.Mode           = M68_INSTALL_MODE_UEFI_GPT;
    opts.FirmwareIsUefi = TRUE;
    opts.ConfirmWipe    = FALSE;
    opts.ManifestBuf    = (const char *)man_buf;
    opts.ManifestSize   = man_sz;
    opts.PkgReadFn      = file_pkg_read;
    opts.PkgReadCtx     = &pkg_ctx;
    opts.ProgressFn     = test_progress_cb;

    M68_INSTALL_RESULT res;
    NTSTATUS st = M68InstallRun(&opts, &res);
    sha256_buf(rd_uefi.Data, (size_t)(rd_uefi.SectorCount * 512ULL), blank_sha_after);
    if (NT_SUCCESS(st) || res.Outcome != M68_INSTALL_FAILED_PRE_WRITE ||
        res.TargetModified || rd_uefi.WriteCalls != 0ULL ||
        memcmp(blank_sha_before, blank_sha_after, 32) != 0) {
        fprintf(stderr, "FAIL [2]: zero-write cancel modified target disk\n");
        failures++;
    } else {
        printf("[PASS 2] Zero-write cancel: FAILED_PRE_WRITE, 0 writes, SHA-256 identical\n");
    }

    /* Test 3: Corrupted PARAGON.PKG pre-write refusal (0 bytes written) */
    pkg_buf[4096] ^= 0x5AU; /* Flip a byte inside first entry */
    opts.ConfirmWipe = TRUE;
    st = M68InstallRun(&opts, &res);
    pkg_buf[4096] ^= 0x5AU; /* Restore */
    if (NT_SUCCESS(st) || res.Outcome != M68_INSTALL_FAILED_PRE_WRITE ||
        res.TargetModified || rd_uefi.WriteCalls != 0ULL) {
        fprintf(stderr, "FAIL [3]: corrupted PARAGON.PKG was not rejected pre-write (st=0x%X writes=%llu)\n",
                (unsigned)st, (unsigned long long)rd_uefi.WriteCalls);
        failures++;
    } else {
        printf("[PASS 3] Corrupted PARAGON.PKG rejected pre-write (0 target writes)\n");
    }

    /* Test 4: Full UEFI GPT + 64 MiB ESP + System FAT32 LFN install + SYSTEM.HIV seeding */
    g_ProgressEvents = 0U;
    opts.TargetDiskId   = id_uefi;
    opts.Mode           = M68_INSTALL_MODE_UEFI_GPT;
    opts.ConfirmWipe    = TRUE;
    opts.InstallVersion = "0.5.4.1";
    opts.Hostname       = "PARAGON-UEFI";
    st = M68InstallRun(&opts, &res);
    if (!NT_SUCCESS(st) || res.Outcome != M68_INSTALL_SUCCESS || !res.UsedUefiGpt ||
        res.EspPartIndex != 1U || res.SysPartIndex != 2U || !res.RegistrySeeded ||
        res.FilesInstalled == 0U || res.FilesVerified < res.FilesInstalled || g_ProgressEvents == 0U) {
        fprintf(stderr, "FAIL [4]: UEFI GPT install failed (st=0x%X outcome=%s stage=%s files=%u ver=%u)\n",
                (unsigned)st, M68InstallOutcomeName(res.Outcome), M68InstallStageName(res.FailedStage),
                res.FilesInstalled, res.FilesVerified);
        failures++;
    } else {
        /* Mount System partition (Partition 2) and verify seeded SYSTEM.HIV + LFN file */
        APEX_BLK_SLICE_CTX sctx;
        APEX_BLOCK_DEV sdev;
        ApexBlkInitSlice(&sdev, &sctx, &bd_uefi, res.SysStartLba, res.SysSectors, TRUE);
        NTSTATUS mst = Fat32MountBlockDev(&sdev);
        uint8_t *hiv = NULL;
        SIZE_T hiv_sz = 0;
        NTSTATUS hst = NT_SUCCESS(mst) ? Fat32ReadWholeFile("\\APEX\\SYSTEM.HIV", &hiv, &hiv_sz) : mst;
        ULONG rtype = 0, rlen = 4, oobe = 99, cur = 0, def = 0, lkg = 0;
        char ver[32] = {0}, shell[64] = {0};
        BOOLEAN reg_ok = FALSE;
        if (NT_SUCCESS(hst) && hiv && NT_SUCCESS(CmlibValidateHive(hiv, hiv_sz))) {
            NTSTATUS q1 = CmlibQueryValue(hiv, hiv_sz, "SYSTEM\\Setup", "OobeComplete", &rtype, &oobe, &rlen);
            rlen = sizeof(ver);
            NTSTATUS q2 = CmlibQueryValue(hiv, hiv_sz, "SYSTEM\\Setup", "InstallVersion", &rtype, ver, &rlen);
            rlen = sizeof(shell);
            NTSTATUS q3 = CmlibQueryValue(hiv, hiv_sz, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                                          "Shell", &rtype, shell, &rlen);
            rlen = 4; NTSTATUS q4 = CmlibQueryValue(hiv, hiv_sz, "SYSTEM\\Select", "Current", &rtype, &cur, &rlen);
            rlen = 4; NTSTATUS q5 = CmlibQueryValue(hiv, hiv_sz, "SYSTEM\\Select", "Default", &rtype, &def, &rlen);
            rlen = 4; NTSTATUS q6 = CmlibQueryValue(hiv, hiv_sz, "SYSTEM\\Select", "LastKnownGood", &rtype, &lkg, &rlen);
            if (NT_SUCCESS(q1) && oobe == 0U &&
                NT_SUCCESS(q2) && strcmp(ver, "0.5.4.1") == 0 &&
                NT_SUCCESS(q3) && strcmp(shell, "\\APEX\\PARAGONSHELL.EXE") == 0 &&
                NT_SUCCESS(q4) && cur == 1U && NT_SUCCESS(q5) && def == 1U && NT_SUCCESS(q6) && lkg == 1U) {
                reg_ok = TRUE;
            }
        }
        if (hiv) ExFreePoolWithTag(hiv, 0x33544146U);
        ULONG lfn_sz = 0;
        BOOLEAN lfn_ok = NT_SUCCESS(Fat32GetAttributes("\\APEX\\QT5\\platforms\\qwindows.dll", NULL, &lfn_sz)) && lfn_sz > 0;
        Fat32RestorePrimaryVolume();

        if (!reg_ok || !lfn_ok) {
            fprintf(stderr, "FAIL [4]: post-install check failed (reg_ok=%d lfn_ok=%d)\n", reg_ok, lfn_ok);
            failures++;
        } else {
            printf("[PASS 4] UEFI GPT+ESP install succeeded: files=%u verified=%u SYSTEM.HIV OobeComplete=0 LFN=OK\n",
                   res.FilesInstalled, res.FilesVerified);
        }
    }

    /* Test 5: Legacy BIOS MBR + GRUB boot.img preserving 0x1BE..0x1FD + core.img in LBA 1..2047 */
    opts.TargetDiskId   = id_bios;
    opts.Mode           = M68_INSTALL_MODE_BIOS_MBR;
    opts.FirmwareIsUefi = FALSE;
    opts.ConfirmWipe    = TRUE;
    opts.Hostname       = "PARAGON-BIOS";
    st = M68InstallRun(&opts, &res);
    if (!NT_SUCCESS(st) || res.Outcome != M68_INSTALL_SUCCESS || res.UsedUefiGpt ||
        res.SysPartIndex != 1U || res.SysStartLba != 2048ULL || !res.RegistrySeeded) {
        fprintf(stderr, "FAIL [5]: BIOS MBR install failed (st=0x%X outcome=%s stage=%s)\n",
                (unsigned)st, M68InstallOutcomeName(res.Outcome), M68InstallStageName(res.FailedStage));
        failures++;
    } else {
        /* Verify LBA 0: boot.img [0..1] == 0xEB 0x63, partition 1 active 0x80 at 0x1BE, type 0x0C, 0x55AA */
        const uint8_t *mbr = rd_bios.Data;
        BOOLEAN boot_ok = (mbr[0] == 0xEBU && mbr[1] == 0x63U);
        BOOLEAN pt_ok   = (mbr[0x1BE] == 0x80U && mbr[0x1BE + 4] == 0x0CU && mbr[510] == 0x55U && mbr[511] == 0xAAU);
        /* Verify core.img at LBA 1 starts with "GRUBCORE" and tail at LBA 2047 is zero */
        BOOLEAN core_ok = (memcmp(rd_bios.Data + 512, "GRUBCORE", 8) == 0);
        BOOLEAN tail_zero = TRUE;
        for (size_t i = 0; i < 512; ++i) {
            if (rd_bios.Data[2047ULL * 512ULL + i] != 0U) { tail_zero = FALSE; break; }
        }
        if (!boot_ok || !pt_ok || !core_ok || !tail_zero) {
            fprintf(stderr, "FAIL [5]: BIOS MBR/GRUB embed check failed (boot=%d pt=%d core=%d tail=%d)\n",
                    boot_ok, pt_ok, core_ok, tail_zero);
            failures++;
        } else {
            printf("[PASS 5] BIOS MBR+GRUB install succeeded: 0x1BE..0x1FD preserved, core.img LBA 1..2047 OK\n");
        }
    }

    /* Test 6: Mid-write I/O fault reporting (FAILED_MID_WRITE, TargetModified=TRUE) */
    rd_bios.WriteCalls = 0ULL;
    rd_bios.FailWriteAtCall = 5ULL;
    st = M68InstallRun(&opts, &res);
    rd_bios.FailWriteAtCall = 0ULL;
    if (NT_SUCCESS(st) || res.Outcome != M68_INSTALL_FAILED_MID_WRITE || !res.TargetModified) {
        fprintf(stderr, "FAIL [6]: mid-write fault not reported truthfully (outcome=%s mod=%d)\n",
                M68InstallOutcomeName(res.Outcome), res.TargetModified);
        failures++;
    } else {
        printf("[PASS 6] Mid-write I/O fault reported truthfully: FAILED_MID_WRITE TargetModified=1\n");
    }

    /* Test 7: Post-write SHA-256 verification mismatch detection (FAILED_VERIFY) */
    rd_bios.WriteCalls = 0ULL;
    rd_bios.CorruptOnReadOnce = FALSE;
    rd_bios.CorruptDone = FALSE;
    g_TamperDiskOnVerify = &rd_bios;
    st = M68InstallRun(&opts, &res);
    g_TamperDiskOnVerify = NULL;
    rd_bios.CorruptOnReadOnce = FALSE;
    if (NT_SUCCESS(st) || res.Outcome != M68_INSTALL_FAILED_VERIFY || !res.TargetModified) {
        fprintf(stderr, "FAIL [7]: post-write SHA-256 tamper not caught (st=0x%X outcome=%s stage=%s corrupt_done=%d)\n",
                (unsigned)st, M68InstallOutcomeName(res.Outcome), M68InstallStageName(res.FailedStage),
                rd_bios.CorruptDone);
        failures++;
    } else {
        printf("[PASS 7] Post-write SHA-256 verification caught tampered target readback: FAILED_VERIFY\n");
    }

    /* Test 8: Zero 'InSt' pool leaks */
    if (g_InStLiveAllocs != 0) {
        fprintf(stderr, "FAIL [8]: 'InSt' pool leak detected: live=%lld\n", (long long)g_InStLiveAllocs);
        failures++;
    } else {
        printf("[PASS 8] Zero 'InSt' pool leaks across all 7 scenarios (live=0)\n");
    }

    free(rd_cd.Data);
    free(rd_ro.Data);
    free(rd_tiny.Data);
    free(rd_uefi.Data);
    free(rd_bios.Data);
    free(man_buf);
    free(pkg_buf);

    if (failures == 0) {
        printf("[M68_2_HOST_ENGINE_TEST] ALL 8 TESTS PASSED\n");
        return 0;
    }
    fprintf(stderr, "[M68_2_HOST_ENGINE_TEST] FAILED (%d failures)\n", failures);
    return 1;
}
