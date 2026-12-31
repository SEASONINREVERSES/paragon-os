/* ============================================================================
 * Apex OS Milestone 42/44: Graphical Installer Implementation
 * Original MIT C11 GUI wizard built on M33 GDI/USER (GdiSurf + UserWm),
 * M14A bitmap-font atlas (EngDrawTextToBufferClipped), M41/M44 Installation
 * Engine, and the official Ape X 128x128 logo asset.
 *
 * M44-03 / M44-05 / M44-06:
 *   - Explicit kernel payload binding via GuiInstallerSetPayload (no stub).
 *   - Real stage progress callbacks from InstallRun (no hardcoded fake steps).
 *   - Synchronous PresentCb hook called at the end of every GuiInstallerRender.
 *   - Truthful failure status messages (no false rollback or bootable claims).
 *   - Zero-write cancel lock & duplicate-install prevention.
 *   - ext2 is the sole supported bootable root filesystem.
 *   - Readable wrapped bitmap-font text with overflow detection.
 *   - Unmistakable keyboard focus halo & non-destructive per-HWND PeekMessage.
 * ============================================================================ */

#include "apex_gui_installer.h"
#include "apex_installer_logo.h"
#include "apex_font.h"

/* Paragon OS brand palette + dark high-contrast installer chrome */
#define GUI_COL_BG           0x00121814U
#define GUI_COL_SIDEBAR      0x000A100CU
#define GUI_COL_PANEL        0x001A221DU
#define GUI_COL_BRAND_GREEN  0x0010713BU
#define GUI_COL_BLACK        0x00000000U
#define GUI_COL_WHITE        0x00FFFFFFU
#define GUI_COL_ACCENT       0x0022A058U
#define GUI_COL_BORDER       0x003B4E43U
#define GUI_COL_BTN_IDLE     0x0026332BU
#define GUI_COL_BTN_DANGER   0x00992222U
#define GUI_COL_BTN_CANCELLED 0x005A4312U
#define GUI_COL_TEXT_BODY    0x00E6EFE9U
#define GUI_COL_TEXT_DIM     0x00A4B5AAU
#define GUI_COL_TEXT_WARN    0x00FFD166U
#define GUI_COL_DISABLED     0x001C211EU
#define GUI_COL_DISABLED_BDR 0x0049544EU
#define GUI_COL_DISABLED_TXT 0x006F7C74U
#define GUI_COL_FOCUS        0x00FFD166U

#define GUI_LOGO_X           12
#define GUI_LOGO_Y           16

#define GUI_CARD_X           162
#define GUI_CARD_Y           8
#define GUI_CARD_W           228
#define GUI_CARD_H           185
#define GUI_HDR_H            26
#define GUI_BODY_X0          170
#define GUI_BODY_X1          382
#define GUI_BODY_W           (GUI_BODY_X1 - GUI_BODY_X0)
#define GUI_BODY_Y1          189

static void gui_str_copy(char *dst, SIZE_T cap, const char *src) {
    if (!dst || cap == 0U) return;
    SIZE_T i = 0U;
    if (src) {
        while (src[i] != '\0' && i + 1U < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static void gui_str_append(char *dst, SIZE_T cap, const char *src) {
    if (!dst || !src || cap == 0U) return;
    SIZE_T len = 0U;
    while (len + 1U < cap && dst[len] != '\0') len++;
    SIZE_T i = 0U;
    while (len + 1U < cap && src[i] != '\0') {
        dst[len++] = src[i++];
    }
    dst[len] = '\0';
}

static void gui_append_u64(char *dst, SIZE_T cap, uint64_t val) {
    char tmp[24];
    SIZE_T n = 0U;
    if (val == 0ULL) {
        tmp[n++] = '0';
    } else {
        while (val > 0ULL && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    SIZE_T len = 0U;
    while (len + 1U < cap && dst[len] != '\0') len++;
    while (n > 0U && len + 1U < cap) {
        dst[len++] = tmp[--n];
    }
    dst[len] = '\0';
}

static void gui_zero_mem(void *p, SIZE_T n) {
    uint8_t *b = (uint8_t *)p;
    for (SIZE_T i = 0U; i < n; ++i) b[i] = 0U;
}

static BOOLEAN gui_hit(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh) {
    return (x >= rx && x < rx + rw && y >= ry && y < ry + rh) ? TRUE : FALSE;
}

static BOOLEAN gui_target_modified(const APEX_GUI_INSTALLER *ctx) {
    if (!ctx) return FALSE;
    return (ctx->InstallRes.TargetModified || ctx->InstallCompleted) ? TRUE : FALSE;
}

static const char *gui_fs_name(uint32_t fs_type) {
    (void)fs_type;
    return "ext2";
}

static const char *gui_stage_label(APEX_INSTALL_STAGE stage) {
    switch (stage) {
        case APEX_INSTALL_STAGE_VALIDATE:     return "Stage: Validating";
        case APEX_INSTALL_STAGE_PREPARE_MBR:  return "Stage: Writing MBR";
        case APEX_INSTALL_STAGE_FORMAT_ROOT:  return "Stage: Formatting root";
        case APEX_INSTALL_STAGE_COPY_PAYLOAD: return "Stage: Copying payload";
        case APEX_INSTALL_STAGE_WRITE_BOOT:   return "Stage: Boot metadata";
        case APEX_INSTALL_STAGE_PRE_ACTIVATE_VERIFY: return "Stage: Verifying target";
        case APEX_INSTALL_STAGE_ACTIVATE:            return "Stage: Activating MBR";
        case APEX_INSTALL_STAGE_COMPLETE:     return "Stage: Complete";
        default:                              return "Stage: Working";
    }
}

static void gui_format_capacity(const APEX_INSTALL_DISK_INFO *info, char *out, SIZE_T cap) {
    out[0] = '\0';
    if (!info) return;
    uint64_t bytes = info->TotalBytes;
    const uint64_t kib = 1024ULL;
    const uint64_t mib = 1024ULL * 1024ULL;
    const uint64_t gib = 1024ULL * 1024ULL * 1024ULL;
    if (bytes >= gib) {
        uint64_t whole = bytes / gib;
        uint64_t tenths = ((bytes % gib) * 10ULL) / gib;
        gui_append_u64(out, cap, whole);
        if (tenths > 0ULL) {
            gui_str_append(out, cap, ".");
            gui_append_u64(out, cap, tenths);
        }
        gui_str_append(out, cap, " GiB");
    } else if (bytes >= mib) {
        gui_append_u64(out, cap, bytes / mib);
        gui_str_append(out, cap, " MiB");
    } else {
        gui_append_u64(out, cap, bytes / kib);
        gui_str_append(out, cap, " KiB");
    }
    gui_str_append(out, cap, " (");
    gui_append_u64(out, cap, info->SectorCount);
    gui_str_append(out, cap, " sect)");
}

static void gui_set_default_focus(APEX_GUI_INSTALLER *ctx) {
    if (!ctx) return;
    if (ctx->Cancelled || ctx->InstallInProgress) {
        ctx->FocusControl = APEX_GUI_FOCUS_NONE;
        return;
    }
    switch (ctx->Page) {
        case APEX_GUI_PAGE_WELCOME:
            ctx->FocusControl = APEX_GUI_FOCUS_NEXT;
            break;
        case APEX_GUI_PAGE_DISK_SELECT:
            ctx->FocusControl = APEX_GUI_FOCUS_FS_EXT2;
            break;
        case APEX_GUI_PAGE_CONFIRM_WIPE:
            ctx->FocusControl = ctx->ConfirmedWipe ? APEX_GUI_FOCUS_NEXT : APEX_GUI_FOCUS_CHK_WIPE;
            break;
        case APEX_GUI_PAGE_INSTALLING:
            ctx->FocusControl = APEX_GUI_FOCUS_NONE;
            break;
        case APEX_GUI_PAGE_COMPLETE:
        case APEX_GUI_PAGE_ERROR:
        default:
            ctx->FocusControl = APEX_GUI_FOCUS_NEXT;
            break;
    }
}

static void gui_cycle_focus(APEX_GUI_INSTALLER *ctx, int32_t dir) {
    APEX_GUI_FOCUS_ID order[6];
    int32_t count = 0;

    switch (ctx->Page) {
        case APEX_GUI_PAGE_WELCOME:
        case APEX_GUI_PAGE_COMPLETE:
            order[count++] = APEX_GUI_FOCUS_NEXT;
            order[count++] = APEX_GUI_FOCUS_CANCEL;
            break;
        case APEX_GUI_PAGE_DISK_SELECT:
            order[count++] = APEX_GUI_FOCUS_FS_EXT2;
            order[count++] = APEX_GUI_FOCUS_BACK;
            order[count++] = APEX_GUI_FOCUS_NEXT;
            order[count++] = APEX_GUI_FOCUS_CANCEL;
            break;
        case APEX_GUI_PAGE_CONFIRM_WIPE:
            order[count++] = APEX_GUI_FOCUS_CHK_WIPE;
            order[count++] = APEX_GUI_FOCUS_BACK;
            order[count++] = APEX_GUI_FOCUS_NEXT;
            order[count++] = APEX_GUI_FOCUS_CANCEL;
            break;
        case APEX_GUI_PAGE_ERROR:
            order[count++] = APEX_GUI_FOCUS_BACK;
            order[count++] = APEX_GUI_FOCUS_NEXT;
            order[count++] = APEX_GUI_FOCUS_CANCEL;
            break;
        case APEX_GUI_PAGE_INSTALLING:
        default:
            ctx->FocusControl = APEX_GUI_FOCUS_NONE;
            return;
    }

    int32_t cur = 0;
    for (int32_t i = 0; i < count; ++i) {
        if (order[i] == ctx->FocusControl) {
            cur = i;
            break;
        }
    }
    int32_t next = (cur + dir) % count;
    if (next < 0) next += count;
    ctx->FocusControl = order[next];
}

static void gui_fill_box(APEX_SURFACE *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col) {
    GDI_RECT rc;
    rc.Left   = (LONG)x;
    rc.Top    = (LONG)y;
    rc.Right  = (LONG)(x + w);
    rc.Bottom = (LONG)(y + h);
    (void)GdiSurfFillRect(surf, &rc, col, NULL);
}

static void gui_draw_frame(APEX_SURFACE *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col) {
    gui_fill_box(surf, x, y, w, 1, col);
    gui_fill_box(surf, x, y + h - 1, w, 1, col);
    gui_fill_box(surf, x, y, 1, h, col);
    gui_fill_box(surf, x + w - 1, y, 1, h, col);
}

static void gui_draw_dashed_frame(APEX_SURFACE *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col) {
    for (int32_t dx = 0; dx < w; dx += 5) {
        int32_t seg = (dx + 3 <= w) ? 3 : (w - dx);
        gui_fill_box(surf, x + dx, y, seg, 1, col);
        gui_fill_box(surf, x + dx, y + h - 1, seg, 1, col);
    }
    for (int32_t dy = 0; dy < h; dy += 5) {
        int32_t seg = (dy + 3 <= h) ? 3 : (h - dy);
        gui_fill_box(surf, x, y + dy, 1, seg, col);
        gui_fill_box(surf, x + w - 1, y + dy, 1, seg, col);
    }
}

static void gui_draw_focus_ring(APEX_SURFACE *surf, int32_t x, int32_t y, int32_t w, int32_t h) {
    gui_draw_frame(surf, x - 2, y - 2, w + 4, h + 4, GUI_COL_FOCUS);
    gui_draw_frame(surf, x - 1, y - 1, w + 2, h + 2, GUI_COL_FOCUS);
    gui_draw_frame(surf, x, y, w, h, GUI_COL_SIDEBAR);
}

static void gui_draw_text_clip(APEX_GUI_INSTALLER *ctx,
                               int32_t clip_x0, int32_t clip_y0,
                               int32_t clip_x1, int32_t clip_y1,
                               int32_t x, int32_t y,
                               const char *text, APEX_FONT_ID font_id,
                               uint32_t fg_rgb) {
    if (!ctx || !ctx->Surface || !ctx->Surface->Pixels || !text) return;
    LONG tw = EngMeasureTextWidth(text, font_id);
    if (x < clip_x0 || x + tw > clip_x1 || y < clip_y0 || y + 13 > clip_y1) {
        ctx->TextOverflowed = TRUE;
    }
    EngDrawTextToBufferClipped(ctx->Surface->Pixels,
                               (LONG)ctx->Surface->StridePixels,
                               (LONG)ctx->Surface->Height,
                               FALSE,
                               (LONG)clip_x0, (LONG)clip_y0,
                               (LONG)clip_x1, (LONG)clip_y1,
                               (LONG)x, (LONG)y,
                               text, font_id,
                               0xFF000000U | (fg_rgb & 0x00FFFFFFU),
                               0U);
}

static void gui_draw_text_centered(APEX_GUI_INSTALLER *ctx,
                                   int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                                   const char *text, APEX_FONT_ID font_id,
                                   uint32_t fg_rgb, BOOLEAN strikethrough) {
    if (!ctx || !text) return;
    LONG tw = EngMeasureTextWidth(text, font_id);
    LONG lh = EngGetFontLineHeight(font_id);
    int32_t tx = rx + (rw - (int32_t)tw) / 2;
    int32_t ty = ry + (rh - (int32_t)lh) / 2;
    if (tx < rx + 2) tx = rx + 2;
    if (ty < ry) ty = ry;
    gui_draw_text_clip(ctx, rx + 1, ry, rx + rw - 1, ry + rh, tx, ty, text, font_id, fg_rgb);
    if (strikethrough && tw > 0) {
        int32_t sx = tx;
        int32_t sw = (int32_t)tw;
        if (sx + sw > rx + rw - 2) sw = (rx + rw - 2) - sx;
        if (sw > 0) {
            gui_fill_box(ctx->Surface, sx, ry + rh / 2, sw, 1, fg_rgb);
        }
    }
}

/* Word-wrapping bitmap-font text renderer; sets ctx->TextOverflowed if bottom bound is exceeded. */
static int32_t gui_draw_wrapped(APEX_GUI_INSTALLER *ctx,
                                int32_t x0, int32_t y0, int32_t max_w, int32_t max_y,
                                int32_t line_step, const char *text,
                                APEX_FONT_ID font_id, uint32_t fg_rgb) {
    if (!ctx || !text || max_w <= 4) return y0;
    char line[96];
    const char *p = text;
    int32_t y = y0;

    while (*p != '\0') {
        while (*p == ' ') p++;
        if (*p == '\0') break;
        if (*p == '\n') {
            p++;
            y += line_step;
            continue;
        }

        SIZE_T len = 0U;
        SIZE_T last_space_len = 0U;
        const char *last_space_ptr = NULL;
        const char *scan = p;

        while (*scan != '\0' && *scan != '\n' && len + 1U < sizeof(line)) {
            char ch = *scan;
            line[len] = ch;
            line[len + 1U] = '\0';
            LONG w = EngMeasureTextWidth(line, font_id);
            if (w > (LONG)max_w && len > 0U) {
                if (last_space_len > 0U) {
                    len = last_space_len;
                    scan = last_space_ptr;
                } else {
                    line[len] = '\0';
                }
                break;
            }
            len++;
            scan++;
            if (ch == ' ') {
                last_space_len = len - 1U;
                last_space_ptr = scan;
            }
        }
        while (len > 0U && line[len - 1U] == ' ') len--;
        line[len] = '\0';

        if (len > 0U) {
            gui_draw_text_clip(ctx, x0, y, x0 + max_w, max_y, x0, y, line, font_id, fg_rgb);
        }
        y += line_step;
        p = scan;
        if (*p == '\n') p++;
    }
    return y;
}

static void gui_logo_plot_cb(void *ctx, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    APEX_SURFACE *surf = (APEX_SURFACE *)ctx;
    if (!surf) return;
    gui_fill_box(surf, x, y, (int32_t)w, (int32_t)h, rgb & 0x00FFFFFFU);
}

static void gui_install_progress_cb(void *vctx, APEX_INSTALL_STAGE stage,
                                    uint32_t pct, const char *detail) {
    APEX_GUI_INSTALLER *ctx = (APEX_GUI_INSTALLER *)vctx;
    if (!ctx) return;
    ctx->CurrentStage = stage;
    ctx->ProgressPct  = (pct <= 100U) ? pct : 100U;
    ctx->StageCallbackCount++;
    if (detail && detail[0] != '\0') {
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText), detail);
    }
    (void)GuiInstallerRender(ctx);
}

static NTSTATUS gui_execute_install(APEX_GUI_INSTALLER *ctx) {
    if (!ctx || !ctx->TargetDisk) return STATUS_INVALID_PARAMETER;
    if (ctx->Cancelled || ctx->InstallInProgress || ctx->InstallCompleted) {
        return STATUS_ACCESS_DENIED;
    }
    if (!ctx->ConfirmedWipe) {
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                     "Confirm disk wipe checkbox before installing.");
        ctx->FocusControl = APEX_GUI_FOCUS_CHK_WIPE;
        ctx->LastStatus   = STATUS_ACCESS_DENIED;
        (void)GuiInstallerRender(ctx);
        return STATUS_ACCESS_DENIED;
    }
    if (ctx->SelectedFs != APEX_INSTALL_FS_EXT2) {
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                     "Unsupported root filesystem (only ext2 is supported).");
        ctx->LastStatus = STATUS_NOT_SUPPORTED;
        (void)GuiInstallerRender(ctx);
        return STATUS_NOT_SUPPORTED;
    }

    ctx->InstallInProgress  = TRUE;
    ctx->Page               = APEX_GUI_PAGE_INSTALLING;
    ctx->FocusControl       = APEX_GUI_FOCUS_NONE;
    ctx->CurrentStage       = APEX_INSTALL_STAGE_VALIDATE;
    ctx->StageCallbackCount = 0U;
    ctx->ProgressPct        = 0U;

    APEX_INSTALL_SPEC spec;
    gui_zero_mem(&spec, sizeof(spec));
    spec.RootFsType          = ctx->SelectedFs;
    spec.Flags               = APEX_INSTALL_FLAG_CONFIRM_WIPE | ctx->ExtraFlags;
    spec.Hostname            = ctx->Hostname[0] ? ctx->Hostname : "APEX-OS";
    spec.KernelImage           = ctx->KernelImage;
    spec.KernelSize            = ctx->KernelSize;
    spec.ExpectedKernelFnv1a   = ctx->ExpectedKernelFnv1a;
    spec.GrubBootImg           = ctx->GrubBootImg;
    spec.GrubBootSize          = ctx->GrubBootSize;
    spec.ExpectedGrubBootFnv1a = ctx->ExpectedGrubBootFnv1a;
    spec.GrubCoreImg           = ctx->GrubCoreImg;
    spec.GrubCoreSize          = ctx->GrubCoreSize;
    spec.ExpectedGrubCoreFnv1a = ctx->ExpectedGrubCoreFnv1a;
    spec.RuntimeFiles          = ctx->RuntimeFiles;
    spec.RuntimeFileCount      = ctx->RuntimeFileCount;
    spec.ReadAssetCb           = ctx->ReadAssetCb;
    spec.FreeAssetCb           = ctx->FreeAssetCb;
    spec.AssetCtx              = ctx->AssetCtx;
    spec.ProgressCb            = gui_install_progress_cb;
    spec.ProgressCtx           = ctx;

    NTSTATUS st = InstallRun(ctx->TargetDisk, &spec, &ctx->InstallRes);
    if (!NT_SUCCESS(st)) {
        ctx->InstallInProgress = FALSE;
        ctx->Page              = APEX_GUI_PAGE_ERROR;
        ctx->ProgressPct       = 0U;
        ctx->LastStatus        = st;
        gui_set_default_focus(ctx);
        if (ctx->InstallRes.FailureKind == APEX_INSTALL_FAIL_BEFORE_WRITES) {
            gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                         "Install refused before disk writes; target disk untouched.");
        } else if (ctx->InstallRes.FailedStage == APEX_INSTALL_STAGE_PRE_ACTIVATE_VERIFY) {
            gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                         "Pre-activation verify failed; MBR left inactive (disk NOT rolled back).");
        } else if (ctx->InstallRes.FailedStage == APEX_INSTALL_STAGE_ACTIVATE &&
                   ctx->InstallRes.FailureKind == APEX_INSTALL_FAIL_VERIFY) {
            gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                         "MBR activation read-back failed; disk state unknown (no cleanup; NOT rolled back).");
        } else if (ctx->InstallRes.FailedStage == APEX_INSTALL_STAGE_ACTIVATE) {
            gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                         "Install failed during MBR activation; partition table state is unknown (NOT rolled back).");
        } else {
            gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                         "Install failed after writes; MBR inactive (disk NOT rolled back).");
        }
        (void)GuiInstallerRender(ctx);
        return st;
    }

    /* Stage 5 pre-activate verify + Stage 6c 512-byte MBR read-back already ran
     * inside InstallRun(); populate BootCheck summary read-only with zero writes. */
    st = InstallVerifyBootTarget(ctx->TargetDisk, &ctx->BootCheck);
    if (!NT_SUCCESS(st)) {
        ctx->InstallInProgress      = FALSE;
        ctx->InstallRes.State       = APEX_INSTALL_STATE_FAILED;
        ctx->InstallRes.FailureKind = APEX_INSTALL_FAIL_VERIFY;
        ctx->InstallRes.FailedStage = APEX_INSTALL_STAGE_ACTIVATE;
        ctx->Page                   = APEX_GUI_PAGE_ERROR;
        ctx->ProgressPct            = 0U;
        ctx->LastStatus             = st;
        gui_set_default_focus(ctx);
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                     "MBR activation read-back failed; disk state unknown (no cleanup; NOT rolled back).");
        (void)GuiInstallerRender(ctx);
        return st;
    }

    ctx->InstallInProgress = FALSE;
    ctx->InstallCompleted  = TRUE;
    ctx->Page              = APEX_GUI_PAGE_COMPLETE;
    ctx->CurrentStage      = APEX_INSTALL_STAGE_COMPLETE;
    ctx->ProgressPct       = 100U;
    ctx->LastStatus        = STATUS_SUCCESS;
    gui_set_default_focus(ctx);
    gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                 "Paragon OS v0.5.4.2 installed and verified.");
    (void)GuiInstallerRender(ctx);
    return STATUS_SUCCESS;
}

NTSTATUS GuiInstallerCreate(APEX_GUI_INSTALLER *ctx, APEX_BLOCK_DEV *target_disk, const char *hostname) {
    if (!ctx || !target_disk) return STATUS_INVALID_PARAMETER;
    gui_zero_mem(ctx, sizeof(*ctx));

    ctx->TargetDisk   = target_disk;
    ctx->Page         = APEX_GUI_PAGE_WELCOME;
    ctx->FocusControl = APEX_GUI_FOCUS_NEXT;
    ctx->SelectedFs   = APEX_INSTALL_FS_EXT2;
    ctx->LastStatus   = STATUS_SUCCESS;
    gui_str_copy(ctx->Hostname, sizeof(ctx->Hostname),
                 (hostname && hostname[0]) ? hostname : "APEX-OS");
    gui_str_copy(ctx->DiskLabel, sizeof(ctx->DiskLabel),
                 "Target Disk (512B)");
    gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                 "Welcome to Paragon OS v0.5.4.2 Setup");

    NTSTATUS st = InstallProbeDisk(target_disk, &ctx->DiskInfo);
    if (!NT_SUCCESS(st)) {
        ctx->LastStatus = st;
        return st;
    }

    ctx->Surface = GdiSurfCreate(APEX_GUI_INST_WIDTH, APEX_GUI_INST_HEIGHT);
    if (!ctx->Surface) return STATUS_INSUFFICIENT_RESOURCES;

    ctx->Hwnd = UserWmCreateWindow(0U, "Paragon OS v0.5.4.2 Setup",
                                   APEX_WS_VISIBLE,
                                   40, 40,
                                   (LONG)APEX_GUI_INST_WIDTH,
                                   (LONG)APEX_GUI_INST_HEIGHT,
                                   GUI_COL_BG);
    if (ctx->Hwnd == 0U) {
        GdiSurfRelease(ctx->Surface);
        ctx->Surface = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    (void)UserWmSetFocus(ctx->Hwnd);
    {
        USER_PAINTSTRUCT ps;
        if (UserWmBeginPaint(ctx->Hwnd, &ps)) {
            st = GuiInstallerRender(ctx);
            (void)UserWmEndPaint(ctx->Hwnd);
            return st;
        }
    }
    return GuiInstallerRender(ctx);
}

void GuiInstallerSetPayload(APEX_GUI_INSTALLER *ctx, const void *kernel_image,
                            uint32_t kernel_size, uint32_t expected_fnv1a) {
    if (!ctx) return;
    ctx->KernelImage         = kernel_image;
    ctx->KernelSize          = kernel_size;
    ctx->ExpectedKernelFnv1a = expected_fnv1a;
}

void GuiInstallerSetBootAssets(APEX_GUI_INSTALLER *ctx,
                               const void *grub_boot_img, uint32_t grub_boot_size,
                               uint32_t expected_boot_fnv1a,
                               const void *grub_core_img, uint32_t grub_core_size,
                               uint32_t expected_core_fnv1a,
                               const APEX_INSTALL_RUNTIME_FILE *runtime_files,
                               uint32_t runtime_file_count) {
    if (!ctx) return;
    ctx->GrubBootImg           = grub_boot_img;
    ctx->GrubBootSize          = grub_boot_size;
    ctx->ExpectedGrubBootFnv1a = expected_boot_fnv1a;
    ctx->GrubCoreImg           = grub_core_img;
    ctx->GrubCoreSize          = grub_core_size;
    ctx->ExpectedGrubCoreFnv1a = expected_core_fnv1a;
    ctx->RuntimeFiles          = runtime_files;
    ctx->RuntimeFileCount      = runtime_file_count;
}

void GuiInstallerSetAssetProvider(APEX_GUI_INSTALLER *ctx,
                                  APEX_INSTALL_READ_ASSET_FN read_cb,
                                  APEX_INSTALL_FREE_ASSET_FN free_cb,
                                  void *asset_ctx) {
    if (!ctx) return;
    ctx->ReadAssetCb = read_cb;
    ctx->FreeAssetCb = free_cb;
    ctx->AssetCtx    = asset_ctx;
}

void GuiInstallerSetDiskLabel(APEX_GUI_INSTALLER *ctx, const char *label) {
    if (!ctx || !label || label[0] == '\0') return;
    gui_str_copy(ctx->DiskLabel, sizeof(ctx->DiskLabel), label);
}

void GuiInstallerSetPresentCallback(APEX_GUI_INSTALLER *ctx,
                                    APEX_GUI_PRESENT_FN present_cb,
                                    void *present_ctx) {
    if (!ctx) return;
    ctx->PresentCb  = present_cb;
    ctx->PresentCtx = present_ctx;
}

void GuiInstallerDestroy(APEX_GUI_INSTALLER *ctx) {
    if (!ctx) return;
    if (ctx->Hwnd != 0U) {
        (void)UserWmDestroyWindow(ctx->Hwnd);
        ctx->Hwnd = 0U;
    }
    if (ctx->Surface != NULL) {
        GdiSurfRelease(ctx->Surface);
        ctx->Surface = NULL;
    }
}

static void gui_render_button(APEX_GUI_INSTALLER *ctx,
                              int32_t x, int32_t y, int32_t w, int32_t h,
                              uint32_t fill, uint32_t border, uint32_t txt_col,
                              const char *label, BOOLEAN focused, BOOLEAN disabled) {
    gui_fill_box(ctx->Surface, x, y, w, h, fill);
    if (disabled) {
        gui_draw_dashed_frame(ctx->Surface, x, y, w, h, border);
    } else {
        gui_draw_frame(ctx->Surface, x, y, w, h, border);
    }
    if (focused && !disabled) {
        gui_draw_focus_ring(ctx->Surface, x, y, w, h);
    }
    gui_draw_text_centered(ctx, x, y, w, h, label,
                           focused ? ApexFontUiBold : ApexFontUiRegular,
                           txt_col, FALSE);
}

NTSTATUS GuiInstallerRender(APEX_GUI_INSTALLER *ctx) {
    static const char *kStepLabels[5] = {
        "1. Welcome",
        "2. Target Disk",
        "3. Confirm Wipe",
        "4. Installing",
        "5. Complete"
    };

    if (!ctx || !ctx->Surface) return STATUS_INVALID_PARAMETER;
    APEX_SURFACE *s = ctx->Surface;
    ctx->TextOverflowed = FALSE;

    char cap_buf[40];
    char line_buf[96];
    gui_format_capacity(&ctx->DiskInfo, cap_buf, sizeof(cap_buf));

    /* Main window background + left branding sidebar */
    gui_fill_box(s, 0, 0, (int32_t)APEX_GUI_INST_WIDTH, (int32_t)APEX_GUI_INST_HEIGHT, GUI_COL_BG);
    gui_fill_box(s, 0, 0, 152, (int32_t)APEX_GUI_INST_HEIGHT, GUI_COL_SIDEBAR);
    gui_fill_box(s, 152, 0, 2, (int32_t)APEX_GUI_INST_HEIGHT, GUI_COL_BRAND_GREEN);

    /* Paragon OS 128x128 glossy P-monogram logo rendered directly into the GDI framebuffer (untouched bounds) */
    (void)ApexInstallerLogoRender(GUI_LOGO_X, GUI_LOGO_Y, 1U, gui_logo_plot_cb, s);
    gui_draw_frame(s, GUI_LOGO_X - 2, GUI_LOGO_Y - 2,
                   (int32_t)APEX_INSTALLER_LOGO_WIDTH + 4,
                   (int32_t)APEX_INSTALLER_LOGO_HEIGHT + 4,
                   GUI_COL_BRAND_GREEN);

    /* Left sidebar labeled step pills (0..4) */
    for (int32_t step = 0; step < 5; ++step) {
        int32_t sy = 149 + step * 18;
        BOOLEAN active = ((int32_t)ctx->Page == step) ? TRUE : FALSE;
        BOOLEAN err_step = (ctx->Page == APEX_GUI_PAGE_ERROR && step == 3) ? TRUE : FALSE;
        uint32_t col = err_step ? GUI_COL_BTN_DANGER : (active ? GUI_COL_ACCENT : GUI_COL_BTN_IDLE);
        uint32_t bdr = (active || err_step) ? GUI_COL_WHITE : GUI_COL_BORDER;
        uint32_t tcol = (active || err_step) ? GUI_COL_WHITE : GUI_COL_TEXT_DIM;
        gui_fill_box(s, 12, sy, 128, 17, col);
        gui_draw_frame(s, 12, sy, 128, 17, bdr);
        gui_draw_text_clip(ctx, 15, sy, 138, sy + 17, 17, sy,
                           kStepLabels[step],
                           (active || err_step) ? ApexFontUiBold : ApexFontUiRegular,
                           tcol);
    }

    /* Main content card */
    gui_fill_box(s, GUI_CARD_X, GUI_CARD_Y, GUI_CARD_W, GUI_CARD_H, GUI_COL_PANEL);
    gui_draw_frame(s, GUI_CARD_X, GUI_CARD_Y, GUI_CARD_W, GUI_CARD_H, GUI_COL_BORDER);

    /* Page header banner & title */
    const char *title = "Paragon OS Setup";
    uint32_t hdr_col = GUI_COL_BRAND_GREEN;
    if (ctx->Cancelled) {
        title = gui_target_modified(ctx) ? "Installer Exited" : "Install Cancelled";
        hdr_col = GUI_COL_BTN_CANCELLED;
    } else if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
        title = "Select Target Disk";
    } else if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        title = "Confirm Disk Wipe";
    } else if (ctx->Page == APEX_GUI_PAGE_INSTALLING) {
        title = "Installing Paragon OS";
    } else if (ctx->Page == APEX_GUI_PAGE_COMPLETE) {
        title = "Install Complete";
    } else if (ctx->Page == APEX_GUI_PAGE_ERROR) {
        title = "Installation Error";
        hdr_col = GUI_COL_BTN_DANGER;
    }
    gui_fill_box(s, GUI_CARD_X, GUI_CARD_Y, GUI_CARD_W, GUI_HDR_H, hdr_col);
    gui_draw_text_clip(ctx, GUI_BODY_X0, GUI_CARD_Y + 2, GUI_BODY_X1, GUI_CARD_Y + GUI_HDR_H,
                       GUI_BODY_X0, GUI_CARD_Y + 5, title, ApexFontUiBold, GUI_COL_WHITE);

    /* Page body */
    if (ctx->Cancelled) {
        int32_t y = 42;
        uint32_t badge_col = gui_target_modified(ctx) ? GUI_COL_TEXT_WARN : GUI_COL_ACCENT;
        const char *summary = gui_target_modified(ctx)
                              ? "Disk status: MODIFIED"
                              : "Disk status: UNTOUCHED";
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 16,
                             summary, ApexFontUiBold, badge_col);
        y += 4;
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 16,
                             ctx->StatusText, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        y += 6;
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Disk: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->DiskLabel);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);
        (void)gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                               "Further install input locked.", ApexFontUiRegular, GUI_COL_TEXT_DIM);
    } else if (ctx->Page == APEX_GUI_PAGE_WELCOME) {
        int32_t y = 40;
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 16,
                             "Install Paragon OS v0.5.4.2 to a dedicated target disk.",
                             ApexFontUiRegular, GUI_COL_TEXT_BODY);
        y += 4;
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Disk: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->DiskLabel);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Size: ");
        gui_str_append(line_buf, sizeof(line_buf), cap_buf);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Host: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->Hostname);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);
        (void)gui_draw_wrapped(ctx, GUI_BODY_X0, 156, GUI_BODY_W, GUI_BODY_Y1, 15,
                               "Tab: focus  Enter: Next\nEsc: Cancel (zero writes)",
                               ApexFontUiRegular, GUI_COL_TEXT_DIM);
    } else if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
        int32_t y = 39;
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Disk: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->DiskLabel);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 92, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Size: ");
        gui_str_append(line_buf, sizeof(line_buf), cap_buf);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 92, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, 74, GUI_BODY_X1, 92,
                                 GUI_BODY_X0, 75, "Filesystem:",
                                 ApexFontUiBold, GUI_COL_TEXT_BODY);

        BOOLEAN ext2_sel = (ctx->SelectedFs == APEX_INSTALL_FS_EXT2) ? TRUE : FALSE;
        uint32_t c_ext2  = ext2_sel ? GUI_COL_ACCENT : GUI_COL_BTN_IDLE;

        gui_fill_box(s, APEX_OPT_EXT2_X, APEX_OPT_EXT2_Y, APEX_OPT_EXT2_W, APEX_OPT_EXT2_H, c_ext2);
        gui_draw_frame(s, APEX_OPT_EXT2_X, APEX_OPT_EXT2_Y, APEX_OPT_EXT2_W, APEX_OPT_EXT2_H,
                       ext2_sel ? GUI_COL_WHITE : GUI_COL_BORDER);
        if (ctx->FocusControl == APEX_GUI_FOCUS_FS_EXT2) {
            gui_draw_focus_ring(s, APEX_OPT_EXT2_X, APEX_OPT_EXT2_Y, APEX_OPT_EXT2_W, APEX_OPT_EXT2_H);
        }
        gui_draw_text_centered(ctx, APEX_OPT_EXT2_X, APEX_OPT_EXT2_Y, APEX_OPT_EXT2_W, APEX_OPT_EXT2_H,
                               ext2_sel ? "(*) ext2" : "( ) ext2",
                               ext2_sel ? ApexFontUiBold : ApexFontUiRegular,
                               GUI_COL_WHITE, FALSE);

        /* M61: Partition table scheme toggle button (MBR / GPT) */
        uint32_t c_sch = ctx->UseGpt ? GUI_COL_ACCENT : GUI_COL_BTN_IDLE;
        gui_fill_box(s, APEX_OPT_SCHEME_X, APEX_OPT_SCHEME_Y, APEX_OPT_SCHEME_W, APEX_OPT_SCHEME_H, c_sch);
        gui_draw_frame(s, APEX_OPT_SCHEME_X, APEX_OPT_SCHEME_Y, APEX_OPT_SCHEME_W, APEX_OPT_SCHEME_H,
                       ctx->UseGpt ? GUI_COL_WHITE : GUI_COL_BORDER);
        gui_draw_text_centered(ctx, APEX_OPT_SCHEME_X, APEX_OPT_SCHEME_Y, APEX_OPT_SCHEME_W, APEX_OPT_SCHEME_H,
                               ctx->UseGpt ? "Table: GPT" : "Table: MBR",
                               ApexFontUiBold, GUI_COL_WHITE, FALSE);

        const char *note = (ctx->LastStatus == STATUS_NOT_SUPPORTED)
                           ? ctx->StatusText
                           : "ext2 is the sole supported root filesystem.";
        uint32_t note_col = (ctx->LastStatus == STATUS_NOT_SUPPORTED)
                            ? GUI_COL_TEXT_WARN
                            : GUI_COL_TEXT_DIM;
        (void)gui_draw_wrapped(ctx, GUI_BODY_X0, 127, GUI_BODY_W, 169, 15,
                               note, ApexFontUiRegular, note_col);
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, 170, GUI_BODY_X1, GUI_BODY_Y1,
                                 GUI_BODY_X0, 171, "Tab/Arrows: focus  Enter: Next",
                                 ApexFontUiRegular, GUI_COL_TEXT_DIM);
    } else if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        int32_t y = 39;
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 118, 15,
                             "WARNING: All data on target disk will be erased!",
                             ApexFontUiBold, GUI_COL_TEXT_WARN);
        y += 2;
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Disk: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->DiskLabel);
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 118, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), cap_buf);
        gui_str_append(line_buf, sizeof(line_buf), " - ");
        gui_str_append(line_buf, sizeof(line_buf), gui_fs_name(ctx->SelectedFs));
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 118, 15,
                             line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);
        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Existing: ");
        if (ctx->DiskInfo.HasExistingApexInstall) {
            gui_str_append(line_buf, sizeof(line_buf), "Apex gen ");
            gui_append_u64(line_buf, sizeof(line_buf), ctx->DiskInfo.ExistingGeneration);
        } else if (ctx->DiskInfo.HasExistingMbr) {
            gui_str_append(line_buf, sizeof(line_buf), "MBR partition table");
        } else {
            gui_str_append(line_buf, sizeof(line_buf), "none");
        }
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, y, GUI_BODY_X1, 120,
                                 GUI_BODY_X0, y, line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);

        uint32_t chk_col = ctx->ConfirmedWipe ? GUI_COL_ACCENT : GUI_COL_BTN_IDLE;
        gui_fill_box(s, APEX_CHK_WIPE_X, APEX_CHK_WIPE_Y, APEX_CHK_WIPE_W, APEX_CHK_WIPE_H, chk_col);
        gui_draw_frame(s, APEX_CHK_WIPE_X, APEX_CHK_WIPE_Y, APEX_CHK_WIPE_W, APEX_CHK_WIPE_H, GUI_COL_WHITE);
        if (ctx->FocusControl == APEX_GUI_FOCUS_CHK_WIPE) {
            gui_draw_focus_ring(s, APEX_CHK_WIPE_X, APEX_CHK_WIPE_Y, APEX_CHK_WIPE_W, APEX_CHK_WIPE_H);
        }
        gui_draw_text_centered(ctx, APEX_CHK_WIPE_X, APEX_CHK_WIPE_Y, APEX_CHK_WIPE_W, APEX_CHK_WIPE_H,
                               ctx->ConfirmedWipe ? "[X] Wipe disk confirmed" : "[ ] Confirm disk wipe",
                               ApexFontUiBold, GUI_COL_WHITE, FALSE);

        const char *hint = ctx->ConfirmedWipe
                           ? "Ready. Press Enter to install."
                           : "Space: confirm wipe  Esc: cancel";
        uint32_t hcol = GUI_COL_TEXT_DIM;
        if (!ctx->ConfirmedWipe && ctx->LastStatus == STATUS_ACCESS_DENIED) {
            hint = ctx->StatusText;
            hcol = GUI_COL_TEXT_WARN;
        }
        (void)gui_draw_wrapped(ctx, GUI_BODY_X0, 154, GUI_BODY_W, GUI_BODY_Y1, 15,
                               hint, ApexFontUiRegular, hcol);
    } else if (ctx->Page == APEX_GUI_PAGE_INSTALLING || ctx->Page == APEX_GUI_PAGE_COMPLETE) {
        const char *stage_s = (ctx->Page == APEX_GUI_PAGE_COMPLETE)
                              ? "Stage: Complete"
                              : gui_stage_label(ctx->CurrentStage);
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, 40, GUI_BODY_X1, 58,
                                 GUI_BODY_X0, 41, stage_s, ApexFontUiBold, GUI_COL_WHITE);

        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Disk: ");
        gui_str_append(line_buf, sizeof(line_buf), ctx->DiskLabel);
        (void)gui_draw_wrapped(ctx, GUI_BODY_X0, 60, GUI_BODY_W, 96, 15,
                               line_buf, ApexFontUiRegular, GUI_COL_TEXT_BODY);

        char pct_buf[16];
        pct_buf[0] = '\0';
        gui_append_u64(pct_buf, sizeof(pct_buf), ctx->ProgressPct);
        gui_str_append(pct_buf, sizeof(pct_buf), "%");

        line_buf[0] = '\0';
        gui_str_append(line_buf, sizeof(line_buf), "Progress: ");
        gui_str_append(line_buf, sizeof(line_buf), pct_buf);
        gui_str_append(line_buf, sizeof(line_buf), "  FS: ");
        gui_str_append(line_buf, sizeof(line_buf), gui_fs_name(ctx->SelectedFs));
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, 76, GUI_BODY_X1, 93,
                                 GUI_BODY_X0, 76, line_buf, ApexFontUiRegular, GUI_COL_TEXT_DIM);

        int32_t bar_w = 204;
        int32_t fill_w = (int32_t)((ctx->ProgressPct * (uint32_t)bar_w) / 100U);
        if (fill_w > bar_w) fill_w = bar_w;
        gui_fill_box(s, 174, 95, bar_w, 22, GUI_COL_BTN_IDLE);
        if (fill_w > 0) gui_fill_box(s, 174, 95, fill_w, 22, GUI_COL_ACCENT);
        gui_draw_frame(s, 174, 95, bar_w, 22, GUI_COL_WHITE);
        gui_draw_text_centered(ctx, 174, 95, bar_w, 22, pct_buf, ApexFontUiBold, GUI_COL_WHITE, FALSE);

        int32_t y = gui_draw_wrapped(ctx, GUI_BODY_X0, 122, GUI_BODY_W, GUI_BODY_Y1, 15,
                                     ctx->StatusText, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        if (ctx->Page == APEX_GUI_PAGE_COMPLETE) {
            (void)gui_draw_wrapped(ctx, GUI_BODY_X0, y + 2, GUI_BODY_W, GUI_BODY_Y1, 14,
                                   "Files & MBR checked (not boot-tested).",
                                   ApexFontUiRegular, GUI_COL_TEXT_DIM);
        }
    } else if (ctx->Page == APEX_GUI_PAGE_ERROR) {
        const char *state_hdr = gui_target_modified(ctx)
                                ? "Target disk modified (NOT rolled back)"
                                : "Target disk untouched (0 writes)";
        int32_t y = 40;
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, GUI_BODY_Y1, 15,
                             state_hdr, ApexFontUiBold, GUI_COL_TEXT_WARN);
        y += 4;
        y = gui_draw_wrapped(ctx, GUI_BODY_X0, y, GUI_BODY_W, 168, 16,
                             ctx->StatusText, ApexFontUiRegular, GUI_COL_TEXT_BODY);
        (void)y;
        (void)gui_draw_text_clip(ctx, GUI_BODY_X0, 170, GUI_BODY_X1, GUI_BODY_Y1,
                                 GUI_BODY_X0, 171, "Enter: Retry   Esc: Exit",
                                 ApexFontUiRegular, GUI_COL_TEXT_DIM);
    }

    /* Footer action buttons: Back, Next/Install/Finish/Retry, Cancel/Exit */
    BOOLEAN back_enabled = (!ctx->Cancelled &&
                            (ctx->Page == APEX_GUI_PAGE_DISK_SELECT ||
                             ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE ||
                             ctx->Page == APEX_GUI_PAGE_ERROR)) ? TRUE : FALSE;
    BOOLEAN next_enabled = (!ctx->Cancelled && !ctx->InstallInProgress &&
                            !(ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE && !ctx->ConfirmedWipe))
                           ? TRUE : FALSE;
    BOOLEAN cancel_enabled = (!ctx->Cancelled && !ctx->InstallInProgress) ? TRUE : FALSE;

    const char *next_lbl = "Next";
    if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        next_lbl = "Install";
    } else if (ctx->Page == APEX_GUI_PAGE_INSTALLING) {
        next_lbl = "Wait...";
    } else if (ctx->Page == APEX_GUI_PAGE_COMPLETE) {
        next_lbl = "Finish";
    } else if (ctx->Page == APEX_GUI_PAGE_ERROR) {
        next_lbl = "Retry";
    }
    const char *cancel_lbl = gui_target_modified(ctx) ? "Exit" : "Cancel";

    gui_render_button(ctx, APEX_BTN_BACK_X, APEX_BTN_BACK_Y, APEX_BTN_BACK_W, APEX_BTN_BACK_H,
                      back_enabled ? GUI_COL_BTN_IDLE : GUI_COL_DISABLED,
                      back_enabled ? GUI_COL_BORDER : GUI_COL_DISABLED_BDR,
                      back_enabled ? GUI_COL_WHITE : GUI_COL_DISABLED_TXT,
                      "Back",
                      (ctx->FocusControl == APEX_GUI_FOCUS_BACK) ? TRUE : FALSE,
                      back_enabled ? FALSE : TRUE);

    gui_render_button(ctx, APEX_BTN_NEXT_X, APEX_BTN_NEXT_Y, APEX_BTN_NEXT_W, APEX_BTN_NEXT_H,
                      next_enabled ? GUI_COL_ACCENT : GUI_COL_DISABLED,
                      next_enabled ? GUI_COL_WHITE : GUI_COL_DISABLED_BDR,
                      next_enabled ? GUI_COL_WHITE : GUI_COL_DISABLED_TXT,
                      next_lbl,
                      (ctx->FocusControl == APEX_GUI_FOCUS_NEXT) ? TRUE : FALSE,
                      next_enabled ? FALSE : TRUE);

    gui_render_button(ctx, APEX_BTN_CANCEL_X, APEX_BTN_CANCEL_Y, APEX_BTN_CANCEL_W, APEX_BTN_CANCEL_H,
                      cancel_enabled ? GUI_COL_BTN_IDLE : GUI_COL_DISABLED,
                      cancel_enabled ? GUI_COL_BORDER : GUI_COL_DISABLED_BDR,
                      cancel_enabled ? GUI_COL_WHITE : GUI_COL_DISABLED_TXT,
                      cancel_lbl,
                      (ctx->FocusControl == APEX_GUI_FOCUS_CANCEL) ? TRUE : FALSE,
                      cancel_enabled ? FALSE : TRUE);

    ctx->RenderCount++;
    ctx->LastFrameCrc32 = GdiSurfCrc32(s);
    if (ctx->PresentCb) {
        ctx->PresentCount++;
        ctx->PresentCb(ctx->PresentCtx, ctx);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS gui_do_back(APEX_GUI_INSTALLER *ctx) {
    if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
        ctx->Page = APEX_GUI_PAGE_WELCOME;
    } else if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        ctx->Page = APEX_GUI_PAGE_DISK_SELECT;
    } else if (ctx->Page == APEX_GUI_PAGE_ERROR) {
        ctx->Page = APEX_GUI_PAGE_CONFIRM_WIPE;
        ctx->ConfirmedWipe = FALSE;
    }
    ctx->LastStatus = STATUS_SUCCESS;
    gui_set_default_focus(ctx);
    return GuiInstallerRender(ctx);
}

static NTSTATUS gui_do_cancel(APEX_GUI_INSTALLER *ctx) {
    ctx->Cancelled     = TRUE;
    ctx->ConfirmedWipe = FALSE;
    ctx->FocusControl  = APEX_GUI_FOCUS_NONE;
    ctx->LastStatus    = STATUS_SUCCESS;
    if (!gui_target_modified(ctx)) {
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                     "Installation cancelled by user; zero writes performed.");
    } else {
        gui_str_copy(ctx->StatusText, sizeof(ctx->StatusText),
                     "Installer exited after disk writes; target disk was modified.");
    }
    return GuiInstallerRender(ctx);
}

static NTSTATUS gui_do_advance(APEX_GUI_INSTALLER *ctx) {
    if (ctx->Page == APEX_GUI_PAGE_WELCOME) {
        ctx->Page = APEX_GUI_PAGE_DISK_SELECT;
        ctx->LastStatus = STATUS_SUCCESS;
        gui_set_default_focus(ctx);
        return GuiInstallerRender(ctx);
    }
    if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
        ctx->Page = APEX_GUI_PAGE_CONFIRM_WIPE;
        ctx->ConfirmedWipe = FALSE;
        ctx->LastStatus = STATUS_SUCCESS;
        gui_set_default_focus(ctx);
        return GuiInstallerRender(ctx);
    }
    if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        return gui_execute_install(ctx);
    }
    if (ctx->Page == APEX_GUI_PAGE_COMPLETE) {
        ctx->RebootRequested = TRUE;
        return GuiInstallerRender(ctx);
    }
    if (ctx->Page == APEX_GUI_PAGE_ERROR) {
        ctx->Page = APEX_GUI_PAGE_CONFIRM_WIPE;
        ctx->ConfirmedWipe = FALSE;
        ctx->LastStatus = STATUS_SUCCESS;
        gui_set_default_focus(ctx);
        return GuiInstallerRender(ctx);
    }
    return STATUS_SUCCESS;
}

NTSTATUS GuiInstallerHandleKey(APEX_GUI_INSTALLER *ctx, uint32_t vk) {
    if (!ctx) return STATUS_INVALID_PARAMETER;

    /* Once cancelled or actively installing, block all triggers (zero-write lock) */
    if (ctx->Cancelled || ctx->InstallInProgress) {
        ctx->LastStatus = STATUS_ACCESS_DENIED;
        return STATUS_ACCESS_DENIED;
    }

    if (vk == APEX_VK_ESCAPE) {
        return gui_do_cancel(ctx);
    }

    if (vk == APEX_VK_BACK) {
        return gui_do_back(ctx);
    }

    if (vk == APEX_VK_TAB) {
        gui_cycle_focus(ctx, 1);
        return GuiInstallerRender(ctx);
    }

    if (vk == APEX_VK_RIGHT || vk == APEX_VK_DOWN) {
        gui_cycle_focus(ctx, 1);
        return GuiInstallerRender(ctx);
    }

    if (vk == APEX_VK_LEFT || vk == APEX_VK_UP) {
        gui_cycle_focus(ctx, -1);
        return GuiInstallerRender(ctx);
    }

    if (vk == APEX_VK_SPACE) {
        if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
            ctx->ConfirmedWipe = ctx->ConfirmedWipe ? FALSE : TRUE;
            ctx->LastStatus    = STATUS_SUCCESS;
            ctx->FocusControl  = ctx->ConfirmedWipe ? APEX_GUI_FOCUS_NEXT : APEX_GUI_FOCUS_CHK_WIPE;
            return GuiInstallerRender(ctx);
        }
        if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
            if (ctx->FocusControl == APEX_GUI_FOCUS_FS_EXT2) {
                ctx->SelectedFs = APEX_INSTALL_FS_EXT2;
                ctx->LastStatus = STATUS_SUCCESS;
                return GuiInstallerRender(ctx);
            }
        }
        return STATUS_SUCCESS;
    }

    if (vk == APEX_VK_RETURN) {
        if (ctx->FocusControl == APEX_GUI_FOCUS_BACK) {
            return gui_do_back(ctx);
        }
        if (ctx->FocusControl == APEX_GUI_FOCUS_CANCEL) {
            return gui_do_cancel(ctx);
        }
        return gui_do_advance(ctx);
    }

    return STATUS_SUCCESS;
}

NTSTATUS GuiInstallerHandleClick(APEX_GUI_INSTALLER *ctx, int32_t x, int32_t y) {
    if (!ctx) return STATUS_INVALID_PARAMETER;
    if (ctx->Cancelled || ctx->InstallInProgress) {
        ctx->LastStatus = STATUS_ACCESS_DENIED;
        return STATUS_ACCESS_DENIED;
    }

    if (gui_hit(x, y, APEX_BTN_CANCEL_X, APEX_BTN_CANCEL_Y, APEX_BTN_CANCEL_W, APEX_BTN_CANCEL_H)) {
        return gui_do_cancel(ctx);
    }
    if (gui_hit(x, y, APEX_BTN_BACK_X, APEX_BTN_BACK_Y, APEX_BTN_BACK_W, APEX_BTN_BACK_H)) {
        return gui_do_back(ctx);
    }
    if (gui_hit(x, y, APEX_BTN_NEXT_X, APEX_BTN_NEXT_Y, APEX_BTN_NEXT_W, APEX_BTN_NEXT_H)) {
        return gui_do_advance(ctx);
    }

    if (ctx->Page == APEX_GUI_PAGE_DISK_SELECT) {
        if (gui_hit(x, y, APEX_OPT_SCHEME_X, APEX_OPT_SCHEME_Y, APEX_OPT_SCHEME_W, APEX_OPT_SCHEME_H)) {
            ctx->UseGpt = ctx->UseGpt ? FALSE : TRUE;
            ctx->LastStatus = STATUS_SUCCESS;
            return GuiInstallerRender(ctx);
        }
        if (gui_hit(x, y, APEX_OPT_EXT2_X, APEX_OPT_EXT2_Y, APEX_OPT_EXT2_W, APEX_OPT_EXT2_H)) {
            ctx->SelectedFs   = APEX_INSTALL_FS_EXT2;
            ctx->FocusControl = APEX_GUI_FOCUS_FS_EXT2;
            ctx->LastStatus   = STATUS_SUCCESS;
            return GuiInstallerRender(ctx);
        }

    }

    if (ctx->Page == APEX_GUI_PAGE_CONFIRM_WIPE) {
        if (gui_hit(x, y, APEX_CHK_WIPE_X, APEX_CHK_WIPE_Y, APEX_CHK_WIPE_W, APEX_CHK_WIPE_H)) {
            return GuiInstallerHandleKey(ctx, APEX_VK_SPACE);
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS GuiInstallerProcessMessages(APEX_GUI_INSTALLER *ctx) {
    if (!ctx || ctx->Hwnd == 0U) return STATUS_INVALID_PARAMETER;
    APEX_USER_MSG msg;
    NTSTATUS last_st = STATUS_SUCCESS;
    while (UserWmPeekMessageForHwnd(ctx->Hwnd, &msg, TRUE)) {
        if (msg.Message == APEX_WM_KEYDOWN) {
            last_st = GuiInstallerHandleKey(ctx, (uint32_t)msg.WParam);
        } else if (msg.Message == APEX_WM_LBUTTONDOWN) {
            int32_t x = (int32_t)(uint16_t)(msg.LParam & 0xFFFFLL);
            int32_t y = (int32_t)(uint16_t)((msg.LParam >> 16) & 0xFFFFLL);
            last_st = GuiInstallerHandleClick(ctx, x, y);
        } else if (msg.Message == APEX_WM_PAINT) {
            USER_PAINTSTRUCT ps;
            if (UserWmBeginPaint(ctx->Hwnd, &ps)) {
                last_st = GuiInstallerRender(ctx);
                (void)UserWmEndPaint(ctx->Hwnd);
            }
        }
    }
    return last_st;
}

void GuiInstallerVerifyLogoPixels(const APEX_GUI_INSTALLER *ctx, APEX_GUI_LOGO_PIXELS *out_px) {
    if (!out_px) return;
    out_px->GreenPixels = 0U;
    out_px->BlackPixels = 0U;
    out_px->WhitePixels = 0U;
    if (!ctx || !ctx->Surface || !ctx->Surface->Pixels) return;

    const APEX_SURFACE *s = ctx->Surface;
    for (uint32_t dy = 0U; dy < APEX_INSTALLER_LOGO_HEIGHT; ++dy) {
        uint32_t py = (uint32_t)GUI_LOGO_Y + dy;
        if (py >= s->Height) break;
        for (uint32_t dx = 0U; dx < APEX_INSTALLER_LOGO_WIDTH; ++dx) {
            uint32_t px = (uint32_t)GUI_LOGO_X + dx;
            if (px >= s->Width) break;
            uint32_t rgb = s->Pixels[py * s->StridePixels + px] & 0x00FFFFFFU;
            if (rgb == GUI_COL_BRAND_GREEN || rgb == 0x001D4ED8U || rgb == 0x0038BDF8U) {
                out_px->GreenPixels++;
            } else if (rgb == GUI_COL_BLACK || rgb == 0x000F172AU) {
                out_px->BlackPixels++;
            } else if (rgb == GUI_COL_WHITE || rgb == 0x00F8FAFCU) {
                out_px->WhitePixels++;
            }
        }
    }
}

void GuiInstallerSetPartitionScheme(APEX_GUI_INSTALLER *ctx, BOOLEAN use_gpt) {
    if (!ctx) return;
    ctx->UseGpt = use_gpt ? TRUE : FALSE;
}


/* ============================================================================
 * Paragon OS Milestone 68.3: Interactive 6-Page Multi-Bus Graphical Installer
 *
 * Drives M68InstallEnumerateDisks() and M68InstallRun() across ATA, AHCI,
 * NVMe, and VirtIO-SCSI on BGA, UEFI GOP, and virtio-gpu 2D framebuffers
 * (800x600, 1024x768, 1280x720) with full keyboard & mouse navigation.
 * ============================================================================ */
#if defined(__x86_64__) && !defined(APEX_HOST_BUILD)
#include "apex_hal.h"
#include "apex_ke.h"
#include "apex_io.h"
#include "apex_win32k.h"
#include "apex_theme.h"
#include "apex_iso9660.h"
#include "apex_install_m68.h"
#include "apex_tjf.h"
#include "apex_usb.h"

typedef enum _M68_WIZ_PAGE {
    M68_WIZ_WELCOME = 0,
    M68_WIZ_DISK_SELECT = 1,
    M68_WIZ_PARTITION = 2,
    M68_WIZ_CONFIRM = 3,
    M68_WIZ_INSTALLING = 4,
    M68_WIZ_RESULT = 5
} M68_WIZ_PAGE;

typedef struct _M68_WIZ_STATE {
    BOOLEAN                    IsUefi;
    BOOLEAN                    SelectedUefi;
    M68_WIZ_PAGE               Page;
    M68_INSTALL_DISK_CANDIDATE Disks[APEX_BLK_MAX_DISKS];
    uint32_t                   DiskCount;
    int32_t                    SelectedDisk;
    BOOLEAN                    ConfirmChecked;
    BOOLEAN                    InstallLocked;
    uint32_t                   FocusIdx;
    M68_INSTALL_STAGE          CurStage;
    uint32_t                   FilesDone;
    uint32_t                   FilesTotal;
    uint64_t                   BytesDone;
    uint64_t                   BytesTotal;
    char                       CurItem[64];
    M68_INSTALL_RESULT         Result;
    LONG                       Wx, Wy, Ww, Wh;
} M68_WIZ_STATE;

static NTSTATUS m68_wiz_iso_read_cb(void *ctx, uint64_t offset, void *buf, uint32_t len, uint32_t *out_read) {
    const char *path = (const char *)ctx;
    return Iso9660ReadFileRange(path, offset, buf, len, out_read);
}

static void m68_wiz_logo_plot(void *ctx, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    (void)ctx;
    EngFillRect((LONG)x, (LONG)y, (LONG)w, (LONG)h, 0xFF000000U | rgb);
}

static void m68_wiz_u32_to_str(uint64_t v, char *out, SIZE_T cap) {
    char tmp[24];
    SIZE_T n = 0U;
    if (cap == 0U) return;
    if (v == 0ULL) {
        out[0] = '0';
        if (cap > 1U) out[1] = '\0';
        return;
    }
    while (v > 0ULL && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10ULL));
        v /= 10ULL;
    }
    SIZE_T p = 0U;
    while (n > 0U && p + 1U < cap) out[p++] = tmp[--n];
    out[p] = '\0';
}

static void m68_wiz_append(char *dst, SIZE_T cap, const char *src) {
    if (!dst || !src || cap == 0U) return;
    SIZE_T i = 0U;
    while (i < cap && dst[i] != '\0') i++;
    SIZE_T j = 0U;
    while (i + 1U < cap && src[j] != '\0') dst[i++] = src[j++];
    if (i < cap) dst[i] = '\0';
}

static const char *m68_wiz_stage_name(M68_INSTALL_STAGE st) {
    switch (st) {
        case M68_STAGE_VALIDATE:      return "Validating Package";
        case M68_STAGE_PARTITION:     return "Partitioning Target Disk";
        case M68_STAGE_FORMAT:        return "Formatting FAT32 Volumes";
        case M68_STAGE_BOOTLOADER:    return "Installing Bootloader";
        case M68_STAGE_COPY_FILES:    return "Copying System Files";
        case M68_STAGE_VERIFY_SHA256: return "Verifying SHA-256 Integrity";
        case M68_STAGE_SEED_REGISTRY: return "Configuring First Boot";
        case M68_STAGE_COMPLETE:      return "Installation Complete";
        default:                      return "Preparing...";
    }
}

static void m68_wiz_draw_btn(LONG x, LONG y, LONG w, LONG h, const char *lbl,
                             BOOLEAN primary, BOOLEAN focused, BOOLEAN enabled) {
    uint32_t bg = !enabled ? 0xFF334155U : (primary ? 0xFF2563EBU : 0xFF1E293BU);
    uint32_t bd = focused ? 0xFF38BDF8U : (primary ? 0xFF60A5FAU : 0xFF475569U);
    uint32_t fg = enabled ? 0xFFF8FAFCU : 0xFF94A3B8U;
    EngFillRect(x, y, w, h, bg);
    EngDrawRect(x, y, w, h, bd);
    if (focused) EngDrawRect(x - 1, y - 1, w + 2, h + 2, 0xFF38BDF8U);
    EngDrawText(x + 14, y + (h - 8) / 2, lbl, fg, 0);
}

static void m68_wiz_render(M68_WIZ_STATE *st, LONG mx, LONG my) {
    PVIDEO_MODE_INFO vm = VideoGetModeInfo();
    LONG scr_w = (vm && vm->Width >= 640U) ? (LONG)vm->Width : 800;
    LONG scr_h = (vm && vm->Height >= 480U) ? (LONG)vm->Height : 600;

    st->Ww = 720;
    st->Wh = 500;
    st->Wx = (scr_w - st->Ww) / 2;
    st->Wy = (scr_h - st->Wh) / 2;
    if (st->Wx < 8) st->Wx = 8;
    if (st->Wy < 8) st->Wy = 8;

    LONG wx = st->Wx, wy = st->Wy, ww = st->Ww, wh = st->Wh;
    LONG sb_w = 200;
    LONG bx = wx + sb_w + 24;
    LONG by = wy + 28;
    LONG bw = ww - sb_w - 44;

    EngFillGradientV(0, 0, scr_w, scr_h, 0xFF0B1120U, 0xFF172554U);
    EngFillRect(wx + 6, wy + 6, ww, wh, 0xFF020617U);
    EngFillRect(wx, wy, ww, wh, 0xFF0F172AU);
    EngDrawRect(wx, wy, ww, wh, 0xFF334155U);

    EngFillGradientV(wx + 1, wy + 1, sb_w, wh - 2, 0xFF0A1224U, 0xFF1E3A8AU);
    EngFillRect(wx + 1, wy + 1, ww - 2, 4, 0xFF38BDF8U);
    (void)ApexInstallerLogoRender((int32_t)(wx + (sb_w - (LONG)APEX_INSTALLER_LOGO_WIDTH) / 2),
                                  (int32_t)(wy + 20), 1U, m68_wiz_logo_plot, NULL);
    EngDrawText(wx + 24, wy + 162, "PARAGON OS", 0xFFF8FAFCU, 0);
    EngDrawText(wx + 24, wy + 178, "v0.5.4.2 Setup", 0xFF38BDF8U, 0);

    static const char *kSteps[6] = {
        "1. Welcome",
        "2. Target Disk",
        "3. Boot Mode",
        "4. Confirm",
        "5. Installing",
        "6. Complete"
    };
    for (int i = 0; i < 6; ++i) {
        LONG sy = wy + 218 + i * 32;
        BOOLEAN cur = ((int)st->Page == i);
        BOOLEAN done = ((int)st->Page > i);
        if (cur) EngFillRect(wx + 10, sy - 6, sb_w - 20, 24, 0xFF2563EBU);
        EngDrawText(wx + 20, sy + 2, kSteps[i],
                    cur ? 0xFFF8FAFCU : (done ? 0xFF38BDF8U : 0xFF94A3B8U), 0);
    }

    LONG btn_y = wy + wh - 52;
    if (st->Page == M68_WIZ_WELCOME) {
        EngDrawText(bx, by, "Paragon OS v0.5.4.2 Setup", 0xFFF8FAFCU, 0);
        EngDrawText(bx, by + 26, "Clean-install Paragon OS onto a local disk.", 0xFFCBD5E1U, 0);
        EngFillRect(bx, by + 62, bw, 110, 0xFF1E293BU);
        EngDrawRect(bx, by + 62, bw, 110, 0xFF334155U);
        EngDrawText(bx + 14, by + 80, st->IsUefi ? "Firmware: UEFI x86_64 (GPT + FAT32 ESP)"
                                                 : "Firmware: Legacy BIOS (MBR + GRUB)",
                    0xFF38BDF8U, 0);
        char res_line[64];
        res_line[0] = '\0';
        m68_wiz_append(res_line, sizeof(res_line), "Display: ");
        char nb[16];
        m68_wiz_u32_to_str((uint64_t)scr_w, nb, sizeof(nb));
        m68_wiz_append(res_line, sizeof(res_line), nb);
        m68_wiz_append(res_line, sizeof(res_line), "x");
        m68_wiz_u32_to_str((uint64_t)scr_h, nb, sizeof(nb));
        m68_wiz_append(res_line, sizeof(res_line), nb);
        EngDrawText(bx + 14, by + 106, res_line, 0xFFCBD5E1U, 0);
        EngDrawText(bx + 14, by + 132, "Controls: Tab / Enter / Space / Esc or Mouse", 0xFF94A3B8U, 0);

        m68_wiz_draw_btn(bx, btn_y, 170, 34, "Exit to Shell", FALSE, st->FocusIdx == 1U, TRUE);
        m68_wiz_draw_btn(bx + bw - 190, btn_y, 190, 34, "Install Paragon OS", TRUE, st->FocusIdx == 0U, TRUE);
    } else if (st->Page == M68_WIZ_DISK_SELECT) {
        EngDrawText(bx, by, "Select Target Disk", 0xFFF8FAFCU, 0);
        EngDrawText(bx, by + 24, "Installer media is protected and excluded.", 0xFF94A3B8U, 0);

        uint32_t eligible_cnt = 0U;
        for (uint32_t i = 0U; i < st->DiskCount && i < 6U; ++i) {
            const M68_INSTALL_DISK_CANDIDATE *d = &st->Disks[i];
            if (d->Eligible) eligible_cnt++;
            LONG ry = by + 56 + (LONG)i * 52;
            BOOLEAN sel = ((int32_t)i == st->SelectedDisk);
            EngFillRect(bx, ry, bw, 44, sel ? 0xFF1D4ED8U : 0xFF1E293BU);
            EngDrawRect(bx, ry, bw, 44, sel ? 0xFF38BDF8U : 0xFF334155U);
            char line[96];
            line[0] = '\0';
            m68_wiz_append(line, sizeof(line), d->Name);
            m68_wiz_append(line, sizeof(line), " [");
            m68_wiz_append(line, sizeof(line), ApexBlkBusName(d->BusType));
            m68_wiz_append(line, sizeof(line), "] ");
            char mib_s[16];
            m68_wiz_u32_to_str(d->TotalMiB, mib_s, sizeof(mib_s));
            m68_wiz_append(line, sizeof(line), mib_s);
            m68_wiz_append(line, sizeof(line), " MiB");
            if (!d->Eligible) m68_wiz_append(line, sizeof(line), " (Ineligible)");
            EngDrawText(bx + 12, ry + 8, line, d->Eligible ? 0xFFF8FAFCU : 0xFF94A3B8U, 0);
            EngDrawText(bx + 12, ry + 26, d->Model[0] ? d->Model : "Generic Block Disk", 0xFFCBD5E1U, 0);
        }
        if (eligible_cnt == 0U) {
            EngFillRect(bx, by + 64, bw, 60, 0xFF450A0AU);
            EngDrawRect(bx, by + 64, bw, 60, 0xFFEF4444U);
            EngDrawText(bx + 14, by + 88, "No eligible target disk (>= 128 MiB) detected.", 0xFFFCA5A5U, 0);
        }
        BOOLEAN can_next = (st->SelectedDisk >= 0 && (uint32_t)st->SelectedDisk < st->DiskCount &&
                            st->Disks[st->SelectedDisk].Eligible);
        m68_wiz_draw_btn(bx, btn_y, 110, 34, "Back", FALSE, st->FocusIdx == 1U, TRUE);
        m68_wiz_draw_btn(bx + 124, btn_y, 110, 34, "Cancel", FALSE, st->FocusIdx == 2U, TRUE);
        m68_wiz_draw_btn(bx + bw - 130, btn_y, 130, 34, "Next", TRUE, st->FocusIdx == 0U, can_next);
    } else if (st->Page == M68_WIZ_PARTITION) {
        EngDrawText(bx, by, "Boot Mode & Partition Table", 0xFFF8FAFCU, 0);
        EngDrawText(bx, by + 22,
                    st->IsUefi ? "Detected Firmware: UEFI x86_64 (GPT recommended)"
                               : "Detected Firmware: Legacy BIOS (MBR recommended)",
                    0xFF94A3B8U, 0);

        /* Interactive Boot Mode cards (click or press B / Left / Right to toggle) */
        LONG card_w = (bw - 12) / 2;
        LONG card_y = by + 44;
        LONG card_h = 84;
        BOOLEAN bios_sel = !st->SelectedUefi;
        BOOLEAN uefi_sel = st->SelectedUefi;

        EngFillRect(bx, card_y, card_w, card_h, bios_sel ? 0xFF1D4ED8U : 0xFF1E293BU);
        EngDrawRect(bx, card_y, card_w, card_h, bios_sel ? 0xFF38BDF8U : 0xFF475569U);
        EngDrawText(bx + 10, card_y + 12, bios_sel ? "[X] Legacy BIOS (MBR)" : "[ ] Legacy BIOS (MBR)", 0xFFF8FAFCU, 0);
        EngDrawText(bx + 10, card_y + 36, "GRUB 2.14 + Active Part 1", 0xFFCBD5E1U, 0);
        EngDrawText(bx + 10, card_y + 56, "FAT32 LFN System (C:\\)", 0xFF94A3B8U, 0);

        LONG uefi_x = bx + card_w + 12;
        EngFillRect(uefi_x, card_y, card_w, card_h, uefi_sel ? 0xFF1D4ED8U : 0xFF1E293BU);
        EngDrawRect(uefi_x, card_y, card_w, card_h, uefi_sel ? 0xFF38BDF8U : 0xFF475569U);
        EngDrawText(uefi_x + 10, card_y + 12, uefi_sel ? "[X] UEFI x86_64 (GPT)" : "[ ] UEFI x86_64 (GPT)", 0xFFF8FAFCU, 0);
        EngDrawText(uefi_x + 10, card_y + 36, "64 MiB FAT32 ESP + GPT", 0xFFCBD5E1U, 0);
        EngDrawText(uefi_x + 10, card_y + 56, "FAT32 LFN System (C:\\)", 0xFF94A3B8U, 0);

        EngFillRect(bx, by + 140, bw, 74, 0xFF1E293BU);
        EngDrawRect(bx, by + 140, bw, 74, 0xFF334155U);
        if (st->SelectedUefi != st->IsUefi) {
            EngDrawText(bx + 12, by + 152, "Note: Selected mode differs from current firmware.", 0xFFFBBF24U, 0);
        } else {
            EngDrawText(bx + 12, by + 152, "Matches detected firmware (recommended).", 0xFF4ADE80U, 0);
        }
        EngDrawText(bx + 12, by + 176, "Click a mode or press B / Left / Right to switch.", 0xFF94A3B8U, 0);
        EngDrawText(bx + 12, by + 194, "Filesystem: FAT32 LFN (exFAT disabled)", 0xFF94A3B8U, 0);

        m68_wiz_draw_btn(bx, btn_y, 110, 34, "Back", FALSE, st->FocusIdx == 1U, TRUE);
        m68_wiz_draw_btn(bx + 124, btn_y, 110, 34, "Cancel", FALSE, st->FocusIdx == 2U, TRUE);
        m68_wiz_draw_btn(bx + bw - 130, btn_y, 130, 34, "Next", TRUE, st->FocusIdx == 0U, TRUE);
    } else if (st->Page == M68_WIZ_CONFIRM) {
        EngDrawText(bx, by, "Confirm Erase & Install", 0xFFFCA5A5U, 0);
        EngFillRect(bx, by + 40, bw, 132, 0xFF450A0AU);
        EngDrawRect(bx, by + 40, bw, 132, 0xFFEF4444U);
        EngDrawText(bx + 14, by + 58, "WARNING: ALL DATA ON TARGET DISK WILL BE ERASED!", 0xFFFECACAU, 0);
        if (st->SelectedDisk >= 0 && (uint32_t)st->SelectedDisk < st->DiskCount) {
            const M68_INSTALL_DISK_CANDIDATE *d = &st->Disks[st->SelectedDisk];
            char tline[96];
            tline[0] = '\0';
            m68_wiz_append(tline, sizeof(tline), "Target: ");
            m68_wiz_append(tline, sizeof(tline), d->Name);
            m68_wiz_append(tline, sizeof(tline), " (");
            m68_wiz_append(tline, sizeof(tline), ApexBlkBusName(d->BusType));
            m68_wiz_append(tline, sizeof(tline), ") - ");
            char mib_s[16];
            m68_wiz_u32_to_str(d->TotalMiB, mib_s, sizeof(mib_s));
            m68_wiz_append(tline, sizeof(tline), mib_s);
            m68_wiz_append(tline, sizeof(tline), " MiB");
            EngDrawText(bx + 14, by + 88, tline, 0xFFF8FAFCU, 0);
            EngDrawText(bx + 14, by + 114, d->Model[0] ? d->Model : "Generic Block Disk", 0xFFCBD5E1U, 0);
        }
        EngDrawText(bx + 14, by + 142, "Cancel/Back writes 0 bytes to disk.", 0xFF94A3B8U, 0);

        LONG cbx = bx, cby = by + 198;
        EngFillRect(cbx, cby, 20, 20, st->ConfirmChecked ? 0xFF2563EBU : 0xFF1E293BU);
        EngDrawRect(cbx, cby, 20, 20, st->FocusIdx == 0U ? 0xFF38BDF8U : 0xFF94A3B8U);
        if (st->ConfirmChecked) EngDrawText(cbx + 6, cby + 6, "X", 0xFFF8FAFCU, 0);
        EngDrawText(cbx + 30, cby + 6, "I understand all data on this disk will be erased", 0xFFF8FAFCU, 0);

        m68_wiz_draw_btn(bx, btn_y, 110, 34, "Back", FALSE, st->FocusIdx == 2U, !st->InstallLocked);
        m68_wiz_draw_btn(bx + 124, btn_y, 110, 34, "Cancel", FALSE, st->FocusIdx == 3U, !st->InstallLocked);
        m68_wiz_draw_btn(bx + bw - 180, btn_y, 180, 34, "Erase & Install", TRUE,
                         st->FocusIdx == 1U, st->ConfirmChecked && !st->InstallLocked);
    } else if (st->Page == M68_WIZ_INSTALLING) {
        EngDrawText(bx, by, "Installing Paragon OS v0.5.4.2", 0xFFF8FAFCU, 0);
        EngDrawText(bx, by + 34, m68_wiz_stage_name(st->CurStage), 0xFF38BDF8U, 0);
        EngDrawText(bx, by + 62, st->CurItem[0] ? st->CurItem : "Working...", 0xFFCBD5E1U, 0);

        LONG pbx = bx, pby = by + 108, pbw = bw, pbh = 26;
        EngFillRect(pbx, pby, pbw, pbh, 0xFF1E293BU);
        EngDrawRect(pbx, pby, pbw, pbh, 0xFF475569U);
        uint32_t pct = 0U;
        if (st->BytesTotal > 0ULL) {
            pct = (uint32_t)((st->BytesDone * 100ULL) / st->BytesTotal);
            if (pct > 100U) pct = 100U;
        }
        LONG fill_w = (LONG)(((uint64_t)(pbw - 4) * pct) / 100ULL);
        if (fill_w > 0) EngFillRect(pbx + 2, pby + 2, fill_w, pbh - 4, 0xFF2563EBU);

        char pline[64];
        pline[0] = '\0';
        char nb[16];
        m68_wiz_u32_to_str(pct, nb, sizeof(nb));
        m68_wiz_append(pline, sizeof(pline), nb);
        m68_wiz_append(pline, sizeof(pline), "%  (");
        m68_wiz_u32_to_str(st->FilesDone, nb, sizeof(nb));
        m68_wiz_append(pline, sizeof(pline), nb);
        m68_wiz_append(pline, sizeof(pline), "/");
        m68_wiz_u32_to_str(st->FilesTotal, nb, sizeof(nb));
        m68_wiz_append(pline, sizeof(pline), nb);
        m68_wiz_append(pline, sizeof(pline), " files)");
        EngDrawText(bx, pby + 38, pline, 0xFF94A3B8U, 0);
    } else {
        BOOLEAN ok = (st->Result.Outcome == M68_INSTALL_SUCCESS);
        EngDrawText(bx, by, ok ? "Installation Complete" : "Installation Failed",
                    ok ? 0xFF4ADE80U : 0xFFFCA5A5U, 0);
        EngFillRect(bx, by + 44, bw, 148, ok ? 0xFF052E16U : 0xFF450A0AU);
        EngDrawRect(bx, by + 44, bw, 148, ok ? 0xFF22C55EU : 0xFFEF4444U);
        if (ok) {
            EngDrawText(bx + 14, by + 64, "Paragon OS v0.5.4.2 has been installed and verified.", 0xFFF8FAFCU, 0);
            EngDrawText(bx + 14, by + 94, "Remove installation media before rebooting.", 0xFFCBD5E1U, 0);
            EngDrawText(bx + 14, by + 124, "First boot will launch Paragon OS OOBE Setup.", 0xFF38BDF8U, 0);
            m68_wiz_draw_btn(bx, btn_y, 150, 34, "Shutdown", FALSE, st->FocusIdx == 1U, TRUE);
            m68_wiz_draw_btn(bx + bw - 160, btn_y, 160, 34, "Reboot Now", TRUE, st->FocusIdx == 0U, TRUE);
        } else {
            EngDrawText(bx + 14, by + 64, m68_wiz_stage_name(st->Result.FailedStage), 0xFFFECACAU, 0);
            EngDrawText(bx + 14, by + 94,
                        st->Result.TargetModified ? "Disk state: Target disk was modified."
                                                  : "Disk state: Target disk was NOT modified (0 bytes).",
                        0xFFF8FAFCU, 0);
            m68_wiz_draw_btn(bx, btn_y, 150, 34, "Exit to Shell", FALSE, st->FocusIdx == 0U, TRUE);
            m68_wiz_draw_btn(bx + bw - 150, btn_y, 150, 34, "Shutdown", FALSE, st->FocusIdx == 1U, TRUE);
        }
    }

    EngFillRect(mx, my, 9, 9, 0xFF38BDF8U); EngFillRect(mx + 1, my + 1, 7, 7, 0xFFF8FAFCU);
    VideoPresentFull();
}

static void m68_wiz_progress_cb(void *ctx, const M68_INSTALL_PROGRESS *prog) {
    M68_WIZ_STATE *st = (M68_WIZ_STATE *)ctx;
    if (!st || !prog) return;
    st->CurStage   = prog->Stage;
    st->FilesDone  = prog->FilesDone;
    st->FilesTotal = prog->FilesTotal;
    st->BytesDone  = prog->BytesDone;
    st->BytesTotal = prog->BytesTotal;
    st->CurItem[0] = '\0';
    if (prog->Detail) m68_wiz_append(st->CurItem, sizeof(st->CurItem), prog->Detail);
    PINPUT_STATE in = Ps2GetInputState();
    m68_wiz_render(st, in ? in->MouseX : 400, in ? in->MouseY : 300);
}

static void m68_wiz_emit_page(M68_WIZ_PAGE page) {
    switch (page) {
        case M68_WIZ_WELCOME:     HalDisplayString("[M68_GUI_INST] PAGE=1_WELCOME\n"); break;
        case M68_WIZ_DISK_SELECT: HalDisplayString("[M68_GUI_INST] PAGE=2_DISK_SELECT\n"); break;
        case M68_WIZ_PARTITION:   HalDisplayString("[M68_GUI_INST] PAGE=3_PARTITION\n"); break;
        case M68_WIZ_CONFIRM:     HalDisplayString("[M68_GUI_INST] PAGE=4_CONFIRM\n"); break;
        case M68_WIZ_INSTALLING:  HalDisplayString("[M68_GUI_INST] PAGE=5_INSTALLING\n"); break;
        case M68_WIZ_RESULT:      HalDisplayString("[M68_GUI_INST] PAGE=6_RESULT\n"); break;
        default: break;
    }
}

BOOLEAN M68GuiInstallerRun(BOOLEAN is_uefi) {
    PVIDEO_MODE_INFO vm = VideoGetModeInfo();
    if (!vm || vm->Width == 0U || vm->Height == 0U) {
        HalDisplayString("[M68_GUI_INST] No graphical framebuffer available.\n");
        return FALSE;
    }

    M68_WIZ_STATE st;
    for (SIZE_T i = 0U; i < sizeof(st); ++i) ((uint8_t *)&st)[i] = 0U;
    st.IsUefi = is_uefi;
    st.SelectedUefi = is_uefi;
    st.Page = M68_WIZ_WELCOME;
    st.SelectedDisk = -1;
    st.DiskCount = M68InstallEnumerateDisks(M68_INST_MIN_BASE_MIB * 1024ULL * 1024ULL,
                                            is_uefi,
                                            st.Disks, APEX_BLK_MAX_DISKS);
    for (uint32_t i = 0U; i < st.DiskCount; ++i) {
        if (st.Disks[i].Eligible) {
            st.SelectedDisk = (int32_t)i;
            break;
        }
    }

    BOOLEAN dirty = TRUE;
    m68_wiz_emit_page(st.Page);

    for (;;) {
        UsbPollHid();
        PINPUT_STATE in = Ps2GetInputState();
        LONG cur_mx = in ? in->MouseX : 400;
        LONG cur_my = in ? in->MouseY : 300;
        if (dirty) {
            m68_wiz_render(&st, cur_mx, cur_my);
            dirty = FALSE;
        }

        if (st.Page == M68_WIZ_INSTALLING) {
            st.InstallLocked = TRUE;
            uint8_t *man_buf = NULL;
            SIZE_T man_sz = 0U;
            if (Iso9660IsMounted() &&
                NT_SUCCESS(Iso9660ReadWholeFile("\\INSTALL\\INSTALL.MAN", &man_buf, &man_sz)) &&
                man_buf != NULL) {
                M68_INSTALL_OPTIONS opts;
                for (SIZE_T i = 0U; i < sizeof(opts); ++i) ((uint8_t *)&opts)[i] = 0U;
                opts.TargetDiskId   = (st.SelectedDisk >= 0) ? st.Disks[st.SelectedDisk].DiskId : 0U;
                opts.Mode           = st.SelectedUefi ? M68_INSTALL_MODE_UEFI_GPT : M68_INSTALL_MODE_BIOS_MBR;
                opts.FirmwareIsUefi = st.IsUefi;
                opts.ConfirmWipe    = st.ConfirmChecked;
                opts.UnattendedOobe = FALSE;
                opts.InstallVersion = "0.5.4.2";
                opts.Hostname       = "PARAGON-PC";
                opts.ManifestBuf    = (const char *)man_buf;
                opts.ManifestSize   = man_sz;
                opts.PkgReadFn      = m68_wiz_iso_read_cb;
                opts.PkgReadCtx     = (void *)"\\INSTALL\\PARAGON.PKG";
                opts.ProgressFn     = m68_wiz_progress_cb;
                opts.ProgressCtx    = &st;
                (void)M68InstallRun(&opts, &st.Result);
                ExFreePoolWithTag(man_buf, 0x33544146U);
            } else {
                st.Result.Outcome = M68_INSTALL_FAILED_PRE_WRITE;
                st.Result.FailedStage = M68_STAGE_VALIDATE;
                st.Result.TargetModified = FALSE;
            }
            st.Page = M68_WIZ_RESULT;
            st.FocusIdx = 0U;
            if (st.Result.Outcome == M68_INSTALL_SUCCESS) {
                HalDisplayString("[M68_GUI_INST] INSTALL_COMPLETE outcome=SUCCESS\n");
            } else {
                HalDisplayString("[M68_GUI_INST] INSTALL_FAILED outcome=");
                HalPrintDec((ULONG)st.Result.Outcome);
                HalDisplayString(" stage=");
                HalPrintDec((ULONG)st.Result.FailedStage);
                HalDisplayString(" status=");
                HalPrintHex((ULONG)st.Result.Status);
                HalDisplayString("\n");
            }
            m68_wiz_emit_page(st.Page);
            dirty = TRUE;
            continue;
        }

        ULONG kind = 0U;
        while ((kind = Ps2PeekNextInputKind()) != 0U) {
            BOOLEAN activate = FALSE;
            BOOLEAN go_back = FALSE;
            BOOLEAN do_cancel = FALSE;
            if (kind == 2U) {
                ULONG vk = 0U, sc = 0U;
                char ch = 0;
                if (!Ps2PopKeyEvent(&vk, &sc, &ch)) break;
                (void)sc;
                if (ch == 27 || vk == 0x1BU) {
                    do_cancel = TRUE;
                } else if (ch == '\t' || vk == 0x09U) {
                    uint32_t max_f = (st.Page == M68_WIZ_WELCOME || st.Page == M68_WIZ_RESULT) ? 2U
                                     : (st.Page == M68_WIZ_CONFIRM ? 4U : 3U);
                    st.FocusIdx = (st.FocusIdx + 1U) % max_f;
                    dirty = TRUE;
                } else if (ch == ' ' || vk == 0x20U) {
                    if (st.Page == M68_WIZ_CONFIRM && st.FocusIdx == 0U) {
                        st.ConfirmChecked = st.ConfirmChecked ? FALSE : TRUE;
                        if (st.ConfirmChecked) st.FocusIdx = 1U;
                        dirty = TRUE;
                    } else {
                        activate = TRUE;
                    }
                } else if (ch == '\r' || ch == '\n' || vk == 0x0DU) {
                    if (st.Page == M68_WIZ_CONFIRM && st.FocusIdx == 0U && !st.ConfirmChecked) {
                        st.ConfirmChecked = TRUE;
                        st.FocusIdx = 1U;
                        dirty = TRUE;
                    } else {
                        activate = TRUE;
                    }
                } else if ((ch == 's' || ch == 'S') && st.Page == M68_WIZ_RESULT) {
                    HalDisplayString("[M68_GUI_INST] ACTION=SHUTDOWN\n");
                    AcpiShutdownSystem();
                } else if ((ch == 'r' || ch == 'R') && st.Page == M68_WIZ_RESULT &&
                           st.Result.Outcome == M68_INSTALL_SUCCESS) {
                    HalDisplayString("[M68_GUI_INST] ACTION=REBOOT\n");
                    AcpiRebootSystem();
                } else if (st.Page == M68_WIZ_PARTITION &&
                           (ch == 'b' || ch == 'B' || ch == 'm' || ch == 'M' ||
                            vk == 0x25U || vk == 0x27U || vk == 0x26U || vk == 0x28U)) {
                    st.SelectedUefi = st.SelectedUefi ? FALSE : TRUE;
                    HalDisplayString(st.SelectedUefi
                                         ? "[INSTALL_UI] STEP3_BOOT_MODE_TOGGLE mode=UEFI_GPT\n"
                                         : "[INSTALL_UI] STEP3_BOOT_MODE_TOGGLE mode=BIOS_MBR\n");
                    HalDisplayString(st.SelectedUefi
                                         ? "[INSTALL_UI] BOOT_MODE_CHOICE=UEFI_GPT\n"
                                         : "[INSTALL_UI] BOOT_MODE_CHOICE=BIOS_MBR\n");
                    dirty = TRUE;
                } else if (st.Page == M68_WIZ_DISK_SELECT && (vk == 0x26U || vk == 0x28U)) {
                    if (st.DiskCount > 0U) {
                        int32_t dir = (vk == 0x26U) ? -1 : 1;
                        int32_t nxt = st.SelectedDisk + dir;
                        if (nxt < 0) nxt = (int32_t)st.DiskCount - 1;
                        if (nxt >= (int32_t)st.DiskCount) nxt = 0;
                        st.SelectedDisk = nxt;
                        dirty = TRUE;
                    }
                }
            } else if (kind == 1U) {
                LONG mx = 0, my = 0;
                UCHAR btn = 0, chg = 0;
                if (!Ps2PopMouseEvent(&mx, &my, &btn, &chg)) break;
                dirty = TRUE;
                if ((chg & 1U) && (btn & 1U)) {
                    LONG bx = st.Wx + 224;
                    LONG bw = st.Ww - 244;
                    LONG btn_y = st.Wy + st.Wh - 52;
                    if (st.Page == M68_WIZ_WELCOME) {
                        if (my >= btn_y && my <= btn_y + 34) {
                            if (mx >= bx && mx <= bx + 170) do_cancel = TRUE;
                            else if (mx >= bx + bw - 190 && mx <= bx + bw) { st.FocusIdx = 0U; activate = TRUE; }
                        }
                    } else if (st.Page == M68_WIZ_DISK_SELECT) {
                        for (uint32_t i = 0U; i < st.DiskCount && i < 6U; ++i) {
                            LONG ry = st.Wy + 28 + 56 + (LONG)i * 52;
                            if (mx >= bx && mx <= bx + bw && my >= ry && my <= ry + 44) {
                                st.SelectedDisk = (int32_t)i;
                            }
                        }
                        if (my >= btn_y && my <= btn_y + 34) {
                            if (mx >= bx && mx <= bx + 110) go_back = TRUE;
                            else if (mx >= bx + 124 && mx <= bx + 234) do_cancel = TRUE;
                            else if (mx >= bx + bw - 130 && mx <= bx + bw) { st.FocusIdx = 0U; activate = TRUE; }
                        }
                    } else if (st.Page == M68_WIZ_PARTITION) {
                        LONG card_w = (bw - 12) / 2;
                        LONG card_y = st.Wy + 28 + 44;
                        if (my >= card_y && my <= card_y + 84) {
                            if (mx >= bx && mx <= bx + card_w) {
                                st.SelectedUefi = FALSE;
                                HalDisplayString("[INSTALL_UI] STEP3_BOOT_MODE_TOGGLE mode=BIOS_MBR\n");
                                HalDisplayString("[INSTALL_UI] BOOT_MODE_CHOICE=BIOS_MBR\n");
                            } else if (mx >= bx + card_w + 12 && mx <= bx + bw) {
                                st.SelectedUefi = TRUE;
                                HalDisplayString("[INSTALL_UI] STEP3_BOOT_MODE_TOGGLE mode=UEFI_GPT\n");
                                HalDisplayString("[INSTALL_UI] BOOT_MODE_CHOICE=UEFI_GPT\n");
                            }
                        }
                        if (my >= btn_y && my <= btn_y + 34) {
                            if (mx >= bx && mx <= bx + 110) go_back = TRUE;
                            else if (mx >= bx + 124 && mx <= bx + 234) do_cancel = TRUE;
                            else if (mx >= bx + bw - 130 && mx <= bx + bw) { st.FocusIdx = 0U; activate = TRUE; }
                        }
                    } else if (st.Page == M68_WIZ_CONFIRM) {
                        LONG cby = st.Wy + 28 + 198;
                        if (mx >= bx && mx <= bx + bw && my >= cby && my <= cby + 24) {
                            st.ConfirmChecked = st.ConfirmChecked ? FALSE : TRUE;
                            if (st.ConfirmChecked) st.FocusIdx = 1U;
                        } else if (my >= btn_y && my <= btn_y + 34) {
                            if (mx >= bx && mx <= bx + 110) go_back = TRUE;
                            else if (mx >= bx + 124 && mx <= bx + 234) do_cancel = TRUE;
                            else if (mx >= bx + bw - 180 && mx <= bx + bw && st.ConfirmChecked) {
                                st.FocusIdx = 1U;
                                activate = TRUE;
                            }
                        }
                    } else if (st.Page == M68_WIZ_RESULT) {
                        if (my >= btn_y && my <= btn_y + 34) {
                            if (st.Result.Outcome == M68_INSTALL_SUCCESS) {
                                if (mx >= bx && mx <= bx + 150) {
                                    HalDisplayString("[M68_GUI_INST] ACTION=SHUTDOWN\n");
                                    AcpiShutdownSystem();
                                } else if (mx >= bx + bw - 160 && mx <= bx + bw) {
                                    HalDisplayString("[M68_GUI_INST] ACTION=REBOOT\n");
                                    AcpiRebootSystem();
                                }
                            } else {
                                if (mx >= bx && mx <= bx + 150) return FALSE;
                                if (mx >= bx + bw - 150 && mx <= bx + bw) AcpiShutdownSystem();
                            }
                        }
                    }
                }
            } else {
                break;
            }

            if (do_cancel && !st.InstallLocked) {
                HalDisplayString("[M68_GUI_INST] CANCEL_ZERO_WRITE\n");
                return FALSE;
            }
            if (go_back && !st.InstallLocked && st.Page > M68_WIZ_WELCOME) {
                st.Page = (M68_WIZ_PAGE)((int)st.Page - 1);
                st.FocusIdx = 0U;
                m68_wiz_emit_page(st.Page);
                dirty = TRUE;
                continue;
            }
            if (activate) {
                if (st.Page == M68_WIZ_WELCOME) {
                    if (st.FocusIdx == 1U) {
                        HalDisplayString("[M68_GUI_INST] CANCEL_ZERO_WRITE\n");
                        return FALSE;
                    }
                    st.Page = M68_WIZ_DISK_SELECT;
                    st.FocusIdx = 0U;
                    m68_wiz_emit_page(st.Page);
                    dirty = TRUE;
                } else if (st.Page == M68_WIZ_DISK_SELECT) {
                    if (st.FocusIdx == 1U) {
                        st.Page = M68_WIZ_WELCOME;
                        st.FocusIdx = 0U;
                    } else if (st.FocusIdx == 2U) {
                        HalDisplayString("[M68_GUI_INST] CANCEL_ZERO_WRITE\n");
                        return FALSE;
                    } else if (st.SelectedDisk >= 0 && (uint32_t)st.SelectedDisk < st.DiskCount &&
                               st.Disks[st.SelectedDisk].Eligible) {
                        st.Page = M68_WIZ_PARTITION;
                        st.FocusIdx = 0U;
                    }
                    m68_wiz_emit_page(st.Page);
                    dirty = TRUE;
                } else if (st.Page == M68_WIZ_PARTITION) {
                    if (st.FocusIdx == 1U) {
                        st.Page = M68_WIZ_DISK_SELECT;
                        st.FocusIdx = 0U;
                    } else if (st.FocusIdx == 2U) {
                        HalDisplayString("[M68_GUI_INST] CANCEL_ZERO_WRITE\n");
                        return FALSE;
                    } else {
                        st.Page = M68_WIZ_CONFIRM;
                        st.FocusIdx = 0U;
                    }
                    m68_wiz_emit_page(st.Page);
                    dirty = TRUE;
                } else if (st.Page == M68_WIZ_CONFIRM) {
                    if (st.FocusIdx == 2U) {
                        st.Page = M68_WIZ_PARTITION;
                        st.FocusIdx = 0U;
                        m68_wiz_emit_page(st.Page);
                        dirty = TRUE;
                    } else if (st.FocusIdx == 3U) {
                        HalDisplayString("[M68_GUI_INST] CANCEL_ZERO_WRITE\n");
                        return FALSE;
                    } else if (st.FocusIdx == 1U && st.ConfirmChecked && !st.InstallLocked) {
                        st.Page = M68_WIZ_INSTALLING;
                        m68_wiz_emit_page(st.Page);
                        dirty = TRUE;
                    }
                } else if (st.Page == M68_WIZ_RESULT) {
                    if (st.Result.Outcome == M68_INSTALL_SUCCESS) {
                        if (st.FocusIdx == 1U) {
                            HalDisplayString("[M68_GUI_INST] ACTION=SHUTDOWN\n");
                            AcpiShutdownSystem();
                        } else {
                            HalDisplayString("[M68_GUI_INST] ACTION=REBOOT\n");
                            AcpiRebootSystem();
                        }
                    } else {
                        if (st.FocusIdx == 1U) AcpiShutdownSystem();
                        return FALSE;
                    }
                }
            }
        }
        __asm__ __volatile__ ("sti; hlt");
    }
}
#endif
