/* ============================================================================
 * Paragon OS Milestone 68.1: Host ASan+UBSan Package Reader & Media Guard Tests
 * ============================================================================ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apex_types.h"
#include "apex_blk.h"
#include "apex_iso9660.h"
#include "apex_install_pkg.h"

/* Minimal stub for blk_core.c dependency when part_mgr.c is not linked */
NTSTATUS ApexPartInspectDisk(uint32_t disk_id,
                             APEX_PART_ENTRY_INFO *out_parts,
                             uint32_t max_parts,
                             uint32_t *out_count,
                             uint32_t *out_scheme) {
    UNUSED(disk_id);
    UNUSED(out_parts);
    UNUSED(max_parts);
    if (out_count)  *out_count  = 0U;
    if (out_scheme) *out_scheme = APEX_SCHEME_RAW;
    return STATUS_SUCCESS;
}

typedef struct _MEM_PKG_CTX {
    const uint8_t *Data;
    size_t         Size;
    uint32_t       ReadCalls;
} MEM_PKG_CTX;

static NTSTATUS mem_pkg_read(void *ctx, uint64_t offset, void *buf, uint32_t len, uint32_t *out_read) {
    MEM_PKG_CTX *m = (MEM_PKG_CTX *)ctx;
    if (out_read) *out_read = 0U;
    if (!m || !buf || offset > (uint64_t)m->Size) return STATUS_INVALID_PARAMETER;
    size_t avail = m->Size - (size_t)offset;
    uint32_t take = (len < avail) ? len : (uint32_t)avail;
    memcpy(buf, m->Data + (size_t)offset, take);
    m->ReadCalls++;
    if (out_read) *out_read = take;
    return STATUS_SUCCESS;
}

typedef struct _SINK_CTX {
    uint64_t TotalWritten;
    uint32_t Chunks;
} SINK_CTX;

static NTSTATUS sink_write(void *ctx, const uint8_t *data, uint32_t len) {
    UNUSED(data);
    SINK_CTX *s = (SINK_CTX *)ctx;
    s->TotalWritten += len;
    s->Chunks++;
    return STATUS_SUCCESS;
}

static uint8_t *read_host_file(const char *path, size_t *out_sz) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1U);
    if (!buf) { fclose(fp); return NULL; }
    if (sz > 0 && fread(buf, 1U, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[sz] = 0U;
    fclose(fp);
    *out_sz = (size_t)sz;
    return buf;
}

static NTSTATUS mock_cd_read(APEX_BLOCK_DEV *dev, uint64_t lba, uint32_t count, void *buf) {
    UNUSED(dev); UNUSED(lba);
    memset(buf, 0, (size_t)count * 2048U);
    return STATUS_SUCCESS;
}

static NTSTATUS mock_cd_write(APEX_BLOCK_DEV *dev, uint64_t lba, uint32_t count, const void *buf) {
    UNUSED(dev); UNUSED(lba); UNUSED(count); UNUSED(buf);
    return STATUS_SUCCESS; /* Must never be reached once marked INSTALL_MEDIA */
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <INSTALL.MAN> <PARAGON.PKG>\n", argv[0]);
        return 2;
    }

    size_t man_sz = 0U, pkg_sz = 0U;
    uint8_t *man_data = read_host_file(argv[1], &man_sz);
    uint8_t *pkg_data = read_host_file(argv[2], &pkg_sz);
    if (!man_data || !pkg_data) {
        fprintf(stderr, "Failed to read input manifest/package files\n");
        free(man_data);
        free(pkg_data);
        return 1;
    }

    /* 1. Parse valid INSTALL.MAN */
    APEX_INSTALL_MANIFEST *man = (APEX_INSTALL_MANIFEST *)calloc(1U, sizeof(*man));
    if (!man) return 1;
    NTSTATUS st = ApexInstallManifestParse((const char *)man_data, man_sz, man);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "FAIL: valid manifest rejected (0x%08X)\n", (unsigned)st);
        return 1;
    }
    if (man->EntryCount < 3U) {
        fprintf(stderr, "FAIL: expected >= 3 entries, got %u\n", man->EntryCount);
        return 1;
    }

    /* Verify VFAT LFN preservation */
    BOOLEAN found_lfn = FALSE;
    for (uint32_t i = 0U; i < man->EntryCount; ++i) {
        if (strcmp(man->Entries[i].DestPath, "\\APEX\\QT5\\platforms\\qwindows.dll") == 0) {
            found_lfn = TRUE;
        }
    }
    if (!found_lfn) {
        fprintf(stderr, "FAIL: VFAT LFN path \\APEX\\QT5\\platforms\\qwindows.dll missing\n");
        return 1;
    }

    /* 2. Verify full package streaming with bounded 1024-byte buffer (forces multi-chunk streaming) */
    uint8_t scratch[1024];
    MEM_PKG_CTX rctx = { pkg_data, pkg_sz, 0U };
    uint32_t verified = 0U;
    st = ApexInstallPkgVerifyAll(mem_pkg_read, &rctx, man, scratch, (uint32_t)sizeof(scratch), &verified);
    if (!NT_SUCCESS(st) || verified != man->EntryCount) {
        fprintf(stderr, "FAIL: ApexInstallPkgVerifyAll failed (st=0x%08X verified=%u/%u)\n",
                (unsigned)st, verified, man->EntryCount);
        return 1;
    }

    /* 3. Stream a single entry to sink callback and check exact byte count */
    SINK_CTX sctx = { 0ULL, 0U };
    st = ApexInstallPkgStreamEntry(mem_pkg_read, &rctx, &man->Entries[0],
                                   sink_write, &sctx, scratch, (uint32_t)sizeof(scratch));
    if (!NT_SUCCESS(st) || sctx.TotalWritten != man->Entries[0].Size) {
        fprintf(stderr, "FAIL: streaming extraction mismatch\n");
        return 1;
    }

    /* 4. Negative test: 1-bit flip in payload MUST fail with STATUS_CRC_ERROR */
    uint8_t *corrupt_pkg = (uint8_t *)malloc(pkg_sz);
    memcpy(corrupt_pkg, pkg_data, pkg_sz);
    corrupt_pkg[man->Entries[0].Offset] ^= 0x01U;
    MEM_PKG_CTX bad_ctx = { corrupt_pkg, pkg_sz, 0U };
    verified = 0U;
    st = ApexInstallPkgVerifyAll(mem_pkg_read, &bad_ctx, man, scratch, (uint32_t)sizeof(scratch), &verified);
    if (st != STATUS_CRC_ERROR) {
        fprintf(stderr, "FAIL: corrupted payload was not rejected with STATUS_CRC_ERROR (got 0x%08X)\n", (unsigned)st);
        return 1;
    }

    /* 5. Negative test: 1-bit flip in header MUST fail with STATUS_CRC_ERROR */
    memcpy(corrupt_pkg, pkg_data, pkg_sz);
    corrupt_pkg[0] ^= 0x80U;
    bad_ctx.Data = corrupt_pkg;
    st = ApexInstallPkgVerifyAll(mem_pkg_read, &bad_ctx, man, scratch, (uint32_t)sizeof(scratch), &verified);
    if (st != STATUS_CRC_ERROR) {
        fprintf(stderr, "FAIL: corrupted header was not rejected with STATUS_CRC_ERROR (got 0x%08X)\n", (unsigned)st);
        return 1;
    }
    free(corrupt_pkg);

    /* 6. Negative test: malformed manifest rejected */
    const char *bad_man = "# WRONG\nENTRY_COUNT=1\n";
    APEX_INSTALL_MANIFEST *bad_out = (APEX_INSTALL_MANIFEST *)calloc(1U, sizeof(*bad_out));
    st = ApexInstallManifestParse(bad_man, strlen(bad_man), bad_out);
    if (NT_SUCCESS(st)) {
        fprintf(stderr, "FAIL: malformed manifest accepted\n");
        return 1;
    }
    free(bad_out);

    /* 7. apex_blk INSTALL_MEDIA + ReadOnly write guard test */
    ApexBlkInitialize();
    APEX_BLOCK_DEV cd_dev;
    memset(&cd_dev, 0, sizeof(cd_dev));
    cd_dev.SectorCount  = 1024ULL;
    cd_dev.SectorSize   = 2048U;
    cd_dev.ReadOnly     = FALSE; /* Intentionally writable before marking INSTALL_MEDIA */
    cd_dev.ReadSectors  = mock_cd_read;
    cd_dev.WriteSectors = mock_cd_write;

    uint32_t cd_id = 0U;
    st = ApexBlkRegisterDisk("ahci_cd0", "QEMU SATAPI CD-ROM", APEX_BLK_BUS_AHCI, TRUE, &cd_dev, &cd_id);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "FAIL: ApexBlkRegisterDisk failed\n");
        return 1;
    }
    st = ApexBlkMarkInstallMedia(cd_id);
    if (!NT_SUCCESS(st) || !ApexBlkIsInstallMedia(cd_id)) {
        fprintf(stderr, "FAIL: ApexBlkMarkInstallMedia failed\n");
        return 1;
    }
    APEX_BLK_DISK_INFO info;
    st = ApexBlkGetDiskInfo(cd_id, &info);
    if (!NT_SUCCESS(st) ||
        (info.Flags & APEX_BLK_FLAG_INSTALL_MEDIA) == 0U ||
        (info.Flags & APEX_BLK_FLAG_READONLY) == 0U) {
        fprintf(stderr, "FAIL: INSTALL_MEDIA or READONLY flag missing (flags=0x%X)\n", info.Flags);
        return 1;
    }
    uint8_t dummy[2048];
    memset(dummy, 0xAA, sizeof(dummy));
    st = ApexBlkWriteSectors(cd_id, 0ULL, 1U, dummy);
    if (st != STATUS_ACCESS_DENIED) {
        fprintf(stderr, "FAIL: write to INSTALL_MEDIA was not blocked (got 0x%08X)\n", (unsigned)st);
        return 1;
    }

    free(man);
    free(man_data);
    free(pkg_data);
    printf("[M68_1_HOST_PKG_TEST] PASS (7/7 streaming, SHA-256 tamper rejection, LFN & INSTALL_MEDIA RO guard verified)\n");
    return 0;
}
