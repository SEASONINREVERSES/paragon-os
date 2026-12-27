/* ============================================================================
 * Paragon OS Milestone 69 — Modular M69 Styling, Cursor & Tray Syscall Dispatch
 * Dispatches SYSCALL64_M69_* (0x2080..0x2087) with strict user-buffer probing
 * via Arch64CopyFromUser / Arch64CopyToUser (zero Ring 0 FP/SSE, bounded stack).
 * ============================================================================ */

#include "arch/amd64/apex_arch64.h"
#include "apex_m69.h"
#include "apex_ke.h"
#include "apex_win32k.h"
#include "apex_ke.h"

static uint32_t m69_cur_pid(void) {
    uint64_t cr3 = 0ULL;
    __asm__ __volatile__ ("movq %%cr3, %0" : "=r"(cr3));
    uint32_t pid = (uint32_t)((cr3 >> 12) & 0xFFFFFFFFULL);
    return (pid != 0U) ? pid : 1U;
}

NTSTATUS Sys64DispatchM69(uint64_t ordinal, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    (void)a3;
    uint32_t pid = m69_cur_pid();
    switch (ordinal) {
        case SYSCALL64_M69_SET_NC_THEME_ATLAS: {
            if (a0 == 0ULL) {
                ParagonDecoResetDefault();
                return STATUS_SUCCESS;
            }
            M69_NC_ATLAS_REQ req;
            if (!Arch64CopyFromUser(a0, &req, sizeof(req))) {
                return STATUS_ACCESS_VIOLATION;
            }
            req.Metrics.Name[sizeof(req.Metrics.Name) - 1U] = '\0';
            NTSTATUS vst = ParagonDecoValidateMetrics(&req.Metrics);
            if (!NT_SUCCESS(vst)) return vst;

            if ((req.Metrics.Flags & M69_DECO_FLAG_HAS_ATLAS) != 0U) {
                uint32_t bytes = req.Metrics.AtlasPixelBytes;
                if (req.AtlasPixelsPtr == 0ULL || bytes == 0U || bytes > M69_DECO_MAX_ATLAS_BYTES) {
                    return STATUS_INVALID_PARAMETER;
                }
                uint32_t *tmp = (uint32_t *)ExAllocatePoolWithTag((SIZE_T)bytes, M69_POOL_TAG_DECO);
                if (!tmp) return STATUS_INSUFFICIENT_RESOURCES;
                if (!Arch64CopyFromUser(req.AtlasPixelsPtr, tmp, (SIZE_T)bytes)) {
                    ExFreePoolWithTag(tmp, M69_POOL_TAG_DECO);
                    return STATUS_ACCESS_VIOLATION;
                }
                NTSTATUS st = ParagonDecoSetAtlas(&req.Metrics, tmp, bytes);
                ExFreePoolWithTag(tmp, M69_POOL_TAG_DECO);
                return st;
            }
            return ParagonDecoSetAtlas(&req.Metrics, NULL, 0U);
        }
        case SYSCALL64_M69_GET_NC_METRICS: {
            if (a0 == 0ULL) return STATUS_ACCESS_VIOLATION;
            M69_DECO_METRICS m;
            ParagonDecoGetMetrics(&m);
            return Arch64CopyToUser(a0, &m, sizeof(m)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        case SYSCALL64_M69_NC_HITTEST_PAINT: {
            M69_NC_FRAME_REQ req;
            if (a0 == 0ULL || !Arch64CopyFromUser(a0, &req, sizeof(req))) {
                return STATUS_ACCESS_VIOLATION;
            }
            req.Title[sizeof(req.Title) - 1U] = '\0';
            req.OutHitTest = ParagonDecoHitTest(req.X, req.Y, req.Width, req.Height,
                                                req.TestX, req.TestY);
            if ((req.Flags & 1U) != 0U) {
                PVIDEO_MODE_INFO vm = VideoGetModeInfo();
                if (vm && vm->Framebuffer && vm->Width > 0U && vm->Height > 0U) {
                    ParagonDecoPaintFrameToBuffer(vm->Framebuffer,
                                                  (int32_t)vm->Width, (int32_t)vm->Height,
                                                  req.X, req.Y, req.Width, req.Height,
                                                  req.Active ? TRUE : FALSE,
                                                  req.HoverBtn, req.PressedBtn, req.Title);
                    VideoPresentRect(req.X, req.Y, req.Width, req.Height);
                }
            }
            return Arch64CopyToUser(a0, &req, sizeof(req)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        case SYSCALL64_M69_CURSOR_CREATE: {
            M69_CURSOR_CREATE_REQ req;
            if (a0 == 0ULL || !Arch64CopyFromUser(a0, &req, sizeof(req))) {
                return STATUS_ACCESS_VIOLATION;
            }
            if (req.Width == 0U || req.Height == 0U ||
                req.Width > M69_CURSOR_MAX_DIM || req.Height > M69_CURSOR_MAX_DIM ||
                req.HotspotX >= req.Width || req.HotspotY >= req.Height ||
                req.ArgbPixelsPtr == 0ULL) {
                return STATUS_INVALID_PARAMETER;
            }
            uint32_t bytes = req.Width * req.Height * 4U;
            uint32_t *tmp = (uint32_t *)ExAllocatePoolWithTag((SIZE_T)bytes, M69_POOL_TAG_CURSOR);
            if (!tmp) return STATUS_INSUFFICIENT_RESOURCES;
            if (!Arch64CopyFromUser(req.ArgbPixelsPtr, tmp, (SIZE_T)bytes)) {
                ExFreePoolWithTag(tmp, M69_POOL_TAG_CURSOR);
                return STATUS_ACCESS_VIOLATION;
            }
            uint64_t h = 0ULL;
            NTSTATUS st = M69CursorCreate(pid, req.Width, req.Height,
                                          req.HotspotX, req.HotspotY, req.DelayMs,
                                          tmp, &h);
            ExFreePoolWithTag(tmp, M69_POOL_TAG_CURSOR);
            if (!NT_SUCCESS(st)) return st;
            req.OutHandle = h;
            return Arch64CopyToUser(a0, &req, sizeof(req)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
        }
        case SYSCALL64_M69_CURSOR_SET: {
            NTSTATUS st = M69CursorSetActive(pid, a0);
            if (!NT_SUCCESS(st)) return st;
            /* Optional live composite at (a1, a2) when a1 != 0xFFFFFFFFFFFFFFFF */
            if (a1 != 0xFFFFFFFFFFFFFFFFULL && a2 != 0xFFFFFFFFFFFFFFFFULL) {
                PVIDEO_MODE_INFO vm = VideoGetModeInfo();
                if (vm && vm->Framebuffer && vm->Width > 0U && vm->Height > 0U) {
                    int32_t cx0 = 0, cy0 = 0, cw = 0, ch = 0;
                    if (M69CursorCompositeToBuffer(vm->Framebuffer,
                                                   (int32_t)vm->Width, (int32_t)vm->Height,
                                                   (int32_t)a1, (int32_t)a2,
                                                   &cx0, &cy0, &cw, &ch)) {
                        VideoPresentRect(cx0, cy0, cw, ch);
                    }
                }
            }
            return STATUS_SUCCESS;
        }
        case SYSCALL64_M69_CURSOR_DESTROY:
            return M69CursorDestroy(pid, a0);
        case SYSCALL64_M69_TRAY_NOTIFY: {
            M69_TRAY_NOTIFY_REQ req;
            if (a0 == 0ULL || !Arch64CopyFromUser(a0, &req, sizeof(req))) {
                return STATUS_ACCESS_VIOLATION;
            }
            req.Tip[sizeof(req.Tip) - 1U] = '\0';
            return M69TrayNotify(pid, &req);
        }
        case SYSCALL64_M69_TRAY_SUBSCRIBE: {
            if (a1 == 0ULL || a1 == 1ULL) {
                return M69TraySubscribe(a0, (a1 != 0ULL) ? TRUE : FALSE);
            }
            if (a1 == 2ULL) {
                if (a2 == 0ULL) return STATUS_ACCESS_VIOLATION;
                M69_TRAY_EVENT evt;
                NTSTATUS st = M69TrayDequeueEvent(&evt);
                if (!NT_SUCCESS(st)) return st;
                return Arch64CopyToUser(a2, &evt, sizeof(evt)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
            }
            if (a1 == 4ULL) {
                if (a2 == 0ULL) return STATUS_ACCESS_VIOLATION;
                M69_SUBSYS_STATS st;
                M69GetStats(&st);
                return Arch64CopyToUser(a2, &st, sizeof(st)) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
            }
            return STATUS_INVALID_PARAMETER;
        }
        default:
            return STATUS_INVALID_SYSTEM_SERVICE;
    }
}
