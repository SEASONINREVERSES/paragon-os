/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Sandboxed Offline Archive Theme Importer
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT C11 archive importer for local disk (C:\) and USB (E:\) theme packs
 * (.tar.gz, .tar.xz, .zip) with two-phase validation (zero writes on rejection),
 * strict extension + Xcursor magic allowlist, path-traversal blocking,
 * decompression-bomb caps, and FAT32 POSIX symlink flattening.
 * ============================================================================ */
#ifndef PARAGON_ARCHIVE_H
#define PARAGON_ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PARAGON_ARCHIVE_MAX_UNPACKED_BYTES (32U * 1024U * 1024U) /* 32 MiB */
#define PARAGON_ARCHIVE_MAX_SINGLE_FILE    (8U * 1024U * 1024U)  /* 8 MiB */
#define PARAGON_ARCHIVE_MAX_WALLPAPER_BYTES (4U * 1024U * 1024U) /* 4 MiB */
#define PARAGON_ARCHIVE_MAX_FILES          2048U
#define PARAGON_ARCHIVE_MAX_SYMLINK_DEPTH  8U
#define PARAGON_ARCHIVE_PATH_MAX           240U
#define PARAGON_XCURSOR_MAGIC              0x72756358U /* "Xcur" LE */

typedef enum PARAGON_ARCHIVE_STATUS {
    PARAGON_ARCHIVE_OK                    = 0,
    PARAGON_ARCHIVE_ERR_INVALID_ARG       = -1,
    PARAGON_ARCHIVE_ERR_IO                = -2,
    PARAGON_ARCHIVE_ERR_FORMAT            = -3,
    PARAGON_ARCHIVE_ERR_DECOMPRESS        = -4,
    PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL    = -5,
    PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE   = -6,
    PARAGON_ARCHIVE_ERR_SIZE_LIMIT        = -7,
    PARAGON_ARCHIVE_ERR_FILE_COUNT_LIMIT  = -8,
    PARAGON_ARCHIVE_ERR_SYMLINK_ESCAPE    = -9,
    PARAGON_ARCHIVE_ERR_SYMLINK_LOOP      = -10,
    PARAGON_ARCHIVE_ERR_EMPTY             = -11,
    PARAGON_ARCHIVE_ERR_NOMEM             = -12
} PARAGON_ARCHIVE_STATUS;

/* Detected asset category flags */
#define PARAGON_IMPORT_HAS_COLORS     (1U << 0)
#define PARAGON_IMPORT_HAS_ICONS      (1U << 1)
#define PARAGON_IMPORT_HAS_CURSORS    (1U << 2)
#define PARAGON_IMPORT_HAS_DECO       (1U << 3)
#define PARAGON_IMPORT_HAS_WALLPAPERS (1U << 4)
#define PARAGON_IMPORT_HAS_KVANTUM    (1U << 5)

typedef struct PARAGON_ARCHIVE_OPTS {
    uint32_t max_unpacked_bytes; /* 0 -> PARAGON_ARCHIVE_MAX_UNPACKED_BYTES */
    uint32_t max_file_count;     /* 0 -> PARAGON_ARCHIVE_MAX_FILES */
    int      dry_run;            /* non-zero: validate only, do not write files */
} PARAGON_ARCHIVE_OPTS;

typedef struct PARAGON_ARCHIVE_RESULT {
    int      status;
    uint32_t detected_flags;
    uint32_t files_extracted;
    uint32_t symlinks_flattened;
    uint32_t total_bytes_written;
    char     first_colors[PARAGON_ARCHIVE_PATH_MAX];
    char     first_icon_theme[PARAGON_ARCHIVE_PATH_MAX];
    char     first_cursor_pack[PARAGON_ARCHIVE_PATH_MAX];
    char     first_deco_manifest[PARAGON_ARCHIVE_PATH_MAX];
    char     first_wallpaper[PARAGON_ARCHIVE_PATH_MAX];
    char     first_kvantum_theme[PARAGON_ARCHIVE_PATH_MAX];
    char     rejected_entry[PARAGON_ARCHIVE_PATH_MAX];
    char     error_detail[160];
} PARAGON_ARCHIVE_RESULT;

/* Clean MIT XZ/LZMA2 stream decoder (used internally for .tar.xz) */
int paragon_xz_decompress(const uint8_t *src, size_t src_len,
                          uint8_t **out_buf, size_t *out_len,
                          size_t max_out_bytes);

/* Validate and import an offline archive (.tar.gz, .tar.xz, .zip) from memory
 * into dest_dir (if opts->dry_run == 0). Zero bytes are written to dest_dir if
 * any entry fails security, extension, symlink, or size checks. */
int paragon_archive_import_buffer(const uint8_t *data, size_t data_len,
                                  const char *archive_name,
                                  const char *dest_dir,
                                  const PARAGON_ARCHIVE_OPTS *opts,
                                  PARAGON_ARCHIVE_RESULT *out_res);

/* Convenience wrapper reading archive_path from disk and calling
 * paragon_archive_import_buffer(). */
int paragon_archive_import_file(const char *archive_path,
                                const char *dest_dir,
                                const PARAGON_ARCHIVE_OPTS *opts,
                                PARAGON_ARCHIVE_RESULT *out_res);

/* Path & extension allowlist helper (exposed for unit tests) */
int paragon_archive_is_safe_relpath(const char *path, char *out_norm, size_t out_cap);
int paragon_archive_is_allowed_entry(const char *norm_path,
                                     const uint8_t *content,
                                     size_t content_len);

const char *paragon_archive_status_str(int status);

#ifdef __cplusplus
}
#endif

#endif /* PARAGON_ARCHIVE_H */
