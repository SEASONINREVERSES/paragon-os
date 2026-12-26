/* ============================================================================
 * Paragon OS Milestone 68.1: Deterministic Install Payload Container Reader
 * Freestanding C11 (zero libc, zero FP/SSE, zero heap allocations).
 * ============================================================================ */

#include "apex_install_pkg.h"

static const uint32_t g_Sha256K[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U,
    0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U,
    0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU,
    0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U,
    0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U,
    0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U,
    0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U,
    0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U,
    0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
};

static inline uint32_t sha_rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

static void sha256_transform(APEX_INSTALL_SHA256_CTX *ctx, const uint8_t blk[64]) {
    uint32_t w[64];
    for (uint32_t i = 0U; i < 16U; ++i) {
        w[i] = ((uint32_t)blk[i * 4U] << 24)
             | ((uint32_t)blk[i * 4U + 1U] << 16)
             | ((uint32_t)blk[i * 4U + 2U] << 8)
             | ((uint32_t)blk[i * 4U + 3U]);
    }
    for (uint32_t i = 16U; i < 64U; ++i) {
        uint32_t s0 = sha_rotr32(w[i - 15U], 7U) ^ sha_rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = sha_rotr32(w[i - 2U], 17U) ^ sha_rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = ctx->State[0], b = ctx->State[1], c = ctx->State[2], d = ctx->State[3];
    uint32_t e = ctx->State[4], f = ctx->State[5], g = ctx->State[6], h = ctx->State[7];

    for (uint32_t i = 0U; i < 64U; ++i) {
        uint32_t S1 = sha_rotr32(e, 6U) ^ sha_rotr32(e, 11U) ^ sha_rotr32(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + g_Sha256K[i] + w[i];
        uint32_t S0 = sha_rotr32(a, 2U) ^ sha_rotr32(a, 13U) ^ sha_rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->State[0] += a; ctx->State[1] += b; ctx->State[2] += c; ctx->State[3] += d;
    ctx->State[4] += e; ctx->State[5] += f; ctx->State[6] += g; ctx->State[7] += h;
}

void ApexInstallSha256Init(APEX_INSTALL_SHA256_CTX *ctx) {
    if (!ctx) return;
    ctx->State[0] = 0x6A09E667U; ctx->State[1] = 0xBB67AE85U;
    ctx->State[2] = 0x3C6EF372U; ctx->State[3] = 0xA54FF53AU;
    ctx->State[4] = 0x510E527FU; ctx->State[5] = 0x9B05688CU;
    ctx->State[6] = 0x1F83D9ABU; ctx->State[7] = 0x5BE0CD19U;
    ctx->BitCount = 0ULL;
    ctx->BufLen   = 0U;
}

void ApexInstallSha256Update(APEX_INSTALL_SHA256_CTX *ctx, const uint8_t *data, SIZE_T len) {
    if (!ctx || (!data && len > 0U)) return;
    ctx->BitCount += (uint64_t)len * 8ULL;
    SIZE_T i = 0U;
    while (i < len) {
        uint32_t space = 64U - ctx->BufLen;
        SIZE_T rem = len - i;
        uint32_t take = (rem < (SIZE_T)space) ? (uint32_t)rem : space;
        for (uint32_t j = 0U; j < take; ++j) {
            ctx->Buffer[ctx->BufLen + j] = data[i + j];
        }
        ctx->BufLen += take;
        i += take;
        if (ctx->BufLen == 64U) {
            sha256_transform(ctx, ctx->Buffer);
            ctx->BufLen = 0U;
        }
    }
}

void ApexInstallSha256Final(APEX_INSTALL_SHA256_CTX *ctx, uint8_t out_digest[32]) {
    if (!ctx || !out_digest) return;
    ctx->Buffer[ctx->BufLen++] = 0x80U;
    if (ctx->BufLen > 56U) {
        while (ctx->BufLen < 64U) ctx->Buffer[ctx->BufLen++] = 0x00U;
        sha256_transform(ctx, ctx->Buffer);
        ctx->BufLen = 0U;
    }
    while (ctx->BufLen < 56U) ctx->Buffer[ctx->BufLen++] = 0x00U;
    for (uint32_t i = 0U; i < 8U; ++i) {
        ctx->Buffer[56U + i] = (uint8_t)((ctx->BitCount >> (56U - i * 8U)) & 0xFFULL);
    }
    sha256_transform(ctx, ctx->Buffer);
    for (uint32_t i = 0U; i < 8U; ++i) {
        out_digest[i * 4U]      = (uint8_t)((ctx->State[i] >> 24) & 0xFFU);
        out_digest[i * 4U + 1U] = (uint8_t)((ctx->State[i] >> 16) & 0xFFU);
        out_digest[i * 4U + 2U] = (uint8_t)((ctx->State[i] >> 8) & 0xFFU);
        out_digest[i * 4U + 3U] = (uint8_t)(ctx->State[i] & 0xFFU);
    }
}

void ApexInstallSha256FormatHex(const uint8_t digest[32], char out_hex[65]) {
    static const char hex[16] = "0123456789abcdef";
    if (!digest || !out_hex) return;
    for (uint32_t i = 0U; i < 32U; ++i) {
        out_hex[i * 2U]      = hex[(digest[i] >> 4) & 0x0FU];
        out_hex[i * 2U + 1U] = hex[digest[i] & 0x0FU];
    }
    out_hex[64] = '\0';
}

static void pkg_zero(void *dst, SIZE_T n) {
    uint8_t *p = (uint8_t *)dst;
    for (SIZE_T i = 0U; i < n; ++i) p[i] = 0U;
}

static uint32_t pkg_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t pkg_le64(const uint8_t *p) {
    return (uint64_t)pkg_le32(p) | ((uint64_t)pkg_le32(p + 4) << 32);
}

static BOOLEAN pkg_starts_with(const char *s, SIZE_T len, const char *prefix) {
    SIZE_T i = 0U;
    while (prefix[i] != '\0') {
        if (i >= len || s[i] != prefix[i]) return FALSE;
        i++;
    }
    return TRUE;
}

static BOOLEAN pkg_parse_u64(const char *s, SIZE_T len, uint64_t *out) {
    if (!s || len == 0U || !out) return FALSE;
    uint64_t val = 0ULL;
    for (SIZE_T i = 0U; i < len; ++i) {
        char ch = s[i];
        if (ch < '0' || ch > '9') return FALSE;
        uint64_t d = (uint64_t)(ch - '0');
        if (val > (0xFFFFFFFFFFFFFFFFULL - d) / 10ULL) return FALSE;
        val = val * 10ULL + d;
    }
    *out = val;
    return TRUE;
}

static int pkg_hex_nibble(char ch) {
    if (ch >= '0' && ch <= '9') return (int)(ch - '0');
    if (ch >= 'a' && ch <= 'f') return (int)(ch - 'a' + 10);
    if (ch >= 'A' && ch <= 'F') return (int)(ch - 'A' + 10);
    return -1;
}

static BOOLEAN pkg_parse_sha256_hex(const char *s, SIZE_T len, uint8_t out[32]) {
    if (!s || len != 64U || !out) return FALSE;
    for (uint32_t i = 0U; i < 32U; ++i) {
        int hi = pkg_hex_nibble(s[i * 2U]);
        int lo = pkg_hex_nibble(s[i * 2U + 1U]);
        if (hi < 0 || lo < 0) return FALSE;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return TRUE;
}

static uint32_t pkg_parse_part(const char *s, SIZE_T len) {
    if (len == 3U && s[0] == 'S' && s[1] == 'Y' && s[2] == 'S') return APEX_INSTALL_PART_SYS;
    if (len == 3U && s[0] == 'E' && s[1] == 'S' && s[2] == 'P') return APEX_INSTALL_PART_ESP;
    if (len == 4U && s[0] == 'B' && s[1] == 'O' && s[2] == 'O' && s[3] == 'T') return APEX_INSTALL_PART_BOOT;
    return APEX_INSTALL_PART_UNKNOWN;
}

const char *ApexInstallPartName(uint32_t part) {
    switch (part) {
        case APEX_INSTALL_PART_SYS:  return "SYS";
        case APEX_INSTALL_PART_ESP:  return "ESP";
        case APEX_INSTALL_PART_BOOT: return "BOOT";
        default:                     return "UNKNOWN";
    }
}

NTSTATUS ApexInstallManifestParse(const char *text, SIZE_T len, APEX_INSTALL_MANIFEST *out_manifest) {
    if (!text || len == 0U || !out_manifest) return STATUS_INVALID_PARAMETER;
    pkg_zero(out_manifest, sizeof(*out_manifest));

    /* Compute SHA-256 of the raw manifest text for header cross-check */
    APEX_INSTALL_SHA256_CTX msha;
    ApexInstallSha256Init(&msha);
    ApexInstallSha256Update(&msha, (const uint8_t *)text, len);
    ApexInstallSha256Final(&msha, out_manifest->ManifestSha256);

    BOOLEAN saw_header = FALSE;
    SIZE_T pos = 0U;
    while (pos < len) {
        SIZE_T line_start = pos;
        while (pos < len && text[pos] != '\n') pos++;
        SIZE_T line_end = pos;
        if (pos < len && text[pos] == '\n') pos++;
        if (line_end > line_start && text[line_end - 1U] == '\r') line_end--;

        const char *ln = text + line_start;
        SIZE_T lsz = line_end - line_start;
        if (lsz == 0U) continue;

        if (ln[0] == '#') {
            if (pkg_starts_with(ln, lsz, "# PARAGON_INSTALL_MANIFEST v1")) {
                saw_header = TRUE;
            }
            continue;
        }
        if (pkg_starts_with(ln, lsz, "VERSION=")) {
            SIZE_T vlen = lsz - 8U;
            if (vlen >= sizeof(out_manifest->Version)) vlen = sizeof(out_manifest->Version) - 1U;
            for (SIZE_T i = 0U; i < vlen; ++i) out_manifest->Version[i] = ln[8U + i];
            out_manifest->Version[vlen] = '\0';
            continue;
        }
        if (pkg_starts_with(ln, lsz, "ENTRY_COUNT=")) {
            uint64_t cnt = 0ULL;
            if (!pkg_parse_u64(ln + 12U, lsz - 12U, &cnt) || cnt > APEX_INSTALL_PKG_MAX_ENTRIES) {
                return STATUS_INVALID_PARAMETER;
            }
            out_manifest->DeclaredEntryCount = (uint32_t)cnt;
            continue;
        }
        if (pkg_starts_with(ln, lsz, "PACKAGE_BYTES=")) {
            uint64_t pb = 0ULL;
            if (!pkg_parse_u64(ln + 14U, lsz - 14U, &pb) || pb < APEX_INSTALL_PKG_ALIGN) {
                return STATUS_INVALID_PARAMETER;
            }
            out_manifest->PackageBytes = pb;
            continue;
        }
        if (pkg_starts_with(ln, lsz, "PACKAGE_SHA256=")) {
            if (!pkg_parse_sha256_hex(ln + 15U, lsz - 15U, out_manifest->PackageSha256)) {
                return STATUS_INVALID_PARAMETER;
            }
            out_manifest->HasPackageSha256 = TRUE;
            continue;
        }
        if (pkg_starts_with(ln, lsz, "PACKAGE=")) {
            continue;
        }
        if (pkg_starts_with(ln, lsz, "FILE|")) {
            if (out_manifest->EntryCount >= APEX_INSTALL_PKG_MAX_ENTRIES) {
                return STATUS_BUFFER_OVERFLOW;
            }
            /* Split 5 fields after "FILE|": PART | DEST_PATH | OFFSET | SIZE | SHA256 */
            SIZE_T fstart[5];
            SIZE_T flen[5];
            uint32_t fi = 0U;
            SIZE_T cur = 5U;
            fstart[0] = cur;
            while (cur <= lsz) {
                if (cur == lsz || ln[cur] == '|') {
                    flen[fi] = cur - fstart[fi];
                    fi++;
                    if (fi == 5U) {
                        if (cur != lsz) return STATUS_INVALID_PARAMETER;
                        break;
                    }
                    if (cur == lsz) return STATUS_INVALID_PARAMETER;
                    cur++;
                    fstart[fi] = cur;
                } else {
                    cur++;
                }
            }
            if (fi != 5U) return STATUS_INVALID_PARAMETER;

            APEX_INSTALL_PKG_ENTRY *e = &out_manifest->Entries[out_manifest->EntryCount];
            pkg_zero(e, sizeof(*e));
            e->TargetPart = pkg_parse_part(ln + fstart[0], flen[0]);
            if (e->TargetPart == APEX_INSTALL_PART_UNKNOWN) return STATUS_INVALID_PARAMETER;
            if (flen[1] == 0U || flen[1] >= sizeof(e->DestPath)) return STATUS_INVALID_PARAMETER;
            for (SIZE_T i = 0U; i < flen[1]; ++i) e->DestPath[i] = ln[fstart[1] + i];
            e->DestPath[flen[1]] = '\0';

            if (!pkg_parse_u64(ln + fstart[2], flen[2], &e->Offset)) return STATUS_INVALID_PARAMETER;
            if ((e->Offset % APEX_INSTALL_PKG_ALIGN) != 0ULL) return STATUS_INVALID_PARAMETER;
            if (!pkg_parse_u64(ln + fstart[3], flen[3], &e->Size)) return STATUS_INVALID_PARAMETER;
            if (!pkg_parse_sha256_hex(ln + fstart[4], flen[4], e->Sha256)) return STATUS_INVALID_PARAMETER;

            out_manifest->EntryCount++;
            continue;
        }
        return STATUS_INVALID_PARAMETER;
    }

    if (!saw_header || out_manifest->EntryCount == 0U) {
        return STATUS_INVALID_PARAMETER;
    }
    if (out_manifest->DeclaredEntryCount != 0U &&
        out_manifest->DeclaredEntryCount != out_manifest->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (out_manifest->PackageBytes < APEX_INSTALL_PKG_ALIGN) {
        return STATUS_INVALID_PARAMETER;
    }
    for (uint32_t i = 0U; i < out_manifest->EntryCount; ++i) {
        const APEX_INSTALL_PKG_ENTRY *e = &out_manifest->Entries[i];
        if (e->Offset < APEX_INSTALL_PKG_ALIGN ||
            e->Offset > out_manifest->PackageBytes ||
            e->Size > out_manifest->PackageBytes - e->Offset) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS ApexInstallPkgVerifyHeader(const uint8_t hdr[64], const APEX_INSTALL_MANIFEST *manifest) {
    if (!hdr || !manifest) return STATUS_INVALID_PARAMETER;
    for (uint32_t i = 0U; i < 8U; ++i) {
        if ((char)hdr[i] != APEX_INSTALL_PKG_MAGIC[i]) return STATUS_CRC_ERROR;
    }
    uint32_t ver       = pkg_le32(hdr + 8U);
    uint32_t hdr_size  = pkg_le32(hdr + 12U);
    uint32_t entries   = pkg_le32(hdr + 16U);
    uint32_t align     = pkg_le32(hdr + 20U);
    uint64_t total_sz  = pkg_le64(hdr + 24U);

    if (ver != APEX_INSTALL_PKG_VERSION ||
        hdr_size != APEX_INSTALL_PKG_ALIGN ||
        align != APEX_INSTALL_PKG_ALIGN ||
        entries != manifest->EntryCount ||
        total_sz != manifest->PackageBytes) {
        return STATUS_CRC_ERROR;
    }
    for (uint32_t i = 0U; i < 32U; ++i) {
        if (hdr[32U + i] != manifest->ManifestSha256[i]) {
            return STATUS_CRC_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS ApexInstallPkgStreamEntry(APEX_PKG_READ_RANGE_FN read_fn,
                                   void *read_ctx,
                                   const APEX_INSTALL_PKG_ENTRY *entry,
                                   APEX_PKG_WRITE_CHUNK_FN write_fn,
                                   void *write_ctx,
                                   uint8_t *scratch_buf,
                                   uint32_t scratch_cap) {
    if (!read_fn || !entry || !scratch_buf || scratch_cap == 0U) {
        return STATUS_INVALID_PARAMETER;
    }
    APEX_INSTALL_SHA256_CTX sha;
    ApexInstallSha256Init(&sha);

    uint64_t rem = entry->Size;
    uint64_t off = entry->Offset;
    while (rem > 0ULL) {
        uint32_t chunk = (rem > (uint64_t)scratch_cap) ? scratch_cap : (uint32_t)rem;
        uint32_t got = 0U;
        NTSTATUS st = read_fn(read_ctx, off, scratch_buf, chunk, &got);
        if (!NT_SUCCESS(st)) return st;
        if (got != chunk) return STATUS_UNSUCCESSFUL;

        ApexInstallSha256Update(&sha, scratch_buf, (SIZE_T)got);
        if (write_fn) {
            st = write_fn(write_ctx, scratch_buf, got);
            if (!NT_SUCCESS(st)) return st;
        }
        off += (uint64_t)got;
        rem -= (uint64_t)got;
    }

    uint8_t actual[32];
    ApexInstallSha256Final(&sha, actual);
    for (uint32_t i = 0U; i < 32U; ++i) {
        if (actual[i] != entry->Sha256[i]) {
            return STATUS_CRC_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS ApexInstallPkgVerifyAll(APEX_PKG_READ_RANGE_FN read_fn,
                                 void *read_ctx,
                                 const APEX_INSTALL_MANIFEST *manifest,
                                 uint8_t *scratch_buf,
                                 uint32_t scratch_cap,
                                 uint32_t *out_verified_count) {
    if (out_verified_count) *out_verified_count = 0U;
    if (!read_fn || !manifest || !scratch_buf || scratch_cap < 64U) {
        return STATUS_INVALID_PARAMETER;
    }

    uint8_t hdr[64];
    uint32_t got = 0U;
    NTSTATUS st = read_fn(read_ctx, 0ULL, hdr, 64U, &got);
    if (!NT_SUCCESS(st) || got != 64U) return STATUS_UNSUCCESSFUL;

    st = ApexInstallPkgVerifyHeader(hdr, manifest);
    if (!NT_SUCCESS(st)) return st;

    for (uint32_t i = 0U; i < manifest->EntryCount; ++i) {
        st = ApexInstallPkgStreamEntry(read_fn, read_ctx, &manifest->Entries[i],
                                       NULL, NULL, scratch_buf, scratch_cap);
        if (!NT_SUCCESS(st)) return st;
        if (out_verified_count) *out_verified_count = i + 1U;
    }
    return STATUS_SUCCESS;
}
