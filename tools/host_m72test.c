/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Host ASan+UBSan Verification Suite
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Verifies:
 *   1. Sandboxed offline archive importer (.zip, .tar.gz, .tar.xz) positive
 *      imports (.colors, index.theme + POSIX symlinks flattened, Xcur cursors,
 *      deco.ini, .svg wallpaper).
 *   2. Malicious negative rejections (.so, .exe, .qml, .sh, unknown binary,
 *      ../ traversal, /abs path, C:/ drive path, escaping symlink, symlink loop,
 *      and gzip/xz decompression bombs) with ZERO target directory pollution.
 *   3. Declarative apps.json registry parser (valid, custom, missing, malformed).
 *   4. Lock-free fbcon.c hang-dump helper (FbconHangDumpLastKlog, 0 readbacks).
 * ============================================================================ */
#include "paragon_archive.h"
#include "paragon_apps.h"
#include "apex_klog.h"
#include "apex_fbcon.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int dir_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static int file_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0 && S_ISREG(st.st_mode));
}

static void test_positive_archive(const char *fixture_dir, const char *fname, const char *out_dir) {
    char arc_path[512];
    snprintf(arc_path, sizeof(arc_path), "%s/%s", fixture_dir, fname);

    PARAGON_ARCHIVE_OPTS opts;
    memset(&opts, 0, sizeof(opts));
    PARAGON_ARCHIVE_RESULT res;
    int st = paragon_archive_import_file(arc_path, out_dir, &opts, &res);
    if (st != PARAGON_ARCHIVE_OK) {
        fprintf(stderr, "FAIL positive %s: status=%d (%s) detail=%s entry=%s\n",
                fname, st, paragon_archive_status_str(st), res.error_detail, res.rejected_entry);
        exit(1);
    }
    uint32_t want_flags = PARAGON_IMPORT_HAS_COLORS | PARAGON_IMPORT_HAS_ICONS |
                          PARAGON_IMPORT_HAS_CURSORS | PARAGON_IMPORT_HAS_DECO |
                          PARAGON_IMPORT_HAS_WALLPAPERS;
    assert((res.detected_flags & want_flags) == want_flags);
    assert(res.symlinks_flattened >= 2U);
    assert(res.files_extracted >= 7U);

    char check_path[512];
    snprintf(check_path, sizeof(check_path), "%s/aliases.map", out_dir);
    assert(file_exists(check_path));
    snprintf(check_path, sizeof(check_path), "%s/MyTheme/icons/24x24/actions/home-alias.svg", out_dir);
    assert(file_exists(check_path));
    snprintf(check_path, sizeof(check_path), "%s/MyTheme/cursors/arrow", out_dir);
    assert(file_exists(check_path));

    printf("[M72_HOST] PASS positive %s (files=%u symlinks=%u bytes=%u)\n",
           fname, res.files_extracted, res.symlinks_flattened, res.total_bytes_written);
}

static void test_negative_archive(const char *fixture_dir, const char *fname,
                                  const char *out_dir, int expected_err,
                                  uint32_t max_bytes_override) {
    char arc_path[512];
    snprintf(arc_path, sizeof(arc_path), "%s/%s", fixture_dir, fname);

    PARAGON_ARCHIVE_OPTS opts;
    memset(&opts, 0, sizeof(opts));
    opts.max_unpacked_bytes = max_bytes_override;
    PARAGON_ARCHIVE_RESULT res;
    int st = paragon_archive_import_file(arc_path, out_dir, &opts, &res);
    if (st != expected_err) {
        fprintf(stderr, "FAIL negative %s: got=%d (%s) want=%d (%s)\n",
                fname, st, paragon_archive_status_str(st),
                expected_err, paragon_archive_status_str(expected_err));
        exit(1);
    }
    /* Zero target directory pollution */
    assert(!dir_exists(out_dir));
    printf("[M72_HOST] PASS negative %s -> %s (0 target pollution)\n",
           fname, paragon_archive_status_str(st));
}

static void test_apps_registry(void) {
    PARAGON_APP_REGISTRY reg;
    int ok = paragon_apps_load_file("assets/config/apps.json", &reg);
    assert(ok == 1);
    assert(reg.used_fallback == 0);
    assert(reg.count == 8U);
    assert(strcmp(reg.entries[0].exe_path, "\\APEX\\APEXEXP.EXE") == 0);

    const char *custom = "{\"apps\":[{\"name\":\"Paragon Browser\",\"exec\":\"\\\\APEX\\\\PARAGONWEB.EXE\",\"icon\":\"internet-web-browser\",\"category\":\"Web\",\"pinned\":true}]}";
    ok = paragon_apps_parse_json(custom, strlen(custom), &reg);
    assert(ok == 1);
    assert(reg.used_fallback == 0);
    assert(reg.count == 1U);
    assert(strcmp(reg.entries[0].display_name, "Paragon Browser") == 0);
    assert(reg.entries[0].pinned == 1);

    const char *bad = "{not valid json!!!";
    ok = paragon_apps_parse_json(bad, strlen(bad), &reg);
    assert(ok == 0);
    assert(reg.used_fallback == 1);
    assert(reg.count == 8U);

    ok = paragon_apps_load_file("/nonexistent/apps.json", &reg);
    assert(ok == 0);
    assert(reg.used_fallback == 1);
    assert(reg.count == 8U);

    printf("[M72_HOST] PASS apps.json registry (valid + custom + malformed/missing fallback)\n");
}

static void test_fbcon_hang_dump(void) {
    KlogInitialize();
    for (int i = 0; i < 12; ++i) {
        char msg[64];
        snprintf(msg, sizeof(msg), "M72 hang-dump probe record #%d", i);
        KlogWrite(APEX_KLOG_LVL_INFO, "M72TEST", 1U, 1U, msg);
    }
    static uint32_t host_lfb[800 * 600];
    memset(host_lfb, 0, sizeof(host_lfb));
    FbconHostAttachSurface(host_lfb, 800U, 600U);
    FbconInitialize("BIOS", "BGA", 800U, 600U, 256U);
    FbconDeactivate();
    assert(FbconIsActive() == FALSE);

    uint32_t dumped = FbconHangDumpLastKlog(40U);
    assert(dumped >= 12U);
    assert(FbconIsActive() == FALSE);

    FBCON_STATS st;
    FbconGetStats(&st);
    assert(st.VramReadbacks == 0U);
    assert(st.FlushCount >= 1U);
    printf("[M72_HOST] PASS lock-free fbcon hang-dump (lines=%u readbacks=%u flushes=%u)\n",
           dumped, st.VramReadbacks, st.FlushCount);
}

static void test_kvantum_archive(const char *fixture_dir, const char *fname, const char *dest_dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", fixture_dir, fname);
    PARAGON_ARCHIVE_OPTS opts;
    memset(&opts, 0, sizeof(opts));
    PARAGON_ARCHIVE_RESULT res;
    int st = paragon_archive_import_file(path, dest_dir, &opts, &res);
    assert(st == PARAGON_ARCHIVE_OK);
    assert((res.detected_flags & PARAGON_IMPORT_HAS_KVANTUM) != 0);
    assert((res.detected_flags & PARAGON_IMPORT_HAS_COLORS) != 0);
    assert(strstr(res.first_kvantum_theme, "KvSample.kvconfig") != NULL);
    assert(res.files_extracted == 3U);
    printf("[M75_HOST] PASS Kvantum archive %s (files=%u theme=%s)\n",
           fname, res.files_extracted, res.first_kvantum_theme);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <fixture_dir> <work_out_dir>\n", argv[0]);
        return 2;
    }
    const char *fdir = argv[1];
    const char *odir = argv[2];
    char dst[512];

    snprintf(dst, sizeof(dst), "%s/pos_zip", odir);
    test_positive_archive(fdir, "pos_theme.zip", dst);
    snprintf(dst, sizeof(dst), "%s/pos_targz", odir);
    test_positive_archive(fdir, "pos_theme.tar.gz", dst);
    snprintf(dst, sizeof(dst), "%s/pos_tarxz", odir);
    test_positive_archive(fdir, "pos_theme.tar.xz", dst);

    snprintf(dst, sizeof(dst), "%s/neg_so", odir);
    test_negative_archive(fdir, "neg_so.tar.gz", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_exe", odir);
    test_negative_archive(fdir, "neg_exe.zip", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_qml", odir);
    test_negative_archive(fdir, "neg_qml.tar.xz", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_sh", odir);
    test_negative_archive(fdir, "neg_sh.tar.gz", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_unk", odir);
    test_negative_archive(fdir, "neg_unknown_bin.zip", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_trav", odir);
    test_negative_archive(fdir, "neg_traversal.tar.gz", dst, PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL, 0);
    snprintf(dst, sizeof(dst), "%s/neg_abs", odir);
    test_negative_archive(fdir, "neg_abs.zip", dst, PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL, 0);
    snprintf(dst, sizeof(dst), "%s/neg_drv", odir);
    test_negative_archive(fdir, "neg_drive.zip", dst, PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL, 0);
    snprintf(dst, sizeof(dst), "%s/neg_symesc", odir);
    test_negative_archive(fdir, "neg_symlink_escape.tar.gz", dst, PARAGON_ARCHIVE_ERR_SYMLINK_ESCAPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_symloop", odir);
    test_negative_archive(fdir, "neg_symlink_loop.tar.gz", dst, PARAGON_ARCHIVE_ERR_SYMLINK_LOOP, 0);
    snprintf(dst, sizeof(dst), "%s/neg_bombgz", odir);
    test_negative_archive(fdir, "neg_bomb.tar.gz", dst, PARAGON_ARCHIVE_ERR_SIZE_LIMIT, 262144U);
    snprintf(dst, sizeof(dst), "%s/neg_bombxz", odir);
    test_negative_archive(fdir, "neg_bomb.tar.xz", dst, PARAGON_ARCHIVE_ERR_SIZE_LIMIT, 262144U);

    snprintf(dst, sizeof(dst), "%s/pos_kv_zip", odir);
    test_kvantum_archive(fdir, "pos_kvantum.zip", dst);
    snprintf(dst, sizeof(dst), "%s/pos_kv_targz", odir);
    test_kvantum_archive(fdir, "pos_kvantum.tar.gz", dst);
    snprintf(dst, sizeof(dst), "%s/neg_kv_dll", odir);
    test_negative_archive(fdir, "neg_kvantum_dll.zip", dst, PARAGON_ARCHIVE_ERR_DISALLOWED_TYPE, 0);
    snprintf(dst, sizeof(dst), "%s/neg_kv_trav", odir);
    test_negative_archive(fdir, "neg_kvantum_trav.tar.gz", dst, PARAGON_ARCHIVE_ERR_PATH_TRAVERSAL, 0);

    test_apps_registry();
    test_fbcon_hang_dump();

    printf("[M72_HOST] ALL M72 HOST CHECKS PASSED (0 leaks, 0 UB)\n");
    return 0;
}
