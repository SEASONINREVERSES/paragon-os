#ifndef APEX_INSTALL_PKG_H
#define APEX_INSTALL_PKG_H

#include "apex_types.h"

/* ============================================================================
 * Paragon OS Milestone 68.1: Deterministic Install Payload Container Reader
 * Reads and verifies \INSTALL\INSTALL.MAN + \INSTALL\PARAGON.PKG in bounded
 * <= 64 KiB streaming chunks with FIPS 180-4 SHA-256 integrity verification.
 * ============================================================================ */

#define APEX_INSTALL_PKG_MAGIC       "PRGNPKG1"
#define APEX_INSTALL_PKG_VERSION     1U
#define APEX_INSTALL_PKG_ALIGN       4096U
#define APEX_INSTALL_PKG_MAX_ENTRIES 1024U
#define APEX_INSTALL_PKG_MAX_PATH    160U

#ifndef STATUS_CRC_ERROR
#define STATUS_CRC_ERROR ((NTSTATUS)0xC000003FL)
#endif
#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
#endif

typedef enum _APEX_INSTALL_TARGET_PART {
    APEX_INSTALL_PART_UNKNOWN = 0U,
    APEX_INSTALL_PART_SYS     = 1U, /* System FAT32 volume (C:\) */
    APEX_INSTALL_PART_ESP     = 2U, /* UEFI EFI System Partition */
    APEX_INSTALL_PART_BOOT    = 3U  /* Legacy BIOS GRUB boot assets (boot.img/core.img/mods) */
} APEX_INSTALL_TARGET_PART;

typedef struct _APEX_INSTALL_SHA256_CTX {
    uint32_t State[8];
    uint64_t BitCount;
    uint8_t  Buffer[64];
    uint32_t BufLen;
} APEX_INSTALL_SHA256_CTX;

typedef struct _APEX_INSTALL_PKG_ENTRY {
    uint32_t TargetPart; /* APEX_INSTALL_TARGET_PART */
    uint64_t Offset;     /* 4 KiB-aligned offset inside PARAGON.PKG */
    uint64_t Size;       /* Exact payload byte length */
    uint8_t  Sha256[32]; /* Expected FIPS 180-4 SHA-256 digest */
    char     DestPath[APEX_INSTALL_PKG_MAX_PATH];
} APEX_INSTALL_PKG_ENTRY;

typedef struct _APEX_INSTALL_MANIFEST {
    char     Version[32];
    uint32_t EntryCount;
    uint32_t DeclaredEntryCount;
    uint64_t PackageBytes;
    uint8_t  PackageSha256[32];
    BOOLEAN  HasPackageSha256;
    uint8_t  ManifestSha256[32];
    APEX_INSTALL_PKG_ENTRY Entries[APEX_INSTALL_PKG_MAX_ENTRIES];
} APEX_INSTALL_MANIFEST;

/* Callback to read [offset, offset + len) from PARAGON.PKG */
typedef NTSTATUS (*APEX_PKG_READ_RANGE_FN)(void *ctx,
                                           uint64_t offset,
                                           void *buf,
                                           uint32_t len,
                                           uint32_t *out_read);

/* Optional sink callback receiving streamed chunks of an entry */
typedef NTSTATUS (*APEX_PKG_WRITE_CHUNK_FN)(void *ctx,
                                            const uint8_t *data,
                                            uint32_t len);

/* FIPS 180-4 Streaming SHA-256 */
void ApexInstallSha256Init(APEX_INSTALL_SHA256_CTX *ctx);
void ApexInstallSha256Update(APEX_INSTALL_SHA256_CTX *ctx, const uint8_t *data, SIZE_T len);
void ApexInstallSha256Final(APEX_INSTALL_SHA256_CTX *ctx, uint8_t out_digest[32]);
void ApexInstallSha256FormatHex(const uint8_t digest[32], char out_hex[65]);

/* Manifest parsing & package verification/streaming */
NTSTATUS ApexInstallManifestParse(const char *text, SIZE_T len, APEX_INSTALL_MANIFEST *out_manifest);
NTSTATUS ApexInstallPkgVerifyHeader(const uint8_t hdr[64], const APEX_INSTALL_MANIFEST *manifest);
NTSTATUS ApexInstallPkgStreamEntry(APEX_PKG_READ_RANGE_FN read_fn,
                                   void *read_ctx,
                                   const APEX_INSTALL_PKG_ENTRY *entry,
                                   APEX_PKG_WRITE_CHUNK_FN write_fn,
                                   void *write_ctx,
                                   uint8_t *scratch_buf,
                                   uint32_t scratch_cap);
NTSTATUS ApexInstallPkgVerifyAll(APEX_PKG_READ_RANGE_FN read_fn,
                                 void *read_ctx,
                                 const APEX_INSTALL_MANIFEST *manifest,
                                 uint8_t *scratch_buf,
                                 uint32_t scratch_cap,
                                 uint32_t *out_verified_count);
const char *ApexInstallPartName(uint32_t part);

#endif /* APEX_INSTALL_PKG_H */
