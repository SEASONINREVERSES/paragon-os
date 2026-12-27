#ifndef APEX_M69_H
#define APEX_M69_H

#include "apex_types.h"
#include "apex_m67.h"

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AU)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND              ((NTSTATUS)0xC0000225U)
#endif
#ifndef STATUS_NO_MORE_ENTRIES
#define STATUS_NO_MORE_ENTRIES        ((NTSTATUS)0x8000001AU)
#endif
#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023U)
#endif

/* ============================================================================
 * Paragon OS Milestone 69 (v0.5.4 Paragon UX Overhaul — WO-M69)
 * Pre-Flight win32k.sys & SHELL32 Styling Floor:
 *   1. Native Declarative Window Decoration Engine (paragon-deco, 'Pd69')
 *   2. 32-bpp Premultiplied ARGB HCURSOR & Standalone Xcursor ('Cr69')
 *   3. Shell_NotifyIconA/W System-Tray IPC & Push Subscription ('Tr69')
 * Clean MIT C11 — Zero Ring 0 SVG/XML, Zero Ring 0 FP/SSE, Bounded Stack.
 * ============================================================================ */

/* 4-Byte ASCII Kernel Pool Tags */
#define M69_POOL_TAG_DECO            0x39366450U /* 'Pd69' */
#define M69_POOL_TAG_CURSOR          0x39367243U /* 'Cr69' */
#define M69_POOL_TAG_TRAY            0x39367254U /* 'Tr69' */

/* Bounds & Capacities */
#define M69_DECO_MAGIC               0x4F434544U /* 'DECO' */
#define M69_DECO_VERSION             1U
#define M69_DECO_MAX_TITLEBAR_H      64U
#define M69_DECO_MIN_TITLEBAR_H      16U
#define M69_DECO_MAX_BORDER_W        16U
#define M69_DECO_MAX_CORNER_R        16U
#define M69_DECO_MAX_BTN_W           48U
#define M69_DECO_MAX_BTN_H           48U
#define M69_DECO_MAX_ATLAS_W         512U
#define M69_DECO_MAX_ATLAS_H         256U
#define M69_DECO_MAX_ATLAS_PIXELS    (M69_DECO_MAX_ATLAS_W * M69_DECO_MAX_ATLAS_H)
#define M69_DECO_MAX_ATLAS_BYTES     (M69_DECO_MAX_ATLAS_PIXELS * 4U)

#define M69_CURSOR_MAX_HANDLES       64U
#define M69_CURSOR_HANDLE_BASE       0x69C00000ULL
#define M69_CURSOR_MAX_DIM           128U
#define M69_CURSOR_MAX_BYTES         (M69_CURSOR_MAX_DIM * M69_CURSOR_MAX_DIM * 4U)

#define M69_TRAY_MAX_ICONS           32U
#define M69_TRAY_MAX_SUBSCRIBERS     8U
#define M69_TRAY_EVENT_QUEUE_CAP     64U

/* Built-in paragon-deco Preset IDs */
#define M69_DECO_PRESET_BREEZE_LIGHT 0U
#define M69_DECO_PRESET_BREEZE_DARK  1U
#define M69_DECO_PRESET_CLASSIC_NT   2U
#define M69_DECO_PRESET_COUNT        3U

/* Caption Button IDs */
#define M69_BTN_NONE                 0U
#define M69_BTN_MINIMIZE             1U
#define M69_BTN_MAXIMIZE             2U
#define M69_BTN_CLOSE                3U

/* Caption Button States */
#define M69_BTN_STATE_NORMAL         0U
#define M69_BTN_STATE_HOVER          1U
#define M69_BTN_STATE_PRESSED        2U

/* Win32 Non-Client Hit-Test Codes */
#define M69_HTNOWHERE                0
#define M69_HTCLIENT                 1
#define M69_HTCAPTION                2
#define M69_HTMINBUTTON              8
#define M69_HTMAXBUTTON              9
#define M69_HTLEFT                   10
#define M69_HTRIGHT                  11
#define M69_HTTOP                    12
#define M69_HTBOTTOM                 15
#define M69_HTCLOSE                  20

/* Shell_NotifyIcon Messages & Flags */
#define M69_NIM_ADD                  0x00000000U
#define M69_NIM_MODIFY               0x00000001U
#define M69_NIM_DELETE               0x00000002U

#define M69_NIF_MESSAGE              0x00000001U
#define M69_NIF_ICON                 0x00000002U
#define M69_NIF_TIP                  0x00000004U

#define M69_TRAY_EVT_ADD             1U
#define M69_TRAY_EVT_MODIFY          2U
#define M69_TRAY_EVT_DELETE          3U

/* ============================================================================
 * paragon-deco Declarative Metrics & Baked Atlas Header
 * ============================================================================ */
typedef struct _M69_DECO_METRICS {
    uint32_t Magic;              /* M69_DECO_MAGIC */
    uint32_t Version;            /* M69_DECO_VERSION */
    char     Name[48];
    uint32_t BorderLeft;
    uint32_t BorderRight;
    uint32_t BorderBottom;
    uint32_t TitlebarHeight;
    uint32_t CornerRadius;
    uint32_t ButtonWidth;
    uint32_t ButtonHeight;
    uint32_t ButtonSpacing;
    uint8_t  ButtonOrder[4];     /* Up to 3 buttons left-to-right on right side (M69_BTN_*) */
    uint32_t ActiveTitleBg;      /* 0xAARRGGBB */
    uint32_t ActiveTitleBgRight; /* Optional gradient right stop */
    uint32_t ActiveTitleFg;
    uint32_t ActiveBorderColor;
    uint32_t InactiveTitleBg;
    uint32_t InactiveTitleBgRight;
    uint32_t InactiveTitleFg;
    uint32_t InactiveBorderColor;
    uint32_t ButtonNormalBg;
    uint32_t ButtonHoverBg;
    uint32_t ButtonPressedBg;
    uint32_t CloseHoverBg;
    uint32_t ClosePressedBg;
    uint32_t ButtonGlyphColor;
    uint32_t AtlasWidth;         /* 0 if metrics-only, else baked 32-bpp premul ARGB atlas */
    uint32_t AtlasHeight;
    uint32_t AtlasPixelBytes;    /* Must equal AtlasWidth * AtlasHeight * 4 */
    uint32_t Flags;              /* Bit 0: has_baked_atlas, Bit 1: beveled_nt */
} M69_DECO_METRICS;

#define M69_DECO_FLAG_HAS_ATLAS      0x00000001U
#define M69_DECO_FLAG_BEVELED_NT     0x00000002U

/* Atlas submission request passed to SYSCALL64_M69_SET_NC_THEME_ATLAS */
typedef struct _M69_NC_ATLAS_REQ {
    M69_DECO_METRICS Metrics;
    uint64_t         AtlasPixelsPtr; /* Optional user/kernel pointer to AtlasPixelBytes */
} M69_NC_ATLAS_REQ;

/* Non-client frame render / hit-test request */
typedef struct _M69_NC_FRAME_REQ {
    int32_t  X;
    int32_t  Y;
    int32_t  Width;
    int32_t  Height;
    int32_t  TestX;
    int32_t  TestY;
    uint32_t Active;             /* 1 = active window, 0 = inactive */
    uint32_t HoverBtn;           /* M69_BTN_* */
    uint32_t PressedBtn;         /* M69_BTN_* */
    uint32_t Flags;              /* Bit 0: paint to active FB, Bit 1: hittest only */
    char     Title[64];
    int32_t  OutHitTest;
} M69_NC_FRAME_REQ;

/* ============================================================================
 * 32-bpp Premultiplied ARGB HCURSOR Structures
 * ============================================================================ */
typedef struct _M69_CURSOR_CREATE_REQ {
    uint32_t Width;
    uint32_t Height;
    uint32_t HotspotX;
    uint32_t HotspotY;
    uint32_t DelayMs;
    uint32_t Flags;
    uint64_t ArgbPixelsPtr;      /* Width * Height * 4 bytes premultiplied ARGB */
    uint64_t OutHandle;
} M69_CURSOR_CREATE_REQ;

typedef struct _M69_CURSOR_INFO {
    uint32_t Width;
    uint32_t Height;
    uint32_t HotspotX;
    uint32_t HotspotY;
    uint32_t DelayMs;
    uint32_t OwnerPid;
} M69_CURSOR_INFO;

/* ============================================================================
 * Shell_NotifyIconA/W System-Tray IPC Structures
 * ============================================================================ */
typedef struct _M69_TRAY_NOTIFY_REQ {
    uint32_t Message;            /* M69_NIM_ADD / MODIFY / DELETE */
    uint32_t Flags;              /* M69_NIF_MESSAGE | ICON | TIP */
    uint64_t Hwnd;
    uint32_t UID;
    uint32_t CallbackMessage;
    uint64_t HIcon;
    char     Tip[128];
} M69_TRAY_NOTIFY_REQ;

typedef struct _M69_TRAY_EVENT {
    uint32_t EventType;          /* M69_TRAY_EVT_ADD / MODIFY / DELETE */
    uint32_t OwnerPid;
    uint64_t Hwnd;
    uint32_t UID;
    uint32_t CallbackMessage;
    uint64_t HIcon;
    char     Tip[128];
} M69_TRAY_EVENT;

/* ============================================================================
 * M69 Subsystem Telemetry / Pool Audit Counters
 * ============================================================================ */
typedef struct _M69_SUBSYS_STATS {
    uint32_t DecoAtlasLoaded;
    uint32_t DecoAtlasAllocs;
    uint32_t DecoAtlasBytesLive;
    uint32_t DecoPaintsTotal;
    uint32_t ActiveCursors;
    uint32_t CursorBytesLive;
    uint32_t CursorCompositesTotal;
    uint32_t ActiveTrayIcons;
    uint32_t TrayBytesLive;
    uint32_t TraySubscribers;
    uint32_t TrayEventsDelivered;
    uint32_t TrayAutoReclaimed;
} M69_SUBSYS_STATS;

/* ============================================================================
 * Public Ring 0 + Host ASan/UBSan API
 * ============================================================================ */
void     M69Initialize(void);
void     M69Shutdown(void);
void     M69GetStats(M69_SUBSYS_STATS *out_stats);
uint32_t M69CleanupProcess(uint32_t pid);

/* paragon-deco Ring 0 Engine */
NTSTATUS ParagonDecoValidateMetrics(const M69_DECO_METRICS *m);
NTSTATUS ParagonDecoSetAtlas(const M69_DECO_METRICS *m, const uint32_t *atlas_pixels, uint32_t pixel_bytes);
void     ParagonDecoResetDefault(void);
void     ParagonDecoGetMetrics(M69_DECO_METRICS *out_metrics);
BOOLEAN  ParagonDecoHasAtlas(void);
int32_t  ParagonDecoHitTest(int32_t wx, int32_t wy, int32_t ww, int32_t wh,
                            int32_t px, int32_t py);
void     ParagonDecoPaintFrameToBuffer(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                       int32_t wx, int32_t wy, int32_t ww, int32_t wh,
                                       BOOLEAN active, uint32_t hover_btn, uint32_t pressed_btn,
                                       const char *title);

/* 32-bpp ARGB HCURSOR Engine */
NTSTATUS M69CursorCreate(uint32_t pid, uint32_t w, uint32_t h,
                         uint32_t hx, uint32_t hy, uint32_t delay_ms,
                         const uint32_t *argb_pixels, uint64_t *out_handle);
NTSTATUS M69CursorDestroy(uint32_t pid, uint64_t handle);
NTSTATUS M69CursorSetActive(uint32_t pid, uint64_t handle);
uint64_t M69CursorGetActive(void);
NTSTATUS M69CursorQueryInfo(uint64_t handle, M69_CURSOR_INFO *out_info);
BOOLEAN  M69CursorCompositeToBuffer(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                    int32_t mx, int32_t my,
                                    int32_t *out_x0, int32_t *out_y0,
                                    int32_t *out_w, int32_t *out_h);
uint32_t M69CursorCleanupProcess(uint32_t pid);

/* Shell_NotifyIconA/W Kernel Tray Registry */
NTSTATUS M69TrayNotify(uint32_t pid, const M69_TRAY_NOTIFY_REQ *req);
NTSTATUS M69TraySubscribe(uint64_t shell_hwnd, BOOLEAN subscribe);
NTSTATUS M69TrayDequeueEvent(M69_TRAY_EVENT *out_evt);
uint32_t M69TrayEnumIcons(M69_TRAY_EVENT *out_list, uint32_t cap);
uint32_t M69TrayCleanupProcess(uint32_t pid);

/* Ring 3 / Host paragon-deco Atlas Baker (lib/paragon_theme/deco_baker.c) */
NTSTATUS ParagonDecoLoadBuiltinPreset(uint32_t preset_id, M69_DECO_METRICS *out_m);
NTSTATUS ParagonDecoParseManifest(const char *text, SIZE_T len, M69_DECO_METRICS *out_m);
NTSTATUS ParagonDecoBakeAtlas(M69_DECO_METRICS *m, uint32_t *out_pixels, uint32_t max_bytes);

#endif /* APEX_M69_H */
