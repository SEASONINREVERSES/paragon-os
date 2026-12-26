#ifndef APEX_INSTALL_M68_H
#define APEX_INSTALL_M68_H

#include "apex_types.h"
#include "apex_blk.h"
#include "apex_install_pkg.h"

/* ============================================================================
 * Paragon OS Milestone 68.2 (WO-M68.2): Multi-Bus Self-Contained Install Engine
 * Supports ATA PIO, AHCI, NVMe, and VirtIO-SCSI target disks in both:
 *   - UEFI Mode (GPT + 64 MiB FAT32 ESP + System FAT32 LFN volume)
 *   - Legacy BIOS Mode (MBR + active FAT32 LBA Partition 1 at LBA 2048 +
 *     GRUB 2.14 boot.img preserving 0x1BE..0x1FD + core.img in LBA 1..2047)
 * ============================================================================ */

#define M68_INST_POOL_TAG          0x74536E49U /* 'InSt' (M65/M68.2 dedicated pool tag) */
#define M68_INST_CHUNK_BYTES       16384U      /* Bounded <= 64 KiB streaming chunk */
#define M68_INST_ESP_SIZE_MIB      64ULL       /* 64 MiB UEFI EFI System Partition */
#define M68_INST_MIN_BASE_MIB      128ULL      /* Minimum production target disk (128 MiB) */
#define M68_INST_BIOS_GAP_MAX_SECS 2047U       /* LBA 1..2047 post-MBR embed gap */

typedef enum _M68_INSTALL_MODE {
    M68_INSTALL_MODE_AUTO     = 0U, /* Follow firmware: UEFI -> GPT, BIOS -> MBR */
    M68_INSTALL_MODE_BIOS_MBR = 1U, /* Force Legacy BIOS MBR + GRUB embed */
    M68_INSTALL_MODE_UEFI_GPT = 2U  /* Force 64-bit UEFI GPT + 64 MiB ESP */
} M68_INSTALL_MODE;

typedef enum _M68_INSTALL_OUTCOME {
    M68_INSTALL_FAILED_PRE_WRITE = 0U, /* 0 target bytes modified */
    M68_INSTALL_FAILED_MID_WRITE = 1U, /* Target modified; never claim rollback */
    M68_INSTALL_FAILED_VERIFY    = 2U, /* Target written; post-write SHA-256 verify failed */
    M68_INSTALL_SUCCESS          = 3U  /* Partitioned, formatted, copied, verified, seeded */
} M68_INSTALL_OUTCOME;

typedef enum _M68_INSTALL_STAGE {
    M68_STAGE_VALIDATE      = 0U,
    M68_STAGE_PARTITION     = 1U,
    M68_STAGE_FORMAT        = 2U,
    M68_STAGE_BOOTLOADER    = 3U,
    M68_STAGE_COPY_FILES    = 4U,
    M68_STAGE_VERIFY_SHA256 = 5U,
    M68_STAGE_SEED_REGISTRY = 6U,
    M68_STAGE_COMPLETE      = 7U
} M68_INSTALL_STAGE;

typedef struct _M68_INSTALL_DISK_CANDIDATE {
    uint32_t DiskId;
    uint32_t BusType;
    uint32_t SectorSize;
    uint32_t Scheme;
    uint64_t SectorCount;
    uint64_t TotalMiB;
    BOOLEAN  Eligible;
    char     Name[16];
    char     Model[40];
    char     RejectReason[64];
} M68_INSTALL_DISK_CANDIDATE;

typedef struct _M68_INSTALL_PROGRESS {
    M68_INSTALL_STAGE Stage;
    uint32_t          FilesDone;
    uint32_t          FilesTotal;
    uint64_t          BytesDone;
    uint64_t          BytesTotal;
    const char       *Detail;
} M68_INSTALL_PROGRESS;

typedef void (*M68_INSTALL_PROGRESS_FN)(void *ctx, const M68_INSTALL_PROGRESS *prog);

typedef struct _M68_INSTALL_OPTIONS {
    uint32_t               TargetDiskId;
    M68_INSTALL_MODE       Mode;
    BOOLEAN                FirmwareIsUefi;
    BOOLEAN                ConfirmWipe;
    BOOLEAN                UnattendedOobe;
    uint64_t               MinDiskMiBOverride; /* 0 = dynamic production minimum */
    const char            *InstallVersion;     /* NULL -> "0.5.3.1" */
    const char            *Hostname;           /* NULL -> "PARAGON-PC" */
    const char            *ManifestBuf;
    SIZE_T                 ManifestSize;
    APEX_PKG_READ_RANGE_FN PkgReadFn;
    void                  *PkgReadCtx;
    M68_INSTALL_PROGRESS_FN ProgressFn;
    void                  *ProgressCtx;
} M68_INSTALL_OPTIONS;

typedef struct _M68_INSTALL_RESULT {
    M68_INSTALL_OUTCOME Outcome;
    NTSTATUS            Status;
    M68_INSTALL_STAGE   FailedStage;
    BOOLEAN             TargetModified;
    BOOLEAN             UsedUefiGpt;
    uint32_t            EspPartIndex;
    uint32_t            SysPartIndex;
    uint64_t            EspStartLba;
    uint64_t            EspSectors;
    uint64_t            SysStartLba;
    uint64_t            SysSectors;
    uint32_t            FilesInstalled;
    uint32_t            FilesVerified;
    uint64_t            BytesInstalled;
    BOOLEAN             RegistrySeeded;
} M68_INSTALL_RESULT;

/* Calculate dynamic minimum target disk capacity in bytes from INSTALL.MAN */
uint64_t M68InstallCalcMinDiskBytes(const APEX_INSTALL_MANIFEST *man,
                                    BOOLEAN uefi_gpt,
                                    uint64_t min_mib_override);

/* Enumerate all apex_blk disks and mark eligibility + exact rejection reason */
uint32_t M68InstallEnumerateDisks(uint64_t required_min_bytes,
                                  BOOLEAN uefi_gpt,
                                  M68_INSTALL_DISK_CANDIDATE *out_list,
                                  uint32_t max_count);

/* Seed first-boot + OOBE keys atomically into \APEX\SYSTEM.HIV on currently mounted FAT32 volume */
NTSTATUS M68InstallSeedRegistryOnMountedVol(const char *install_version,
                                            BOOLEAN unattended_oobe,
                                            const char *hostname);

/* Execute full multi-bus self-contained installation from PARAGON.PKG + INSTALL.MAN */
NTSTATUS M68InstallRun(const M68_INSTALL_OPTIONS *opts, M68_INSTALL_RESULT *out_res);

const char *M68InstallOutcomeName(M68_INSTALL_OUTCOME outcome);
const char *M68InstallStageName(M68_INSTALL_STAGE stage);

#endif /* APEX_INSTALL_M68_H */
