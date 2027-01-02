/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Sandboxed Offline Archive Theme Importer
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Imports local disk / USB theme packs (.tar.gz, .tar.xz, .zip) with:
 *   1. Two-phase validation (zero writes to dest_dir if ANY entry fails).
 *   2. Strict extension allowlist + validated Xcursor magic (0x72756358).
 *   3. Hard rejection of .exe/.dll/.so/.sys/.sh/.bat/.cmd/.ps1/.qml/.js/etc.
 *   4. Path-traversal, absolute-path, drive-letter, and bomb-cap guards.
 *   5. FAT32 POSIX symlink flattening (copy + aliases.map) with escape blocking.
 *   6. Auto-detection of .colors, index.theme, cursors/, deco.ini/json,
 *      and .png/.svg wallpapers (<= 4 MiB).
 * ============================================================================ */
#include "paragon_archive.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#ifdef _WIN32
#include <direct.h>
#define paragon_mkdir_one(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define paragon_mkdir_one(p) mkdir((p), 0755)
#endif

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int ascii_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int ascii_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb || ca == 0) return ca - cb;
    }
    return 0;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= cap) len = cap - 1U;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

const char *paragon_archive_status_str(int status) {
    switch (status) {
        case PARAGON_ARCHIVE_OK:                   return "OK";
        case PARAGON_ARCHIVE_ERR_INVALID_ARG:      return "INVALID_ARG";
        case PARAGON_ARCHIVE_ERR_IO:               return "IO_ERROR";
        case PARAGON_ARCHIVE_ERR_FORMAT:           return "UNSUPPORTED_FORMAT";
        case PARAGON_ARCHIVE_ERR_DECOMPRESS:       return "DECOMPRESS_ERROR";
        case PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL:   return "PATH_TRAVERSAL_BLOCKED";
        case PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE:  return "DISALLOWED_FILE_TYPE";
        case PARAGON_ARCHIVE_ERR_SIZE_LIMIT:       return "SIZE_LIMIT_EXCEEDED";
        case PARAGON_ARCHIVE_ERR_FILE_COUNT_LIMIT: return "FILE_COUNT_LIMIT_EXCEEDED";
        case PARAGON_ARCHIVE_ERR_SYMLINK_ESCAPE:   return "SYMLINK_ESCAPE_BLOCKED";
        case PARAGON_ARCHIVE_ERR_SYMLINK_LOOP:     return "SYMLINK_LOOP_BLOCKED";
        case PARAGON_ARCHIVE_ERR_EMPTY:            return "EMPTY_ARCHIVE";
        case PARAGON_ARCHIVE_ERR_NOMEM:            return "OUT_OF_MEMORY";
        default:                                   return "UNKNOWN_ERROR";
    }
}

/* ---- Path Sanitization ---- */
int paragon_archive_is_safe_relpath(const char *path, char *out_norm, size_t out_cap) {
    if (!path || !out_norm || out_cap < 2U) return 0;
    size_t raw_len = strlen(path);
    if (raw_len == 0 || raw_len >= PARAGON_ARCHIVE_PATH_MAX) return 0;

    /* Reject absolute paths and drive letters */
    if (path[0] == '/' || path[0] == '\\') return 0;
    if (raw_len >= 2 && isalpha((unsigned char)path[0]) && path[1] == ':') return 0;

    /* Normalize separators and check every segment */
    char segs[32][128];
    size_t nsegs = 0;
    size_t i = 0;
    while (i < raw_len) {
        while (i < raw_len && (path[i] == '/' || path[i] == '\\')) i++;
        if (i >= raw_len) break;
        size_t start = i;
        while (i < raw_len && path[i] != '/' && path[i] != '\\') {
            unsigned char ch = (unsigned char)path[i];
            if (ch < 0x20U || ch == ':' || ch == '*' || ch == '?' ||
                ch == '"' || ch == '<' || ch == '>' || ch == '|') {
                return 0;
            }
            i++;
        }
        size_t slen = i - start;
        if (slen == 0 || slen >= sizeof(segs[0])) return 0;
        if (slen == 1 && path[start] == '.') {
            continue; /* harmless "./" prefix */
        }
        if (slen == 2 && path[start] == '.' && path[start + 1] == '.') {
            return 0; /* hard-reject any ".." segment */
        }
        if (nsegs >= 32U) return 0;
        memcpy(segs[nsegs], path + start, slen);
        segs[nsegs][slen] = '\0';
        nsegs++;
    }

    if (nsegs == 0) return 0;

    size_t out_pos = 0;
    for (size_t s = 0; s < nsegs; ++s) {
        size_t slen = strlen(segs[s]);
        if (out_pos + slen + (s > 0 ? 1U : 0U) + 1U > out_cap) return 0;
        if (s > 0) out_norm[out_pos++] = '/';
        memcpy(out_norm + out_pos, segs[s], slen);
        out_pos += slen;
    }
    out_norm[out_pos] = '\0';
    return 1;
}

/* Resolve a relative symlink target relative to link_path's parent directory.
 * Returns 1 if resolved safely inside archive root, 0 if escaping or invalid. */
static int resolve_symlink_target(const char *link_norm_path,
                                  const char *raw_target,
                                  char *out_norm, size_t out_cap) {
    if (!link_norm_path || !raw_target || !out_norm || out_cap < 2U) return 0;
    size_t tlen = strlen(raw_target);
    if (tlen == 0 || tlen >= PARAGON_ARCHIVE_PATH_MAX) return 0;

    /* Reject absolute or drive-letter symlink targets */
    if (raw_target[0] == '/' || raw_target[0] == '\\') return 0;
    if (tlen >= 2 && isalpha((unsigned char)raw_target[0]) && raw_target[1] == ':') return 0;

    char stack[32][128];
    size_t depth = 0;

    /* Seed stack with parent directory of link_norm_path */
    const char *last_slash = strrchr(link_norm_path, '/');
    if (last_slash) {
        size_t p_len = (size_t)(last_slash - link_norm_path);
        size_t idx = 0;
        while (idx < p_len) {
            size_t st = idx;
            while (idx < p_len && link_norm_path[idx] != '/') idx++;
            size_t sl = idx - st;
            if (sl > 0 && sl < sizeof(stack[0]) && depth < 32U) {
                memcpy(stack[depth], link_norm_path + st, sl);
                stack[depth][sl] = '\0';
                depth++;
            }
            if (idx < p_len && link_norm_path[idx] == '/') idx++;
        }
    }

    /* Walk raw_target segments */
    size_t i = 0;
    while (i < tlen) {
        while (i < tlen && (raw_target[i] == '/' || raw_target[i] == '\\')) i++;
        if (i >= tlen) break;
        size_t st = i;
        while (i < tlen && raw_target[i] != '/' && raw_target[i] != '\\') {
            unsigned char ch = (unsigned char)raw_target[i];
            if (ch < 0x20U || ch == ':') return 0;
            i++;
        }
        size_t sl = i - st;
        if (sl == 1 && raw_target[st] == '.') {
            continue;
        }
        if (sl == 2 && raw_target[st] == '.' && raw_target[st + 1] == '.') {
            if (depth == 0) {
                return 0; /* Escapes archive root! */
            }
            depth--;
            continue;
        }
        if (sl >= sizeof(stack[0]) || depth >= 32U) return 0;
        memcpy(stack[depth], raw_target + st, sl);
        stack[depth][sl] = '\0';
        depth++;
    }

    if (depth == 0) return 0;
    size_t out_pos = 0;
    for (size_t s = 0; s < depth; ++s) {
        size_t sl = strlen(stack[s]);
        if (out_pos + sl + (s > 0 ? 1U : 0U) + 1U > out_cap) return 0;
        if (s > 0) out_norm[out_pos++] = '/';
        memcpy(out_norm + out_pos, stack[s], sl);
        out_pos += sl;
    }
    out_norm[out_pos] = '\0';
    return 1;
}

/* ---- Strict Extension & Xcursor Magic Allowlist ---- */
static int is_valid_xcursor_blob(const uint8_t *buf, size_t len) {
    if (!buf || len < 16U) return 0;
    if (rd_le32(buf) != PARAGON_XCURSOR_MAGIC) return 0;
    uint32_t hdr_sz = rd_le32(buf + 4);
    uint32_t ntoc   = rd_le32(buf + 12);
    if (hdr_sz < 16U || hdr_sz > len || ntoc == 0U || ntoc > 4096U) return 0;
    return 1;
}

int paragon_archive_is_allowed_entry(const char *norm_path,
                                     const uint8_t *content,
                                     size_t content_len) {
    if (!norm_path || !norm_path[0]) return 0;
    const char *base = strrchr(norm_path, '/');
    base = base ? (base + 1) : norm_path;
    if (!base[0]) return 0;

    /* Explicit LICENSE / README allowlist (with or without extension) */
    if (ascii_strcasecmp(base, "LICENSE") == 0 ||
        ascii_strncasecmp(base, "LICENSE.", 8) == 0 ||
        ascii_strcasecmp(base, "COPYING") == 0 ||
        ascii_strcasecmp(base, "README") == 0 ||
        ascii_strncasecmp(base, "README.", 7) == 0) {
        return 1;
    }

    const char *dot = strrchr(base, '.');
    if (dot && dot[1] != '\0') {
        /* Explicit blocklist first (defense in depth) */
        static const char *const kBlocked[] = {
            ".exe", ".dll", ".so", ".sys", ".sh", ".bat", ".cmd",
            ".ps1", ".qml", ".js", ".vbs", ".msi", ".com", ".scr",
            ".elf", ".dylib", ".py", ".pl", ".rb", NULL
        };
        for (int i = 0; kBlocked[i]; ++i) {
            if (ascii_strcasecmp(dot, kBlocked[i]) == 0) return 0;
        }

        /* Strict allowlist */
        static const char *const kAllowed[] = {
            ".colors", ".kvconfig", ".ini", ".json", ".svg", ".svgz",
            ".png", ".theme", ".txt", NULL
        };
        for (int i = 0; kAllowed[i]; ++i) {
            if (ascii_strcasecmp(dot, kAllowed[i]) == 0) return 1;
        }
        return 0;
    }

    /* Extensionless file: permitted ONLY if valid Xcursor binary ("Xcur") */
    if (is_valid_xcursor_blob(content, content_len)) {
        return 1;
    }
    return 0;
}

/* ---- Staged In-Memory Entry Table ---- */
typedef struct STAGED_ENTRY {
    char     norm_path[PARAGON_ARCHIVE_PATH_MAX];
    int      is_symlink;
    char     link_target[PARAGON_ARCHIVE_PATH_MAX]; /* resolved archive-relative path */
    uint8_t *data;
    size_t   size;
} STAGED_ENTRY;

typedef struct STAGED_TABLE {
    STAGED_ENTRY *items;
    size_t        count;
    size_t        cap;
    size_t        total_bytes;
} STAGED_TABLE;

static void staged_free(STAGED_TABLE *t) {
    if (!t) return;
    for (size_t i = 0; i < t->count; ++i) {
        free(t->items[i].data);
    }
    free(t->items);
    memset(t, 0, sizeof(*t));
}

static int staged_add(STAGED_TABLE *t, const char *norm_path,
                      int is_symlink, const char *link_target,
                      const uint8_t *data, size_t size,
                      uint32_t max_files, uint32_t max_bytes) {
    if (t->count >= max_files) return PARAGON_ARCHIVE_ERR_FILE_COUNT_LIMIT;
    if (!is_symlink) {
        if (size > PARAGON_ARCHIVE_MAX_SINGLE_FILE) return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
        if (t->total_bytes + size > max_bytes) return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
    }
    if (t->count == t->cap) {
        size_t ncap = (t->cap == 0) ? 32U : (t->cap * 2U);
        STAGED_ENTRY *ni = (STAGED_ENTRY *)realloc(t->items, ncap * sizeof(STAGED_ENTRY));
        if (!ni) return PARAGON_ARCHIVE_ERR_NOMEM;
        t->items = ni;
        t->cap = ncap;
    }
    STAGED_ENTRY *e = &t->items[t->count];
    memset(e, 0, sizeof(*e));
    copy_str(e->norm_path, sizeof(e->norm_path), norm_path);
    e->is_symlink = is_symlink;
    if (is_symlink && link_target) {
        copy_str(e->link_target, sizeof(e->link_target), link_target);
    } else if (size > 0 && data) {
        e->data = (uint8_t *)malloc(size);
        if (!e->data) return PARAGON_ARCHIVE_ERR_NOMEM;
        memcpy(e->data, data, size);
        e->size = size;
        t->total_bytes += size;
    }
    t->count++;
    return PARAGON_ARCHIVE_OK;
}

/* ---- Inflate Helper (Gzip or Raw Deflate) ---- */
static int zlib_inflate_bounded(const uint8_t *src, size_t src_len,
                                int window_bits,
                                uint8_t **out_buf, size_t *out_len,
                                size_t max_out_bytes) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    zs.next_in = (Bytef *)src;
    zs.avail_in = (uInt)src_len;

    if (inflateInit2(&zs, window_bits) != Z_OK) {
        return PARAGON_ARCHIVE_ERR_DECOMPRESS;
    }

    size_t cap = 16384U;
    if (cap > max_out_bytes) cap = max_out_bytes;
    if (cap == 0) cap = 1U;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        inflateEnd(&zs);
        return PARAGON_ARCHIVE_ERR_NOMEM;
    }

    size_t produced = 0;
    int status = PARAGON_ARCHIVE_OK;
    for (;;) {
        if (produced == cap) {
            if (cap >= max_out_bytes) {
                /* Check if stream still wants to produce more */
                uint8_t probe[16];
                zs.next_out = probe;
                zs.avail_out = sizeof(probe);
                int pr = inflate(&zs, Z_NO_FLUSH);
                if (pr == Z_STREAM_END && zs.avail_out == sizeof(probe)) {
                    break;
                }
                status = PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
                break;
            }
            size_t ncap = cap * 2U;
            if (ncap > max_out_bytes) ncap = max_out_bytes;
            uint8_t *nb = (uint8_t *)realloc(buf, ncap);
            if (!nb) {
                status = PARAGON_ARCHIVE_ERR_NOMEM;
                break;
            }
            buf = nb;
            cap = ncap;
        }
        zs.next_out = buf + produced;
        zs.avail_out = (uInt)(cap - produced);
        int zr = inflate(&zs, Z_NO_FLUSH);
        produced = cap - (size_t)zs.avail_out;
        if (zr == Z_STREAM_END) {
            break;
        }
        if (zr != Z_OK) {
            status = PARAGON_ARCHIVE_ERR_DECOMPRESS;
            break;
        }
    }
    inflateEnd(&zs);

    if (status != PARAGON_ARCHIVE_OK) {
        free(buf);
        return status;
    }
    *out_buf = buf;
    *out_len = produced;
    return PARAGON_ARCHIVE_OK;
}

/* ---- TAR Parser ---- */
static int parse_octal(const char *s, size_t n, uint64_t *out) {
    uint64_t val = 0;
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\0')) i++;
    if (i == n) {
        *out = 0;
        return 1;
    }
    for (; i < n && s[i] != '\0' && s[i] != ' '; ++i) {
        if (s[i] < '0' || s[i] > '7') return 0;
        val = (val << 3) | (uint64_t)(s[i] - '0');
    }
    *out = val;
    return 1;
}

static int parse_tar_buffer(const uint8_t *tar, size_t tar_len,
                            STAGED_TABLE *tbl,
                            uint32_t max_files, uint32_t max_bytes,
                            PARAGON_ARCHIVE_RESULT *res) {
    size_t pos = 0;
    int zero_blocks = 0;
    char pax_path[PARAGON_ARCHIVE_PATH_MAX];
    char pax_link[PARAGON_ARCHIVE_PATH_MAX];
    pax_path[0] = '\0';
    pax_link[0] = '\0';

    while (pos + 512U <= tar_len) {
        const uint8_t *hdr = tar + pos;
        int all_zero = 1;
        for (size_t k = 0; k < 512U; ++k) {
            if (hdr[k] != 0) { all_zero = 0; break; }
        }
        pos += 512U;
        if (all_zero) {
            zero_blocks++;
            if (zero_blocks >= 2) break;
            continue;
        }
        zero_blocks = 0;

        uint64_t fsize = 0;
        if (!parse_octal((const char *)(hdr + 124), 12, &fsize)) {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }
        size_t padded = (size_t)((fsize + 511ULL) & ~511ULL);
        if (fsize > max_bytes || pos + padded > tar_len) {
            return (fsize > max_bytes) ? PARAGON_ARCHIVE_ERR_SIZE_LIMIT : PARAGON_ARCHIVE_ERR_FORMAT;
        }

        char typeflag = (char)hdr[156];
        const uint8_t *payload = tar + pos;
        pos += padded;

        /* Skip PAX extended header ('x'/'g') cleanly */
        if (typeflag == 'x' || typeflag == 'g') {
            continue;
        }
        /* GNU LongName ('L') */
        if (typeflag == 'L') {
            size_t clen = (fsize < sizeof(pax_path) - 1U) ? (size_t)fsize : (sizeof(pax_path) - 1U);
            memcpy(pax_path, payload, clen);
            pax_path[clen] = '\0';
            continue;
        }
        if (typeflag == 'K') {
            size_t clen = (fsize < sizeof(pax_link) - 1U) ? (size_t)fsize : (sizeof(pax_link) - 1U);
            memcpy(pax_link, payload, clen);
            pax_link[clen] = '\0';
            continue;
        }

        /* Build raw path from prefix + name (or GNU LongName) */
        char raw_path[300];
        if (pax_path[0]) {
            copy_str(raw_path, sizeof(raw_path), pax_path);
            pax_path[0] = '\0';
        } else {
            char name_buf[101], pref_buf[156];
            memcpy(name_buf, hdr, 100); name_buf[100] = '\0';
            memcpy(pref_buf, hdr + 345, 155); pref_buf[155] = '\0';
            if (pref_buf[0]) {
                snprintf(raw_path, sizeof(raw_path), "%s/%s", pref_buf, name_buf);
            } else {
                copy_str(raw_path, sizeof(raw_path), name_buf);
            }
        }

        /* Directories ('5') — validate path safety even for dirs */
        if (typeflag == '5') {
            char norm_dir[PARAGON_ARCHIVE_PATH_MAX];
            if (raw_path[0] && strcmp(raw_path, ".") != 0 && strcmp(raw_path, "./") != 0) {
                if (!paragon_archive_is_safe_relpath(raw_path, norm_dir, sizeof(norm_dir))) {
                    copy_str(res->rejected_entry, sizeof(res->rejected_entry), raw_path);
                    copy_str(res->error_detail, sizeof(res->error_detail), "Unsafe directory path in tar");
                    return PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL;
                }
            }
            pax_link[0] = '\0';
            continue;
        }

        /* Regular file ('0' or '\0') or Symlink ('2') */
        if (typeflag == '0' || typeflag == '\0' || typeflag == '2') {
            char norm_path[PARAGON_ARCHIVE_PATH_MAX];
            if (!paragon_archive_is_safe_relpath(raw_path, norm_path, sizeof(norm_path))) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), raw_path);
                copy_str(res->error_detail, sizeof(res->error_detail), "Unsafe entry path (traversal or absolute)");
                return PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL;
            }

            if (typeflag == '2') {
                char raw_link[256];
                if (pax_link[0]) {
                    copy_str(raw_link, sizeof(raw_link), pax_link);
                    pax_link[0] = '\0';
                } else {
                    memcpy(raw_link, hdr + 157, 100);
                    raw_link[100] = '\0';
                }
                char norm_target[PARAGON_ARCHIVE_PATH_MAX];
                if (!resolve_symlink_target(norm_path, raw_link, norm_target, sizeof(norm_target))) {
                    copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
                    copy_str(res->error_detail, sizeof(res->error_detail), "Symlink escapes archive root");
                    return PARAGON_ARCHIVE_ERR_SYMLINK_ESCAPE;
                }
                int st = staged_add(tbl, norm_path, 1, norm_target, NULL, 0, max_files, max_bytes);
                if (st != PARAGON_ARCHIVE_OK) return st;
            } else {
                if (!paragon_archive_is_allowed_entry(norm_path, payload, (size_t)fsize)) {
                    copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
                    copy_str(res->error_detail, sizeof(res->error_detail), "Disallowed file extension or binary");
                    return PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE;
                }
                int st = staged_add(tbl, norm_path, 0, NULL, payload, (size_t)fsize, max_files, max_bytes);
                if (st != PARAGON_ARCHIVE_OK) return st;
            }
        }
    }
    return PARAGON_ARCHIVE_OK;
}

/* ---- ZIP Parser (Central Directory + Local Headers, Stored & Deflate) ---- */
static int parse_zip_buffer(const uint8_t *zip, size_t zip_len,
                            STAGED_TABLE *tbl,
                            uint32_t max_files, uint32_t max_bytes,
                            PARAGON_ARCHIVE_RESULT *res) {
    if (zip_len < 22U) return PARAGON_ARCHIVE_ERR_FORMAT;

    /* Locate End of Central Directory (EOCD: 0x06054b50) */
    size_t search_start = (zip_len > 65557U) ? (zip_len - 65557U) : 0U;
    size_t eocd_pos = (size_t)-1;
    for (size_t i = zip_len - 22U; ; --i) {
        if (rd_le32(zip + i) == 0x06054B50U) {
            eocd_pos = i;
            break;
        }
        if (i == search_start) break;
    }
    if (eocd_pos == (size_t)-1) return PARAGON_ARCHIVE_ERR_FORMAT;

    uint16_t cd_entries = rd_le16(zip + eocd_pos + 10);
    uint32_t cd_size    = rd_le32(zip + eocd_pos + 12);
    uint32_t cd_offset  = rd_le32(zip + eocd_pos + 16);
    if ((size_t)cd_offset + (size_t)cd_size > zip_len) {
        return PARAGON_ARCHIVE_ERR_FORMAT;
    }

    size_t pos = cd_offset;
    for (uint16_t idx = 0; idx < cd_entries; ++idx) {
        if (pos + 46U > zip_len || rd_le32(zip + pos) != 0x02014B50U) {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }
        uint16_t method    = rd_le16(zip + pos + 10);
        uint32_t comp_sz   = rd_le32(zip + pos + 20);
        uint32_t uncomp_sz = rd_le32(zip + pos + 24);
        uint16_t name_len  = rd_le16(zip + pos + 28);
        uint16_t extra_len = rd_le16(zip + pos + 30);
        uint16_t cmt_len   = rd_le16(zip + pos + 32);
        uint32_t ext_attr  = rd_le32(zip + pos + 38);
        uint32_t lfh_off   = rd_le32(zip + pos + 42);

        if (pos + 46U + name_len + extra_len + cmt_len > zip_len) {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }
        char raw_path[300];
        if (name_len >= sizeof(raw_path)) {
            copy_str(res->error_detail, sizeof(res->error_detail), "Entry path too long");
            return PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL;
        }
        memcpy(raw_path, zip + pos + 46U, name_len);
        raw_path[name_len] = '\0';
        pos += 46U + name_len + extra_len + cmt_len;

        /* Skip directory entries */
        if (name_len > 0 && (raw_path[name_len - 1] == '/' || raw_path[name_len - 1] == '\\')) {
            char norm_dir[PARAGON_ARCHIVE_PATH_MAX];
            if (strcmp(raw_path, "./") != 0 &&
                !paragon_archive_is_safe_relpath(raw_path, norm_dir, sizeof(norm_dir))) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), raw_path);
                return PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL;
            }
            continue;
        }

        char norm_path[PARAGON_ARCHIVE_PATH_MAX];
        if (!paragon_archive_is_safe_relpath(raw_path, norm_path, sizeof(norm_path))) {
            copy_str(res->rejected_entry, sizeof(res->rejected_entry), raw_path);
            copy_str(res->error_detail, sizeof(res->error_detail), "Unsafe path in zip archive");
            return PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL;
        }

        if (uncomp_sz > PARAGON_ARCHIVE_MAX_SINGLE_FILE ||
            tbl->total_bytes + uncomp_sz > max_bytes) {
            copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
            copy_str(res->error_detail, sizeof(res->error_detail), "Zip entry exceeds unpacked size limit");
            return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
        }

        if ((size_t)lfh_off + 30U > zip_len || rd_le32(zip + lfh_off) != 0x04034B50U) {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }
        uint16_t lfh_nlen = rd_le16(zip + lfh_off + 26);
        uint16_t lfh_xlen = rd_le16(zip + lfh_off + 28);
        size_t data_off = (size_t)lfh_off + 30U + lfh_nlen + lfh_xlen;
        if (data_off + comp_sz > zip_len) {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }

        uint8_t *unpacked = NULL;
        size_t unpacked_len = 0;
        if (method == 0U) {
            if (comp_sz > max_bytes - tbl->total_bytes) {
                return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
            }
            if (comp_sz > 0) {
                unpacked = (uint8_t *)malloc(comp_sz);
                if (!unpacked) return PARAGON_ARCHIVE_ERR_NOMEM;
                memcpy(unpacked, zip + data_off, comp_sz);
            }
            unpacked_len = comp_sz;
        } else if (method == 8U) {
            size_t rem_budget = (max_bytes > tbl->total_bytes) ? (max_bytes - tbl->total_bytes) : 0;
            int dr = zlib_inflate_bounded(zip + data_off, comp_sz, -MAX_WBITS,
                                          &unpacked, &unpacked_len, rem_budget);
            if (dr != PARAGON_ARCHIVE_OK) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
                return dr;
            }
        } else {
            return PARAGON_ARCHIVE_ERR_FORMAT;
        }

        /* Check Unix symlink mode in external attributes (S_IFLNK = 0120000) */
        uint32_t unix_mode = (ext_attr >> 16) & 0170000U;
        if (unix_mode == 0120000U) {
            char raw_link[PARAGON_ARCHIVE_PATH_MAX];
            size_t lsz = (unpacked_len < sizeof(raw_link) - 1U) ? unpacked_len : (sizeof(raw_link) - 1U);
            if (unpacked && lsz > 0) memcpy(raw_link, unpacked, lsz);
            raw_link[lsz] = '\0';
            free(unpacked);

            char norm_target[PARAGON_ARCHIVE_PATH_MAX];
            if (!resolve_symlink_target(norm_path, raw_link, norm_target, sizeof(norm_target))) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
                copy_str(res->error_detail, sizeof(res->error_detail), "Zip symlink escapes archive root");
                return PARAGON_ARCHIVE_ERR_SYMLINK_ESCAPE;
            }
            int st = staged_add(tbl, norm_path, 1, norm_target, NULL, 0, max_files, max_bytes);
            if (st != PARAGON_ARCHIVE_OK) return st;
        } else {
            if (!paragon_archive_is_allowed_entry(norm_path, unpacked, unpacked_len)) {
                free(unpacked);
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), norm_path);
                copy_str(res->error_detail, sizeof(res->error_detail), "Disallowed file extension or binary");
                return PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE;
            }
            int st = staged_add(tbl, norm_path, 0, NULL, unpacked, unpacked_len, max_files, max_bytes);
            free(unpacked);
            if (st != PARAGON_ARCHIVE_OK) return st;
        }
    }
    return PARAGON_ARCHIVE_OK;
}

/* ---- Symlink Resolution & Flattening ---- */
static const STAGED_ENTRY *find_staged(const STAGED_TABLE *tbl, const char *norm_path) {
    for (size_t i = 0; i < tbl->count; ++i) {
        if (strcmp(tbl->items[i].norm_path, norm_path) == 0) {
            return &tbl->items[i];
        }
    }
    return NULL;
}

static int resolve_staged_symlinks(STAGED_TABLE *tbl, uint32_t max_bytes,
                                   PARAGON_ARCHIVE_RESULT *res) {
    for (size_t i = 0; i < tbl->count; ++i) {
        STAGED_ENTRY *e = &tbl->items[i];
        if (!e->is_symlink) continue;

        const char *cur_target = e->link_target;
        const STAGED_ENTRY *resolved = NULL;
        for (uint32_t depth = 0; depth < PARAGON_ARCHIVE_MAX_SYMLINK_DEPTH; ++depth) {
            const STAGED_ENTRY *t = find_staged(tbl, cur_target);
            if (!t) break;
            if (!t->is_symlink) {
                resolved = t;
                break;
            }
            cur_target = t->link_target;
            if (strcmp(cur_target, e->norm_path) == 0) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), e->norm_path);
                copy_str(res->error_detail, sizeof(res->error_detail), "Symlink cycle detected");
                return PARAGON_ARCHIVE_ERR_SYMLINK_LOOP;
            }
        }
        if (resolved) {
            /* Materialize flattened copy (bounded by max_bytes) */
            if (tbl->total_bytes + resolved->size > max_bytes) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), e->norm_path);
                return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
            }
            if (resolved->size > 0 && resolved->data) {
                e->data = (uint8_t *)malloc(resolved->size);
                if (!e->data) return PARAGON_ARCHIVE_ERR_NOMEM;
                memcpy(e->data, resolved->data, resolved->size);
                e->size = resolved->size;
                tbl->total_bytes += resolved->size;
            }
            res->symlinks_flattened++;
        } else {
            /* Symlink points to non-existent internal path: still count as flattened alias if safe */
            res->symlinks_flattened++;
        }
    }
    return PARAGON_ARCHIVE_OK;
}

/* ---- Asset Category Auto-Detection ---- */
static int path_ends_with_ci(const char *path, const char *suffix) {
    size_t pl = strlen(path);
    size_t sl = strlen(suffix);
    if (pl < sl) return 0;
    return ascii_strcasecmp(path + (pl - sl), suffix) == 0;
}

static int path_contains_ci(const char *path, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0) return 1;
    for (const char *p = path; *p; ++p) {
        if (ascii_strncasecmp(p, needle, nl) == 0) return 1;
    }
    return 0;
}

static int detect_assets_and_validate_budgets(const STAGED_TABLE *tbl,
                                              PARAGON_ARCHIVE_RESULT *res) {
    char first_kvconfig[PARAGON_ARCHIVE_PATH_MAX];
    first_kvconfig[0] = '\0';
    int has_kv_svg = 0;
    for (size_t i = 0; i < tbl->count; ++i) {
        const STAGED_ENTRY *e = &tbl->items[i];
        const char *p = e->norm_path;
        const char *base = strrchr(p, '/');
        base = base ? (base + 1) : p;

        if (path_ends_with_ci(p, ".colors")) {
            res->detected_flags |= PARAGON_IMPORT_HAS_COLORS;
            if (!res->first_colors[0]) copy_str(res->first_colors, sizeof(res->first_colors), p);
        }
        if (ascii_strcasecmp(base, "index.theme") == 0) {
            res->detected_flags |= PARAGON_IMPORT_HAS_ICONS;
            if (!res->first_icon_theme[0]) copy_str(res->first_icon_theme, sizeof(res->first_icon_theme), p);
        }
        if (ascii_strcasecmp(base, "deco.ini") == 0 || ascii_strcasecmp(base, "deco.json") == 0) {
            res->detected_flags |= PARAGON_IMPORT_HAS_DECO;
            if (!res->first_deco_manifest[0]) copy_str(res->first_deco_manifest, sizeof(res->first_deco_manifest), p);
        }
        if (!e->is_symlink && is_valid_xcursor_blob(e->data, e->size)) {
            res->detected_flags |= PARAGON_IMPORT_HAS_CURSORS;
            if (!res->first_cursor_pack[0]) copy_str(res->first_cursor_pack, sizeof(res->first_cursor_pack), p);
        }
        if ((path_ends_with_ci(p, ".png") || path_ends_with_ci(p, ".svg")) &&
            (path_contains_ci(p, "wallpaper") || strchr(p, '/') == NULL)) {
            if (e->size > PARAGON_ARCHIVE_MAX_WALLPAPER_BYTES) {
                copy_str(res->rejected_entry, sizeof(res->rejected_entry), p);
                copy_str(res->error_detail, sizeof(res->error_detail), "Wallpaper exceeds 4 MiB budget");
                return PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
            }
            res->detected_flags |= PARAGON_IMPORT_HAS_WALLPAPERS;
            if (!res->first_wallpaper[0]) copy_str(res->first_wallpaper, sizeof(res->first_wallpaper), p);
        }
        if (path_ends_with_ci(p, ".kvconfig")) {
            if (!first_kvconfig[0]) copy_str(first_kvconfig, sizeof(first_kvconfig), p);
        }
        if (path_ends_with_ci(p, ".svg") || path_ends_with_ci(p, ".svgz")) {
            has_kv_svg = 1;
        }
    }
    /* WO-M75: Auto-detect Kvantum theme bundle (.kvconfig + .svg/.svgz) */
    if (first_kvconfig[0] && has_kv_svg) {
        res->detected_flags |= PARAGON_IMPORT_HAS_KVANTUM;
        copy_str(res->first_kvantum_theme, sizeof(res->first_kvantum_theme), first_kvconfig);
    }
    return PARAGON_ARCHIVE_OK;
}

/* ---- Filesystem Materialization (Phase 2 — Only After 100% Validation) ---- */
static void mkdir_recursive(const char *dir_path) {
    char tmp[512];
    copy_str(tmp, sizeof(tmp), dir_path);
    size_t len = strlen(tmp);
    for (size_t i = 1; i < len; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char saved = tmp[i];
            if (i == 2 && tmp[1] == ':') continue; /* Windows drive root */
            tmp[i] = '\0';
            (void)paragon_mkdir_one(tmp);
            tmp[i] = saved;
        }
    }
    (void)paragon_mkdir_one(tmp);
}

static int materialize_entries(const STAGED_TABLE *tbl, const char *dest_dir,
                               PARAGON_ARCHIVE_RESULT *res) {
    mkdir_recursive(dest_dir);

    FILE *alias_fp = NULL;
    char full_path[512];
    for (size_t i = 0; i < tbl->count; ++i) {
        const STAGED_ENTRY *e = &tbl->items[i];
        snprintf(full_path, sizeof(full_path), "%s/%s", dest_dir, e->norm_path);

        if (e->is_symlink) {
            if (!alias_fp) {
                char alias_path[512];
                snprintf(alias_path, sizeof(alias_path), "%s/aliases.map", dest_dir);
                alias_fp = fopen(alias_path, "wb");
            }
            if (alias_fp) {
                fprintf(alias_fp, "%s=%s\n", e->norm_path, e->link_target);
            }
        }

        if (e->data || !e->is_symlink) {
            char *slash = strrchr(full_path, '/');
            if (slash) {
                *slash = '\0';
                mkdir_recursive(full_path);
                *slash = '/';
            }
            FILE *fp = fopen(full_path, "wb");
            if (!fp) {
                if (alias_fp) fclose(alias_fp);
                copy_str(res->error_detail, sizeof(res->error_detail), "Failed to write extracted file");
                return PARAGON_ARCHIVE_ERR_IO;
            }
            if (e->size > 0 && e->data) {
                if (fwrite(e->data, 1, e->size, fp) != e->size) {
                    fclose(fp);
                    if (alias_fp) fclose(alias_fp);
                    return PARAGON_ARCHIVE_ERR_IO;
                }
            }
            fclose(fp);
            res->files_extracted++;
            res->total_bytes_written += (uint32_t)e->size;
        }
    }
    if (alias_fp) fclose(alias_fp);
    return PARAGON_ARCHIVE_OK;
}

/* ---- Public Entry Points ---- */
int paragon_archive_import_buffer(const uint8_t *data, size_t data_len,
                                  const char *archive_name,
                                  const char *dest_dir,
                                  const PARAGON_ARCHIVE_OPTS *opts,
                                  PARAGON_ARCHIVE_RESULT *out_res) {
    PARAGON_ARCHIVE_RESULT local_res;
    PARAGON_ARCHIVE_RESULT *res = out_res ? out_res : &local_res;
    memset(res, 0, sizeof(*res));

    if (!data || data_len < 4U) {
        res->status = PARAGON_ARCHIVE_ERR_INVALID_ARG;
        return res->status;
    }
    int dry_run = (opts && opts->dry_run) ? 1 : 0;
    if (!dry_run && (!dest_dir || !dest_dir[0])) {
        res->status = PARAGON_ARCHIVE_ERR_INVALID_ARG;
        return res->status;
    }

    uint32_t max_bytes = (opts && opts->max_unpacked_bytes > 0)
                         ? opts->max_unpacked_bytes
                         : PARAGON_ARCHIVE_MAX_UNPACKED_BYTES;
    uint32_t max_files = (opts && opts->max_file_count > 0)
                         ? opts->max_file_count
                         : PARAGON_ARCHIVE_MAX_FILES;

    STAGED_TABLE tbl;
    memset(&tbl, 0, sizeof(tbl));

    int st = PARAGON_ARCHIVE_ERR_FORMAT;
    /* Detect format by magic bytes */
    if (data_len >= 4U && data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04) {
        st = parse_zip_buffer(data, data_len, &tbl, max_files, max_bytes, res);
    } else if (data_len >= 2U && data[0] == 0x1FU && data[1] == 0x8BU) {
        /* Gzip (.tar.gz) */
        uint8_t *tar_buf = NULL;
        size_t tar_len = 0;
        /* Allow tar header overhead up to max_bytes + 4 MiB */
        size_t tar_cap = (size_t)max_bytes + (4U * 1024U * 1024U);
        st = zlib_inflate_bounded(data, data_len, 16 + MAX_WBITS, &tar_buf, &tar_len, tar_cap);
        if (st == PARAGON_ARCHIVE_OK) {
            st = parse_tar_buffer(tar_buf, tar_len, &tbl, max_files, max_bytes, res);
            free(tar_buf);
        }
    } else if (data_len >= 6U && data[0] == 0xFDU && data[1] == '7' && data[2] == 'z' &&
               data[3] == 'X' && data[4] == 'Z' && data[5] == 0x00) {
        /* XZ (.tar.xz) */
        uint8_t *tar_buf = NULL;
        size_t tar_len = 0;
        size_t tar_cap = (size_t)max_bytes + (4U * 1024U * 1024U);
        st = paragon_xz_decompress(data, data_len, &tar_buf, &tar_len, tar_cap);
        if (st == PARAGON_ARCHIVE_OK) {
            st = parse_tar_buffer(tar_buf, tar_len, &tbl, max_files, max_bytes, res);
            free(tar_buf);
        }
    } else if (data_len >= 512U && archive_name && path_ends_with_ci(archive_name, ".tar")) {
        st = parse_tar_buffer(data, data_len, &tbl, max_files, max_bytes, res);
    } else {
        copy_str(res->error_detail, sizeof(res->error_detail), "Unrecognized archive format");
        st = PARAGON_ARCHIVE_ERR_FORMAT;
    }

    if (st == PARAGON_ARCHIVE_OK && tbl.count == 0) {
        st = PARAGON_ARCHIVE_ERR_EMPTY;
        copy_str(res->error_detail, sizeof(res->error_detail), "Archive contained no valid files");
    }
    if (st == PARAGON_ARCHIVE_OK) {
        st = resolve_staged_symlinks(&tbl, max_bytes, res);
    }
    if (st == PARAGON_ARCHIVE_OK) {
        st = detect_assets_and_validate_budgets(&tbl, res);
    }
    if (st == PARAGON_ARCHIVE_OK && !dry_run) {
        st = materialize_entries(&tbl, dest_dir, res);
    }

    staged_free(&tbl);
    res->status = st;
    return st;
}

int paragon_archive_import_file(const char *archive_path,
                                const char *dest_dir,
                                const PARAGON_ARCHIVE_OPTS *opts,
                                PARAGON_ARCHIVE_RESULT *out_res) {
    PARAGON_ARCHIVE_RESULT local_res;
    PARAGON_ARCHIVE_RESULT *res = out_res ? out_res : &local_res;
    memset(res, 0, sizeof(*res));

    if (!archive_path || !archive_path[0]) {
        res->status = PARAGON_ARCHIVE_ERR_INVALID_ARG;
        return res->status;
    }
    FILE *fp = fopen(archive_path, "rb");
    if (!fp) {
        copy_str(res->error_detail, sizeof(res->error_detail), "Failed to open archive file");
        res->status = PARAGON_ARCHIVE_ERR_IO;
        return res->status;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > (long)PARAGON_ARCHIVE_MAX_UNPACKED_BYTES) {
        fclose(fp);
        res->status = (sz <= 0) ? PARAGON_ARCHIVE_ERR_EMPTY : PARAGON_ARCHIVE_ERR_SIZE_LIMIT;
        return res->status;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(fp);
        res->status = PARAGON_ARCHIVE_ERR_NOMEM;
        return res->status;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        res->status = PARAGON_ARCHIVE_ERR_IO;
        return res->status;
    }

    int st = paragon_archive_import_buffer(buf, got, archive_path, dest_dir, opts, res);
    free(buf);
    return st;
}
