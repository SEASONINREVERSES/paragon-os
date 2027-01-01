/* ============================================================================
 * Paragon OS Milestone 68.2 (WO-M68.2): Multi-Bus Self-Contained Install Engine
 * Original MIT C11 implementation operating strictly through apex_blk,
 * part_mgr.c, fat32.c (VFAT LFN streaming), install_pkg.c (FIPS 180-4 SHA-256),
 * and cmlib.c (APXH dual-copy SYSTEM.HIV seeding).
 * ============================================================================ */

#include "apex_types.h"
#include "apex_blk.h"
#include "apex_io.h"
#include "apex_cm.h"
#include "apex_cmlib.h"
#include "apex_install_pkg.h"
#include "apex_install_m68.h"

#ifdef APEX_HOST_BUILD
extern void *ExAllocatePoolWithTag(SIZE_T size, ULONG tag);
extern void  ExFreePoolWithTag(void *ptr, ULONG tag);
#else
#include "apex_mm.h"
#include "apex_ke.h"
#include "apex_hal.h"
#endif

#ifndef STATUS_CRC_ERROR
#define STATUS_CRC_ERROR ((NTSTATUS)0xC000003FL)
#endif
#ifndef STATUS_DATA_ERROR
#define STATUS_DATA_ERROR ((NTSTATUS)0xC000003EU)
#endif
#ifndef STATUS_DISK_FULL
#define STATUS_DISK_FULL ((NTSTATUS)0xC000007FL)
#endif
#ifndef STATUS_INVALID_DEVICE_STATE
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184L)
#endif

/* Installed-disk GRUB 2.14 configuration templates (UEFI GPT & Legacy BIOS MBR) */
static const char k_M68UefiGrubCfg[] =
    "serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1\n"
    "terminal_input serial console\n"
    "terminal_output serial console\n"
    "set timeout=2\n"
    "set default=0\n"
    "set gfxpayload=800x600x32\n"
    "search --no-floppy --file --set=root /boot/apex_krnl64.elf\n"
    "menuentry \"Paragon OS v0.5.4.3\" --hotkey=r {\n"
    "    multiboot2 /boot/apex_krnl64.elf apex_mode=release\n"
    "    boot\n"
    "}\n"
    "menuentry \"Paragon OS v0.5.4.3 (Diagnostic Shell)\" --hotkey=d {\n"
    "    multiboot2 /boot/apex_krnl64.elf apex_mode=diag\n"
    "    boot\n"
    "}\n"
    "menuentry \"Paragon OS v0.5.4.3 (Verbose Boot / SOS)\" --hotkey=s {\n"
    "    multiboot2 /boot/apex_krnl64.elf apex_mode=release apex_verbose=1\n"
    "    boot\n"
    "}\n";

static const char k_M68BiosGrubCfg[] =
    "serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1\n"
    "terminal_input serial console\n"
    "terminal_output serial console\n"
    "set timeout=2\n"
    "set default=0\n"
    "menuentry \"Paragon OS v0.5.4.3\" --hotkey=r {\n"
    "    multiboot /boot/apex_krnl64.elf apex_mode=release\n"
    "    boot\n"
    "}\n"
    "menuentry \"Paragon OS v0.5.4.3 (Diagnostic Shell)\" --hotkey=d {\n"
    "    multiboot /boot/apex_krnl64.elf apex_mode=diag\n"
    "    boot\n"
    "}\n"
    "menuentry \"Paragon OS v0.5.4.3 (Verbose Boot / SOS)\" --hotkey=s {\n"
    "    multiboot /boot/apex_krnl64.elf apex_mode=release apex_verbose=1\n"
    "    boot\n"
    "}\n";

/* ============================================================================
 * Small freestanding helpers (zero libc dependency)
 * ============================================================================ */
static void m68_zero(void *dst, SIZE_T n) {
    uint8_t *p = (uint8_t *)dst;
    for (SIZE_T i = 0U; i < n; ++i) p[i] = 0U;
}

static void m68_copy(void *dst, const void *src, SIZE_T n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (SIZE_T i = 0U; i < n; ++i) d[i] = s[i];
}

static SIZE_T m68_strlen(const char *s) {
    SIZE_T n = 0U;
    while (s && s[n] != '\0') n++;
    return n;
}

static void m68_strlcpy(char *dst, const char *src, SIZE_T cap) {
    if (!dst || cap == 0U) return;
    SIZE_T i = 0U;
    if (src) {
        while (src[i] != '\0' && i + 1U < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static char m68_upper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - ('a' - 'A'));
    return c;
}

static BOOLEAN m68_streq_ci(const char *a, const char *b) {
    if (!a || !b) return FALSE;
    while (*a && *b) {
        char ca = (*a == '/') ? '\\' : m68_upper(*a);
        char cb = (*b == '/') ? '\\' : m68_upper(*b);
        if (ca != cb) return FALSE;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? TRUE : FALSE;
}

static BOOLEAN m68_ends_with_ci(const char *s, const char *suffix) {
    SIZE_T slen = m68_strlen(s);
    SIZE_T suflen = m68_strlen(suffix);
    if (suflen > slen) return FALSE;
    return m68_streq_ci(s + (slen - suflen), suffix);
}

static BOOLEAN m68_mem_eq(const uint8_t *a, const uint8_t *b, SIZE_T n) {
    for (SIZE_T i = 0U; i < n; ++i) {
        if (a[i] != b[i]) return FALSE;
    }
    return TRUE;
}

static void m68_emit_progress(const M68_INSTALL_OPTIONS *opts,
                              M68_INSTALL_STAGE stage,
                              uint32_t files_done,
                              uint32_t files_total,
                              uint64_t bytes_done,
                              uint64_t bytes_total,
                              const char *detail) {
    if (!opts || !opts->ProgressFn) return;
    M68_INSTALL_PROGRESS p;
    p.Stage      = stage;
    p.FilesDone  = files_done;
    p.FilesTotal = files_total;
    p.BytesDone  = bytes_done;
    p.BytesTotal = bytes_total;
    p.Detail     = detail ? detail : "";
    opts->ProgressFn(opts->ProgressCtx, &p);
}

const char *M68InstallOutcomeName(M68_INSTALL_OUTCOME outcome) {
    switch (outcome) {
        case M68_INSTALL_FAILED_PRE_WRITE: return "FAILED_PRE_WRITE";
        case M68_INSTALL_FAILED_MID_WRITE: return "FAILED_MID_WRITE";
        case M68_INSTALL_FAILED_VERIFY:    return "FAILED_VERIFY";
        case M68_INSTALL_SUCCESS:          return "SUCCESS";
        default:                           return "UNKNOWN";
    }
}

const char *M68InstallStageName(M68_INSTALL_STAGE stage) {
    switch (stage) {
        case M68_STAGE_VALIDATE:      return "VALIDATE";
        case M68_STAGE_PARTITION:     return "PARTITION";
        case M68_STAGE_FORMAT:        return "FORMAT";
        case M68_STAGE_BOOTLOADER:    return "BOOTLOADER";
        case M68_STAGE_COPY_FILES:    return "COPY_FILES";
        case M68_STAGE_VERIFY_SHA256: return "VERIFY_SHA256";
        case M68_STAGE_SEED_REGISTRY: return "SEED_REGISTRY";
        case M68_STAGE_COMPLETE:      return "COMPLETE";
        default:                      return "UNKNOWN";
    }
}

/* ============================================================================
 * Capacity Calculation & Disk Enumeration (Deliverable 6)
 * ============================================================================ */
uint64_t M68InstallCalcMinDiskBytes(const APEX_INSTALL_MANIFEST *man,
                                    BOOLEAN uefi_gpt,
                                    uint64_t min_mib_override) {
    if (min_mib_override > 0ULL) {
        if (min_mib_override > (0xFFFFFFFFFFFFFFFFULL / (1024ULL * 1024ULL))) {
            return 0xFFFFFFFFFFFFFFFFULL;
        }
        return min_mib_override * 1024ULL * 1024ULL;
    }

    uint64_t payload_bytes = 0ULL;
    if (man) {
        for (uint32_t i = 0U; i < man->EntryCount; ++i) {
            if (payload_bytes > 0xFFFFFFFFFFFFFFFFULL - man->Entries[i].Size) {
                return 0xFFFFFFFFFFFFFFFFULL;
            }
            payload_bytes += man->Entries[i].Size;
        }
    }

    /* Overhead: ESP (64 MiB in UEFI mode) + 32 MiB FAT32 metadata/headroom */
    uint64_t overhead_bytes = (uefi_gpt ? (M68_INST_ESP_SIZE_MIB + 32ULL) : 32ULL) * 1024ULL * 1024ULL;
    uint64_t total = (payload_bytes > 0xFFFFFFFFFFFFFFFFULL - overhead_bytes)
                   ? 0xFFFFFFFFFFFFFFFFULL
                   : (payload_bytes + overhead_bytes);
    uint64_t min_floor = M68_INST_MIN_BASE_MIB * 1024ULL * 1024ULL;
    if (total < min_floor) total = min_floor;
    return total;
}

static BOOLEAN m68_is_supported_target_bus(uint32_t bus) {
    return (bus == APEX_BLK_BUS_ATA_PIO ||
            bus == APEX_BLK_BUS_AHCI ||
            bus == APEX_BLK_BUS_NVME ||
            bus == APEX_BLK_BUS_VIRTIO_SCSI ||
            bus == APEX_BLK_BUS_RAMDISK) ? TRUE : FALSE;
}

static void m68_evaluate_disk(const APEX_BLK_DISK_INFO *info,
                              uint64_t required_min_bytes,
                              BOOLEAN uefi_gpt,
                              M68_INSTALL_DISK_CANDIDATE *out) {
    m68_zero(out, sizeof(*out));
    out->DiskId      = info->DiskId;
    out->BusType     = info->BusType;
    out->SectorSize  = info->SectorSize;
    out->Scheme      = info->Scheme;
    out->SectorCount = info->SectorCount;
    out->TotalMiB    = info->TotalMiB;
    m68_strlcpy(out->Name, info->Name, sizeof(out->Name));
    m68_strlcpy(out->Model, info->Model, sizeof(out->Model));

    if ((info->Flags & APEX_BLK_FLAG_INSTALL_MEDIA) != 0U || ApexBlkIsInstallMedia(info->DiskId)) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "installer boot media (protected)", sizeof(out->RejectReason));
        return;
    }
    if ((info->Flags & APEX_BLK_FLAG_READONLY) != 0U) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "read-only device", sizeof(out->RejectReason));
        return;
    }
    if (!m68_is_supported_target_bus(info->BusType)) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "unsupported target bus", sizeof(out->RejectReason));
        return;
    }
    if (info->SectorSize != 512U) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "sector size must be 512 bytes", sizeof(out->RejectReason));
        return;
    }
    if (info->SectorCount < 4096ULL) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "disk sector count too small", sizeof(out->RejectReason));
        return;
    }
    if (info->SectorCount > (0xFFFFFFFFFFFFFFFFULL / 512ULL)) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "LBA byte-size overflow", sizeof(out->RejectReason));
        return;
    }
    if (!uefi_gpt && info->SectorCount > 0xFFFFFFFFULL) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "exceeds 32-bit MBR LBA ceiling (use UEFI GPT)", sizeof(out->RejectReason));
        return;
    }
    uint64_t total_bytes = info->SectorCount * 512ULL;
    if (total_bytes < required_min_bytes) {
        out->Eligible = FALSE;
        m68_strlcpy(out->RejectReason, "capacity below required minimum", sizeof(out->RejectReason));
        return;
    }
    out->Eligible = TRUE;
    out->RejectReason[0] = '\0';
}

uint32_t M68InstallEnumerateDisks(uint64_t required_min_bytes,
                                  BOOLEAN uefi_gpt,
                                  M68_INSTALL_DISK_CANDIDATE *out_list,
                                  uint32_t max_count) {
    uint32_t dcnt = ApexBlkGetDiskCount();
    uint32_t written = 0U;
    for (uint32_t d = 0U; d < dcnt && written < max_count; ++d) {
        APEX_BLK_DISK_INFO info;
        if (!NT_SUCCESS(ApexBlkGetDiskInfo(d, &info))) continue;
        m68_evaluate_disk(&info, required_min_bytes, uefi_gpt, &out_list[written]);
        written++;
    }
    return written;
}

/* ============================================================================
 * Recursive FAT32 Directory Helper & Streaming Bridge
 * ============================================================================ */
static void m68_normalize_fat_path(const char *src, char *dst, SIZE_T cap) {
    if (!dst || cap < 2U) return;
    SIZE_T o = 0U;
    if (!src || src[0] == '\0') {
        dst[0] = '\\';
        dst[1] = '\0';
        return;
    }
    if (src[0] != '\\' && src[0] != '/') {
        dst[o++] = '\\';
    }
    for (SIZE_T i = 0U; src[i] != '\0' && o + 1U < cap; ++i) {
        char c = (src[i] == '/') ? '\\' : src[i];
        if (c == '\\' && o > 0U && dst[o - 1U] == '\\') continue;
        dst[o++] = c;
    }
    dst[o] = '\0';
}

static NTSTATUS m68_ensure_parent_dirs(const char *fat_path) {
    char tmp[APEX_INSTALL_PKG_MAX_PATH];
    m68_strlcpy(tmp, fat_path, sizeof(tmp));
    SIZE_T len = m68_strlen(tmp);
    for (SIZE_T i = 1U; i < len; ++i) {
        if (tmp[i] == '\\') {
            tmp[i] = '\0';
            ULONG attr = 0U;
            if (!NT_SUCCESS(Fat32GetAttributes(tmp, &attr, NULL))) {
                NTSTATUS st = Fat32CreateDirectory(tmp);
                if (!NT_SUCCESS(st)) return st;
            }
            tmp[i] = '\\';
        }
    }
    return STATUS_SUCCESS;
}

typedef struct _M68_PKG_STREAM_CTX {
    APEX_PKG_READ_RANGE_FN ReadFn;
    void                  *ReadCtx;
    uint64_t               BaseOffset;
    uint64_t               EntrySize;
} M68_PKG_STREAM_CTX;

static NTSTATUS m68_pkg_stream_read_cb(void *ctx, uint64_t offset, void *buf, uint32_t len) {
    M68_PKG_STREAM_CTX *sc = (M68_PKG_STREAM_CTX *)ctx;
    if (!sc || !sc->ReadFn || !buf) return STATUS_INVALID_PARAMETER;
    if (offset > sc->EntrySize || (uint64_t)len > sc->EntrySize - offset) {
        return STATUS_INVALID_PARAMETER;
    }
    uint32_t got = 0U;
    NTSTATUS st = sc->ReadFn(sc->ReadCtx, sc->BaseOffset + offset, buf, len, &got);
    if (!NT_SUCCESS(st)) return st;
    if (got != len) return STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS m68_stream_entry_to_fat32(const M68_INSTALL_OPTIONS *opts,
                                          const APEX_INSTALL_PKG_ENTRY *ent,
                                          const char *override_path) {
    char fat_path[APEX_INSTALL_PKG_MAX_PATH];
    m68_normalize_fat_path(override_path ? override_path : ent->DestPath, fat_path, sizeof(fat_path));

    NTSTATUS st = m68_ensure_parent_dirs(fat_path);
    if (!NT_SUCCESS(st)) return st;

    M68_PKG_STREAM_CTX sctx;
    sctx.ReadFn     = opts->PkgReadFn;
    sctx.ReadCtx    = opts->PkgReadCtx;
    sctx.BaseOffset = ent->Offset;
    sctx.EntrySize  = ent->Size;

    /* disposition=2 (CREATE_ALWAYS) */
    return Fat32WriteStreamFile(fat_path, ent->Size, 2U, m68_pkg_stream_read_cb, &sctx);
}

static NTSTATUS m68_verify_fat32_file_sha256(const char *dest_path,
                                             uint64_t expected_size,
                                             const uint8_t expected_sha256[32],
                                             uint8_t *scratch_buf,
                                             uint32_t scratch_cap) {
    char fat_path[APEX_INSTALL_PKG_MAX_PATH];
    m68_normalize_fat_path(dest_path, fat_path, sizeof(fat_path));

    FAT32_READ_HANDLE rh;
    NTSTATUS st = Fat32OpenReadFile(fat_path, &rh);
    if (!NT_SUCCESS(st)) return st;
    if ((uint64_t)rh.FileSize != expected_size) {
        return STATUS_CRC_ERROR;
    }

    APEX_INSTALL_SHA256_CTX sha;
    ApexInstallSha256Init(&sha);

    uint64_t pos = 0ULL;
    while (pos < expected_size) {
        uint64_t rem = expected_size - pos;
        uint32_t want = (rem > (uint64_t)scratch_cap) ? scratch_cap : (uint32_t)rem;
        ULONG got = 0U;
        st = Fat32ReadFileRange(&rh, (ULONG)pos, scratch_buf, (ULONG)want, &got);
        if (!NT_SUCCESS(st) || got != (ULONG)want) {
            return STATUS_DATA_ERROR;
        }
        ApexInstallSha256Update(&sha, scratch_buf, (SIZE_T)got);
        pos += (uint64_t)got;
    }

    uint8_t actual[32];
    ApexInstallSha256Final(&sha, actual);
    if (!m68_mem_eq(actual, expected_sha256, 32U)) {
        return STATUS_CRC_ERROR;
    }
    return STATUS_SUCCESS;
}

/* ============================================================================
 * BIOS MBR GRUB 2.14 Bootloader Installation (preserves 0x1BE..0x1FD & 0x55AA)
 * ============================================================================ */
static NTSTATUS m68_install_bios_grub_raw(uint32_t disk_id,
                                          const M68_INSTALL_OPTIONS *opts,
                                          const APEX_INSTALL_PKG_ENTRY *boot_img_ent,
                                          const APEX_INSTALL_PKG_ENTRY *core_img_ent,
                                          uint8_t *scratch_buf,
                                          uint32_t scratch_cap) {
    if (!boot_img_ent || !core_img_ent) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (boot_img_ent->Size < 440ULL || boot_img_ent->Size > 512ULL) {
        return STATUS_INVALID_PARAMETER;
    }
    uint64_t core_max = (uint64_t)M68_INST_BIOS_GAP_MAX_SECS * 512ULL;
    if (core_img_ent->Size == 0ULL || core_img_ent->Size > core_max) {
        return STATUS_BUFFER_OVERFLOW;
    }

    /* 1. Read existing MBR LBA 0 (written by ApexPartConvertMbr + ApexPartCreate + SetActive) */
    uint8_t mbr_sec[512];
    NTSTATUS st = ApexBlkReadSectors(disk_id, 0ULL, 1U, mbr_sec);
    if (!NT_SUCCESS(st)) return st;
    if (mbr_sec[510] != 0x55U || mbr_sec[511] != 0xAAU) {
        return STATUS_DATA_ERROR;
    }

    /* Save partition table & disk signature [440..511] verbatim */
    uint8_t saved_tail[72];
    m68_copy(saved_tail, &mbr_sec[440], 72U);

    /* Read GRUB boot.img bootstrap code [0..439] */
    uint8_t boot_raw[512];
    m68_zero(boot_raw, sizeof(boot_raw));
    uint32_t got = 0U;
    st = opts->PkgReadFn(opts->PkgReadCtx, boot_img_ent->Offset, boot_raw, (uint32_t)boot_img_ent->Size, &got);
    if (!NT_SUCCESS(st) || got != (uint32_t)boot_img_ent->Size) {
        return STATUS_DATA_ERROR;
    }

    /* Splice boot.img[0..439] + preserved [440..511] (0x1BE..0x1FD + 0x55AA untouched) */
    m68_copy(mbr_sec, boot_raw, 440U);
    m68_copy(&mbr_sec[440], saved_tail, 72U);

    /* 2. Write GRUB core.img into post-MBR gap LBA 1..core_secs */
    uint32_t chunk_secs = scratch_cap / 512U;
    if (chunk_secs == 0U) return STATUS_INVALID_PARAMETER;
    uint32_t chunk_bytes = chunk_secs * 512U;

    uint64_t pos = 0ULL;
    uint64_t cur_lba = 1ULL;
    while (pos < core_img_ent->Size) {
        uint64_t rem = core_img_ent->Size - pos;
        uint32_t want = (rem > (uint64_t)chunk_bytes) ? chunk_bytes : (uint32_t)rem;
        uint32_t secs = (want + 511U) / 512U;
        m68_zero(scratch_buf, (SIZE_T)secs * 512U);
        got = 0U;
        st = opts->PkgReadFn(opts->PkgReadCtx, core_img_ent->Offset + pos, scratch_buf, want, &got);
        if (!NT_SUCCESS(st) || got != want) return STATUS_DATA_ERROR;
        st = ApexBlkWriteSectors(disk_id, cur_lba, secs, scratch_buf);
        if (!NT_SUCCESS(st)) return st;
        cur_lba += (uint64_t)secs;
        pos += (uint64_t)want;
    }

    /* Zero remaining embed gap tail up to LBA 2047 */
    m68_zero(scratch_buf, chunk_bytes);
    while (cur_lba <= (uint64_t)M68_INST_BIOS_GAP_MAX_SECS) {
        uint64_t rem_secs = (uint64_t)M68_INST_BIOS_GAP_MAX_SECS - cur_lba + 1ULL;
        uint32_t secs = (rem_secs > (uint64_t)chunk_secs) ? chunk_secs : (uint32_t)rem_secs;
        st = ApexBlkWriteSectors(disk_id, cur_lba, secs, scratch_buf);
        if (!NT_SUCCESS(st)) return st;
        cur_lba += (uint64_t)secs;
    }

    /* 3. Write spliced MBR LBA 0 */
    return ApexBlkWriteSectors(disk_id, 0ULL, 1U, mbr_sec);
}

/* ============================================================================
 * First-Boot & OOBE Registry Seeding (Deliverable 9 — Atomic Dual-Copy APXH)
 * ============================================================================ */
NTSTATUS M68InstallSeedRegistryOnMountedVol(const char *install_version,
                                            BOOLEAN unattended_oobe,
                                            const char *hostname) {
    const char *ver = (install_version && install_version[0] != '\0') ? install_version : "0.5.4.3";
    const char *host = (hostname && hostname[0] != '\0') ? hostname : "PARAGON-PC";

    CMLIB_BUILDER *builder = (CMLIB_BUILDER *)ExAllocatePoolWithTag(sizeof(CMLIB_BUILDER), M68_INST_POOL_TAG);
    if (!builder) return STATUS_NO_MEMORY;
    CmlibBuilderInit(builder);

    /* Load existing \APEX\SYSTEM.HIV if present and valid (preserve all prior keys) */
    uint8_t *existing = NULL;
    SIZE_T existing_sz = 0U;
    if (NT_SUCCESS(Fat32ReadWholeFile("\\APEX\\SYSTEM.HIV", &existing, &existing_sz)) && existing) {
        NTSTATUS lst = CmlibBuilderLoadFromHive(builder, existing, existing_sz);
        ExFreePoolWithTag(existing, 0x33544146U); /* 'FAT3' */
        if (!NT_SUCCESS(lst)) {
            CmlibBuilderInit(builder);
        }
    }

    uint32_t dw_oobe = unattended_oobe ? 1U : 0U;
    uint32_t dw_one  = 1U;
    const char *shell_path = "\\APEX\\PARAGONSHELL.EXE";

    NTSTATUS st = STATUS_SUCCESS;
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder, "SYSTEM\\Setup", "OobeComplete",
                                  REG_DWORD, (const uint8_t *)&dw_oobe, 4U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder, "SYSTEM\\Setup", "InstallVersion",
                                  REG_SZ, (const uint8_t *)ver, (uint32_t)m68_strlen(ver) + 1U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder,
                                  "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                                  "Shell",
                                  REG_SZ, (const uint8_t *)shell_path, (uint32_t)m68_strlen(shell_path) + 1U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder, "SYSTEM\\Select", "Current",
                                  REG_DWORD, (const uint8_t *)&dw_one, 4U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder, "SYSTEM\\Select", "Default",
                                  REG_DWORD, (const uint8_t *)&dw_one, 4U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder, "SYSTEM\\Select", "LastKnownGood",
                                  REG_DWORD, (const uint8_t *)&dw_one, 4U);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(builder,
                                  "SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ComputerName",
                                  "ComputerName",
                                  REG_SZ, (const uint8_t *)host, (uint32_t)m68_strlen(host) + 1U);
    }

    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(builder, M68_INST_POOL_TAG);
        return st;
    }

    const SIZE_T hive_cap = 65536U;
    uint8_t *hive_out = (uint8_t *)ExAllocatePoolWithTag(hive_cap, M68_INST_POOL_TAG);
    if (!hive_out) {
        ExFreePoolWithTag(builder, M68_INST_POOL_TAG);
        return STATUS_NO_MEMORY;
    }

    SIZE_T hive_len = 0U;
    st = CmlibBuilderFinalize(builder, hive_out, hive_cap, &hive_len);
    ExFreePoolWithTag(builder, M68_INST_POOL_TAG);
    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(hive_out, M68_INST_POOL_TAG);
        return st;
    }

    st = CmlibValidateHive(hive_out, hive_len);
    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(hive_out, M68_INST_POOL_TAG);
        return st;
    }

    st = m68_ensure_parent_dirs("\\APEX\\SYSTEM.HIV");
    if (NT_SUCCESS(st)) {
        /* M67 dual-copy atomic hive write: write backup copy first, then active SYSTEM.HIV */
        st = Fat32WriteWholeFile("\\APEX\\SYSTEM.BAK", hive_out, hive_len, 2U);
    }
    if (NT_SUCCESS(st)) {
        st = Fat32WriteWholeFile("\\APEX\\SYSTEM.HIV", hive_out, hive_len, 2U);
    }

    ExFreePoolWithTag(hive_out, M68_INST_POOL_TAG);
    return st;
}

/* ============================================================================
 * Main Multi-Bus Self-Contained Install Engine Entry Point
 * ============================================================================ */
static const APEX_INSTALL_PKG_ENTRY *m68_find_entry(const APEX_INSTALL_MANIFEST *man,
                                                    const char *suffix_or_path,
                                                    BOOLEAN exact) {
    for (uint32_t i = 0U; i < man->EntryCount; ++i) {
        if (exact) {
            if (m68_streq_ci(man->Entries[i].DestPath, suffix_or_path)) {
                return &man->Entries[i];
            }
        } else {
            if (m68_ends_with_ci(man->Entries[i].DestPath, suffix_or_path)) {
                return &man->Entries[i];
            }
        }
    }
    return NULL;
}

static BOOLEAN m68_is_raw_mbr_boot_entry(const APEX_INSTALL_PKG_ENTRY *ent) {
    if (ent->TargetPart != APEX_INSTALL_PART_BOOT) return FALSE;
    return (m68_ends_with_ci(ent->DestPath, "\\boot.img") ||
            m68_ends_with_ci(ent->DestPath, "\\core.img")) ? TRUE : FALSE;
}

NTSTATUS M68InstallRun(const M68_INSTALL_OPTIONS *opts, M68_INSTALL_RESULT *out_res) {
    M68_INSTALL_RESULT local_res;
    m68_zero(&local_res, sizeof(local_res));
    local_res.Outcome        = M68_INSTALL_FAILED_PRE_WRITE;
    local_res.Status         = STATUS_INVALID_PARAMETER;
    local_res.FailedStage    = M68_STAGE_VALIDATE;
    local_res.TargetModified = FALSE;

    if (!opts || !opts->ManifestBuf || opts->ManifestSize == 0U || !opts->PkgReadFn) {
        if (out_res) *out_res = local_res;
        return STATUS_INVALID_PARAMETER;
    }

    BOOLEAN use_uefi = FALSE;
    if (opts->Mode == M68_INSTALL_MODE_UEFI_GPT) {
        use_uefi = TRUE;
    } else if (opts->Mode == M68_INSTALL_MODE_BIOS_MBR) {
        use_uefi = FALSE;
    } else {
        use_uefi = opts->FirmwareIsUefi ? TRUE : FALSE;
    }
    local_res.UsedUefiGpt = use_uefi;

    m68_emit_progress(opts, M68_STAGE_VALIDATE, 0U, 0U, 0ULL, 0ULL, "Validating target disk and PARAGON.PKG");

    /* Stage 0 (Pre-write): Explicit wipe confirmation gate */
    if (!opts->ConfirmWipe) {
        local_res.Status = STATUS_ACCESS_DENIED;
        if (out_res) *out_res = local_res;
        return STATUS_ACCESS_DENIED;
    }

    /* Allocate manifest + bounded <= 16 KiB streaming scratch buffer under 'InSt' tag */
    APEX_INSTALL_MANIFEST *man = (APEX_INSTALL_MANIFEST *)ExAllocatePoolWithTag(
        sizeof(APEX_INSTALL_MANIFEST), M68_INST_POOL_TAG);
    uint8_t *scratch = (uint8_t *)ExAllocatePoolWithTag(M68_INST_CHUNK_BYTES, M68_INST_POOL_TAG);
    if (!man || !scratch) {
        if (man) ExFreePoolWithTag(man, M68_INST_POOL_TAG);
        if (scratch) ExFreePoolWithTag(scratch, M68_INST_POOL_TAG);
        local_res.Status = STATUS_NO_MEMORY;
        if (out_res) *out_res = local_res;
        return STATUS_NO_MEMORY;
    }

    NTSTATUS st = ApexInstallManifestParse(opts->ManifestBuf, opts->ManifestSize, man);
    if (!NT_SUCCESS(st) || man->EntryCount == 0U) {
        local_res.Status = NT_SUCCESS(st) ? STATUS_DATA_ERROR : st;
        goto fail_cleanup;
    }

    /* Validate target disk eligibility & dynamic minimum capacity BEFORE any write */
    APEX_BLK_DISK_INFO dinfo;
    st = ApexBlkGetDiskInfo(opts->TargetDiskId, &dinfo);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    uint64_t min_bytes = M68InstallCalcMinDiskBytes(man, use_uefi, opts->MinDiskMiBOverride);
    M68_INSTALL_DISK_CANDIDATE cand;
    m68_evaluate_disk(&dinfo, min_bytes, use_uefi, &cand);
    if (!cand.Eligible) {
        local_res.Status = (dinfo.Flags & (APEX_BLK_FLAG_READONLY | APEX_BLK_FLAG_INSTALL_MEDIA))
                         ? STATUS_ACCESS_DENIED : STATUS_DISK_FULL;
        goto fail_cleanup;
    }

    APEX_BLOCK_DEV *raw_bdev = ApexBlkGetBlockDev(opts->TargetDiskId);
    if (!raw_bdev) {
        local_res.Status = STATUS_INVALID_DEVICE_STATE;
        goto fail_cleanup;
    }

    /* Verify required payload entries exist (M44-03: zero synthetic/stub fallback) */
    const APEX_INSTALL_PKG_ENTRY *krnl_ent = m68_find_entry(man, "\\boot\\apex_krnl64.elf", TRUE);
    const APEX_INSTALL_PKG_ENTRY *efi_ent  = m68_find_entry(man, "\\EFI\\BOOT\\BOOTX64.EFI", TRUE);
    const APEX_INSTALL_PKG_ENTRY *boot_ent = m68_find_entry(man, "\\boot.img", FALSE);
    const APEX_INSTALL_PKG_ENTRY *core_ent = m68_find_entry(man, "\\core.img", FALSE);

    if (!krnl_ent || krnl_ent->Size < 64ULL) {
        local_res.Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto fail_cleanup;
    }
    if (use_uefi) {
        if (!efi_ent || efi_ent->Size < 64ULL) {
            local_res.Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto fail_cleanup;
        }
    } else {
        if (!boot_ent || boot_ent->Size < 440ULL || !core_ent || core_ent->Size == 0ULL) {
            local_res.Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto fail_cleanup;
        }
    }

    /* Verify PARAGON.PKG header + full entry SHA-256 digests BEFORE touching LBA 0 */
    uint8_t pkg_hdr[64];
    uint32_t got_hdr = 0U;
    st = opts->PkgReadFn(opts->PkgReadCtx, 0ULL, pkg_hdr, 64U, &got_hdr);
    if (!NT_SUCCESS(st) || got_hdr != 64U) {
        local_res.Status = NT_SUCCESS(st) ? STATUS_DATA_ERROR : st;
        goto fail_cleanup;
    }
    st = ApexInstallPkgVerifyHeader(pkg_hdr, man);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }
    uint32_t pre_verified = 0U;
    st = ApexInstallPkgVerifyAll(opts->PkgReadFn, opts->PkgReadCtx, man,
                                 scratch, M68_INST_CHUNK_BYTES, &pre_verified);
    if (!NT_SUCCESS(st) || pre_verified != man->EntryCount) {
        local_res.Status = NT_SUCCESS(st) ? STATUS_CRC_ERROR : st;
        goto fail_cleanup;
    }

    /* Count total files & bytes to copy */
    uint32_t total_files = 0U;
    uint64_t total_bytes = 0ULL;
    for (uint32_t i = 0U; i < man->EntryCount; ++i) {
        const APEX_INSTALL_PKG_ENTRY *e = &man->Entries[i];
        if (m68_is_raw_mbr_boot_entry(e)) continue;
        if (!use_uefi && e->TargetPart == APEX_INSTALL_PART_ESP) continue;
        if (use_uefi && e->TargetPart == APEX_INSTALL_PART_BOOT) continue;
        total_files++;
        total_bytes += e->Size;
    }

    /* ========================================================================
     * Stage 1: Partitioning (point of no return — TargetModified = TRUE)
     * ======================================================================== */
    local_res.FailedStage    = M68_STAGE_PARTITION;
    local_res.Outcome        = M68_INSTALL_FAILED_MID_WRITE;
    local_res.TargetModified = TRUE;
    m68_emit_progress(opts, M68_STAGE_PARTITION, 0U, total_files, 0ULL, total_bytes,
                      use_uefi ? "Creating UEFI GPT + 64 MiB ESP layout" : "Creating Legacy BIOS MBR layout");

    st = ApexPartClean(opts->TargetDiskId);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    uint32_t esp_idx = 0U;
    uint32_t sys_idx = 0U;
    if (use_uefi) {
        st = ApexPartConvertGpt(opts->TargetDiskId);
        if (NT_SUCCESS(st)) {
            st = ApexPartCreate(opts->TargetDiskId, APEX_PART_KIND_ESP, M68_INST_ESP_SIZE_MIB, &esp_idx);
        }
        if (NT_SUCCESS(st)) {
            st = ApexPartCreate(opts->TargetDiskId, APEX_PART_KIND_FAT32, 0ULL, &sys_idx);
        }
    } else {
        st = ApexPartConvertMbr(opts->TargetDiskId);
        if (NT_SUCCESS(st)) {
            st = ApexPartCreate(opts->TargetDiskId, APEX_PART_KIND_FAT32, 0ULL, &sys_idx);
        }
        if (NT_SUCCESS(st)) {
            st = ApexPartSetActive(opts->TargetDiskId, sys_idx);
        }
    }
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    /* Read back exact partition start LBAs and lengths */
    APEX_PART_ENTRY_INFO parts[APEX_BLK_MAX_PARTS_PER_DISK];
    uint32_t pcnt = 0U;
    uint32_t scheme = APEX_SCHEME_RAW;
    st = ApexPartInspectDisk(opts->TargetDiskId, parts, APEX_BLK_MAX_PARTS_PER_DISK, &pcnt, &scheme);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    uint64_t esp_lba = 0ULL, esp_secs = 0ULL;
    uint64_t sys_lba = 0ULL, sys_secs = 0ULL;
    for (uint32_t i = 0U; i < pcnt; ++i) {
        if (use_uefi && parts[i].PartIndex == esp_idx) {
            esp_lba  = parts[i].StartLba;
            esp_secs = parts[i].SectorCount;
        }
        if (parts[i].PartIndex == sys_idx) {
            sys_lba  = parts[i].StartLba;
            sys_secs = parts[i].SectorCount;
        }
    }
    if (sys_secs == 0ULL || (use_uefi && esp_secs == 0ULL)) {
        local_res.Status = STATUS_DATA_ERROR;
        goto fail_cleanup;
    }

    local_res.EspPartIndex = esp_idx;
    local_res.SysPartIndex = sys_idx;
    local_res.EspStartLba  = esp_lba;
    local_res.EspSectors   = esp_secs;
    local_res.SysStartLba  = sys_lba;
    local_res.SysSectors   = sys_secs;

    /* ========================================================================
     * Stage 2: Formatting (FAT32 on ESP and/or System volume)
     * ======================================================================== */
    local_res.FailedStage = M68_STAGE_FORMAT;
    m68_emit_progress(opts, M68_STAGE_FORMAT, 0U, total_files, 0ULL, total_bytes,
                      "Formatting FAT32 target volumes");

    if (use_uefi) {
        st = ApexPartFormat(opts->TargetDiskId, esp_idx, APEX_FS_FAT32, "PARAGON_ESP");
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }
    }
    st = ApexPartFormat(opts->TargetDiskId, sys_idx, APEX_FS_FAT32, "PARAGON_OS");
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    /* ========================================================================
     * Stage 3: Bootloader Installation (UEFI ESP or BIOS MBR+core.img)
     * ======================================================================== */
    local_res.FailedStage = M68_STAGE_BOOTLOADER;
    m68_emit_progress(opts, M68_STAGE_BOOTLOADER, 0U, total_files, 0ULL, total_bytes,
                      use_uefi ? "Installing UEFI ESP bootloader" : "Installing Legacy BIOS GRUB 2.14");

    APEX_BLK_SLICE_CTX esp_slice_ctx;
    APEX_BLOCK_DEV     esp_slice_dev;
    APEX_BLK_SLICE_CTX sys_slice_ctx;
    APEX_BLOCK_DEV     sys_slice_dev;
    ApexBlkInitSlice(&sys_slice_dev, &sys_slice_ctx, raw_bdev, sys_lba, sys_secs, FALSE);

    uint32_t files_done = 0U;
    uint64_t bytes_done = 0ULL;

    if (use_uefi) {
        ApexBlkInitSlice(&esp_slice_dev, &esp_slice_ctx, raw_bdev, esp_lba, esp_secs, FALSE);
        st = Fat32MountBlockDev(&esp_slice_dev);
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }

        /* Stream all ESP-tagged entries onto ESP */
        for (uint32_t i = 0U; i < man->EntryCount; ++i) {
            const APEX_INSTALL_PKG_ENTRY *e = &man->Entries[i];
            if (e->TargetPart != APEX_INSTALL_PART_ESP) continue;
            st = m68_stream_entry_to_fat32(opts, e, NULL);
            if (!NT_SUCCESS(st)) {
                Fat32RestorePrimaryVolume();
                local_res.Status = st;
                goto fail_cleanup;
            }
            files_done++;
            bytes_done += e->Size;
            m68_emit_progress(opts, M68_STAGE_BOOTLOADER, files_done, total_files, bytes_done, total_bytes, e->DestPath);
        }

        /* Also place kernel + grub.cfg on ESP for self-contained UEFI boot */
        st = m68_stream_entry_to_fat32(opts, krnl_ent, "\\boot\\apex_krnl64.elf");
        if (NT_SUCCESS(st)) {
            st = m68_ensure_parent_dirs("\\EFI\\BOOT\\grub.cfg");
        }
        if (NT_SUCCESS(st)) {
            st = Fat32WriteWholeFile("\\EFI\\BOOT\\grub.cfg",
                                     (const uint8_t *)k_M68UefiGrubCfg,
                                     m68_strlen(k_M68UefiGrubCfg), 2U);
        }
        if (NT_SUCCESS(st)) {
            st = m68_ensure_parent_dirs("\\boot\\grub\\grub.cfg");
        }
        if (NT_SUCCESS(st)) {
            st = Fat32WriteWholeFile("\\boot\\grub\\grub.cfg",
                                     (const uint8_t *)k_M68UefiGrubCfg,
                                     m68_strlen(k_M68UefiGrubCfg), 2U);
        }
        Fat32RestorePrimaryVolume();
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }
    } else {
        st = m68_install_bios_grub_raw(opts->TargetDiskId, opts, boot_ent, core_ent,
                                       scratch, M68_INST_CHUNK_BYTES);
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }
    }

    /* ========================================================================
     * Stage 4: Chunked Streaming Copy of System Payload to FAT32 LFN Volume
     * ======================================================================== */
    local_res.FailedStage = M68_STAGE_COPY_FILES;
    st = Fat32MountBlockDev(&sys_slice_dev);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    BOOLEAN wrote_bios_grub_cfg = FALSE;
    for (uint32_t i = 0U; i < man->EntryCount; ++i) {
        const APEX_INSTALL_PKG_ENTRY *e = &man->Entries[i];
        if (m68_is_raw_mbr_boot_entry(e)) continue;
        if (e->TargetPart == APEX_INSTALL_PART_ESP) continue;
        if (use_uefi && e->TargetPart == APEX_INSTALL_PART_BOOT) continue;

        st = m68_stream_entry_to_fat32(opts, e, NULL);
        if (!NT_SUCCESS(st)) {
            Fat32RestorePrimaryVolume();
            local_res.Status = st;
            goto fail_cleanup;
        }
        if (!use_uefi && m68_streq_ci(e->DestPath, "\\boot\\grub\\grub.cfg")) {
            wrote_bios_grub_cfg = TRUE;
        }
        files_done++;
        bytes_done += e->Size;
        m68_emit_progress(opts, M68_STAGE_COPY_FILES, files_done, total_files, bytes_done, total_bytes, e->DestPath);
    }

    if (!use_uefi && !wrote_bios_grub_cfg) {
        st = m68_ensure_parent_dirs("\\boot\\grub\\grub.cfg");
        if (NT_SUCCESS(st)) {
            st = Fat32WriteWholeFile("\\boot\\grub\\grub.cfg",
                                     (const uint8_t *)k_M68BiosGrubCfg,
                                     m68_strlen(k_M68BiosGrubCfg), 2U);
        }
        if (!NT_SUCCESS(st)) {
            Fat32RestorePrimaryVolume();
            local_res.Status = st;
            goto fail_cleanup;
        }
    }

    Fat32RestorePrimaryVolume();
    st = ApexBlkFlush(opts->TargetDiskId);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    local_res.FilesInstalled = files_done;
    local_res.BytesInstalled = bytes_done;

    /* ========================================================================
     * Stage 5: Post-Write Full-File SHA-256 Verification (Zero 4 KiB Cap)
     * ======================================================================== */
    local_res.FailedStage = M68_STAGE_VERIFY_SHA256;
    local_res.Outcome     = M68_INSTALL_FAILED_VERIFY;
    m68_emit_progress(opts, M68_STAGE_VERIFY_SHA256, 0U, total_files, 0ULL, total_bytes,
                      "Verifying installed files (full SHA-256)");

    uint32_t verified_cnt = 0U;
    if (use_uefi) {
        st = Fat32MountBlockDev(&esp_slice_dev);
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }
        for (uint32_t i = 0U; i < man->EntryCount; ++i) {
            const APEX_INSTALL_PKG_ENTRY *e = &man->Entries[i];
            if (e->TargetPart != APEX_INSTALL_PART_ESP) continue;
            st = m68_verify_fat32_file_sha256(e->DestPath, e->Size, e->Sha256,
                                              scratch, M68_INST_CHUNK_BYTES);
            if (!NT_SUCCESS(st)) {
                Fat32RestorePrimaryVolume();
                local_res.Status = st;
                goto fail_cleanup;
            }
            verified_cnt++;
        }
        /* Verify ESP kernel copy */
        st = m68_verify_fat32_file_sha256("\\boot\\apex_krnl64.elf", krnl_ent->Size, krnl_ent->Sha256,
                                          scratch, M68_INST_CHUNK_BYTES);
        Fat32RestorePrimaryVolume();
        if (!NT_SUCCESS(st)) {
            local_res.Status = st;
            goto fail_cleanup;
        }
    }

    st = Fat32MountBlockDev(&sys_slice_dev);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }
    for (uint32_t i = 0U; i < man->EntryCount; ++i) {
        const APEX_INSTALL_PKG_ENTRY *e = &man->Entries[i];
        if (m68_is_raw_mbr_boot_entry(e)) continue;
        if (e->TargetPart == APEX_INSTALL_PART_ESP) continue;
        if (use_uefi && e->TargetPart == APEX_INSTALL_PART_BOOT) continue;

        st = m68_verify_fat32_file_sha256(e->DestPath, e->Size, e->Sha256,
                                          scratch, M68_INST_CHUNK_BYTES);
        if (!NT_SUCCESS(st)) {
            Fat32RestorePrimaryVolume();
            local_res.Status = st;
            goto fail_cleanup;
        }
        verified_cnt++;
        m68_emit_progress(opts, M68_STAGE_VERIFY_SHA256, verified_cnt, total_files,
                          bytes_done, total_bytes, e->DestPath);
    }
    local_res.FilesVerified = verified_cnt;

    /* ========================================================================
     * Stage 6: First-Boot & OOBE Registry Seeding (SYSTEM.HIV)
     * ======================================================================== */
    local_res.FailedStage = M68_STAGE_SEED_REGISTRY;
    local_res.Outcome     = M68_INSTALL_FAILED_MID_WRITE;
    m68_emit_progress(opts, M68_STAGE_SEED_REGISTRY, verified_cnt, total_files,
                      bytes_done, total_bytes, "Seeding first-boot SYSTEM.HIV");

    st = M68InstallSeedRegistryOnMountedVol(opts->InstallVersion, opts->UnattendedOobe, opts->Hostname);
    Fat32RestorePrimaryVolume();
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }
    local_res.RegistrySeeded = TRUE;

    st = ApexBlkFlush(opts->TargetDiskId);
    if (!NT_SUCCESS(st)) {
        local_res.Status = st;
        goto fail_cleanup;
    }

    local_res.Outcome     = M68_INSTALL_SUCCESS;
    local_res.Status      = STATUS_SUCCESS;
    local_res.FailedStage = M68_STAGE_COMPLETE;
    m68_emit_progress(opts, M68_STAGE_COMPLETE, verified_cnt, total_files,
                      bytes_done, total_bytes, "Installation complete");

fail_cleanup:
    ExFreePoolWithTag(scratch, M68_INST_POOL_TAG);
    ExFreePoolWithTag(man, M68_INST_POOL_TAG);
    if (out_res) *out_res = local_res;
    return local_res.Status;
}
