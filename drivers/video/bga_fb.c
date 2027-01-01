#include "apex_types.h"
#include "apex_hal.h"
#include "apex_io.h"
#include "apex_win32k.h"
#include "apex_gop_fb.h"
#ifdef __x86_64__
#include "apex_m74_swar.h"
#endif
#ifdef __x86_64__
#include "arch/amd64/apex_arch64.h"
#define VIDEO_FB_VA_BASE 0xFFFF900000000000ULL
#else
#include "apex_mm.h"
#define VIDEO_FB_VA_BASE 0x90000000U
#endif

/* Bochs Graphics Adapter (BGA / VBE) I/O Ports (QEMU -vga std) */
#define VBE_DISPI_IOPORT_INDEX   0x01CEU
#define VBE_DISPI_IOPORT_DATA    0x01CFU

#define VBE_DISPI_INDEX_ID       0x0U
#define VBE_DISPI_INDEX_XRES     0x1U
#define VBE_DISPI_INDEX_YRES     0x2U
#define VBE_DISPI_INDEX_BPP      0x3U
#define VBE_DISPI_INDEX_ENABLE   0x4U
#define VBE_DISPI_INDEX_VIRT_W   0x6U
#define VBE_DISPI_INDEX_VIRT_H   0x7U

#define VBE_DISPI_DISABLED       0x00U
#define VBE_DISPI_ENABLED        0x01U
#define VBE_DISPI_LFB_ENABLED    0x40U

#define PCI_CONFIG_ADDRESS       0x0CF8U
#define PCI_CONFIG_DATA          0x0CFCU

static VIDEO_MODE_INFO g_VideoMode;
static ULONG g_BgaMappedPages = 0U;
static PCSTR           g_FallbackReason = "none";

static inline void outw(uint16_t port, uint16_t val) {
    __asm__ __volatile__ ("outw %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint16_t inw(uint16_t port) {
    uint16_t val;
    __asm__ __volatile__ ("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ __volatile__ ("outl %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
    uint32_t val;
    __asm__ __volatile__ ("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t addr = 0x80000000U |
                    ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) |
                    ((uint32_t)func << 8) |
                    (offset & 0xFCU);
    outl(PCI_CONFIG_ADDRESS, addr);
    return inl(PCI_CONFIG_DATA);
}

static uint32_t find_bga_lfb_phys(void) {
    for (uint8_t dev = 0; dev < 32; ++dev) {
        uint32_t id = pci_read32(0, dev, 0, 0x00);
        if (id == 0xFFFFFFFFU) continue;
        uint16_t vendor = (uint16_t)(id & 0xFFFFU);
        uint16_t device = (uint16_t)((id >> 16) & 0xFFFFU);
        if ((vendor == 0x1234U && device == 0x1111U) ||
            (vendor == 0x80EEU && device == 0xBEEFU)) {
            uint32_t bar0 = pci_read32(0, dev, 0, 0x10);
            return bar0 & ~0x0FU;
        }
    }
    return 0;
}

static void bga_write(uint16_t index, uint16_t value) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    outw(VBE_DISPI_IOPORT_DATA, value);
}

static uint16_t bga_read(uint16_t index) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    return inw(VBE_DISPI_IOPORT_DATA);
}

NTSTATUS VideoMiniportInitialize(ULONG width, ULONG height) {
    g_VideoMode.Width          = width;
    g_VideoMode.Height         = height;
    g_VideoMode.Bpp            = 32;
    g_VideoMode.PitchBytes     = width * 4U;
    g_VideoMode.PhysBase       = 0;
    g_VideoMode.Framebuffer    = NULL;
    g_VideoMode.HardwareBacked = FALSE;
    g_VideoMode.Backend        = VideoBackendNone;
    g_FallbackReason           = "none";

#ifdef __x86_64__
    {
        BOOLEAN virtio_failed = FALSE;
        if (NT_SUCCESS(VirtioGpuInitialize(width, height, &g_VideoMode, &virtio_failed))) {
            g_FallbackReason = "none";
            return STATUS_SUCCESS;
        }
        g_FallbackReason = virtio_failed ? "init_failed" : "no_device";
        if (GopFbIsAvailable() && NT_SUCCESS(GopFbInitialize(&g_VideoMode))) {
            g_FallbackReason = "none";
            return STATUS_SUCCESS;
        }
    }
#endif

    uint16_t bga_id   = bga_read(VBE_DISPI_INDEX_ID);
    uint32_t lfb_phys = find_bga_lfb_phys();

    if ((bga_id & 0xFFF0U) == 0xB0C0U && lfb_phys != 0) {
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
        bga_write(VBE_DISPI_INDEX_XRES,   (uint16_t)width);
        bga_write(VBE_DISPI_INDEX_YRES,   (uint16_t)height);
        bga_write(VBE_DISPI_INDEX_BPP,    32);
        bga_write(VBE_DISPI_INDEX_VIRT_W, (uint16_t)width);
        bga_write(VBE_DISPI_INDEX_VIRT_H, (uint16_t)height);
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

        ULONG fb_bytes = width * height * 4U;
        ULONG pages    = (fb_bytes + PAGE_SIZE - 1U) >> PAGE_SHIFT;
        for (ULONG i = 0; i < pages; ++i) {
#ifdef __x86_64__
            NTSTATUS st = Mm64MapPage(VIDEO_FB_VA_BASE + ((uint64_t)i << PAGE_SHIFT),
                                      (uint64_t)lfb_phys + ((uint64_t)i << PAGE_SHIFT),
                                      0x03ULL);
#else
            NTSTATUS st = MmMapPage(VIDEO_FB_VA_BASE + (i << PAGE_SHIFT),
                                    lfb_phys + (i << PAGE_SHIFT),
                                    PTE_PRESENT | PTE_WRITABLE);
#endif
            if (!NT_SUCCESS(st)) return st;
        }

        g_BgaMappedPages           = pages;
        g_VideoMode.PhysBase       = lfb_phys;
        g_VideoMode.Framebuffer    = (uint32_t *)(uintptr_t)VIDEO_FB_VA_BASE;
        g_VideoMode.HardwareBacked = TRUE;
        g_VideoMode.Backend        = VideoBackendBga;

        PDRIVER_OBJECT drv = IoCreateDriver("bga_vbe.sys");
        if (drv) {
            PDEVICE_OBJECT dev = NULL;
            IoCreateDevice(drv, 0, "\\Device\\Video0", DO_DIRECT_IO, &dev);
        }
        return STATUS_SUCCESS;
    }

    return STATUS_UNSUCCESSFUL;
}

PVIDEO_MODE_INFO VideoGetModeInfo(void) {
    return &g_VideoMode;
}

PCSTR VideoGetFallbackReason(void) {
    return g_FallbackReason;
}

static ULONG g_VideoPresentCount = 0U;
#ifdef __x86_64__
static M74_DIRTY_QUEUE g_VideoDirtyQueue;
static M74_DIRTY_RECT  g_VideoDirtyRects[M74_DIRTY_DEFAULT_CAP];
static BOOLEAN         g_VideoDirtyInit = FALSE;
static ULONG           g_VideoBatchDepth = 0U;
#endif

static void video_present_rect_raw(LONG x, LONG y, LONG w, LONG h) {
    if (w <= 0 || h <= 0) return;
    g_VideoPresentCount++;
#ifdef __x86_64__
    if (g_VideoMode.Backend == VideoBackendVirtioGpu2d) {
        VirtioGpuPresentRect(x, y, w, h);
    } else if (g_VideoMode.Backend == VideoBackendUefiGop) {
        GopFbPresentRect(x, y, w, h);
    } else {
        (void)x; (void)y;
        __asm__ volatile("" ::: "memory");
    }
#else
    (void)x; (void)y; (void)w; (void)h;
#endif
}

void VideoBeginPresentBatch(void) {
#ifdef __x86_64__
    if (!g_VideoDirtyInit) {
        LONG bw = (g_VideoMode.Width > 0U) ? (LONG)g_VideoMode.Width : 1024;
        LONG bh = (g_VideoMode.Height > 0U) ? (LONG)g_VideoMode.Height : 768;
        g_VideoDirtyQueue.Rects           = g_VideoDirtyRects;
        g_VideoDirtyQueue.Capacity        = M74_DIRTY_DEFAULT_CAP;
        g_VideoDirtyQueue.Count           = 0U;
        g_VideoDirtyQueue.AllocBytes      = 0U;
        g_VideoDirtyQueue.BoundsW         = (int32_t)bw;
        g_VideoDirtyQueue.BoundsH         = (int32_t)bh;
        g_VideoDirtyQueue.SubmittedRects  = 0U;
        g_VideoDirtyQueue.CoalescedMerges = 0U;
        g_VideoDirtyQueue.FlushedRects    = 0U;
        g_VideoDirtyQueue.FlushCalls      = 0U;
        g_VideoDirtyInit = TRUE;
    } else if (g_VideoMode.Width > 0U && g_VideoMode.Height > 0U) {
        M74DirtyQueueSetBounds(&g_VideoDirtyQueue, (int32_t)g_VideoMode.Width, (int32_t)g_VideoMode.Height);
    }
    if (g_VideoDirtyInit) {
        g_VideoBatchDepth++;
    }
#endif
}

ULONG VideoEndPresentBatch(void) {
#ifdef __x86_64__
    if (g_VideoBatchDepth == 0U || !g_VideoDirtyInit) return 0U;
    g_VideoBatchDepth--;
    if (g_VideoBatchDepth == 0U) {
        return (ULONG)M74DirtyQueueFlush(&g_VideoDirtyQueue, video_present_rect_raw);
    }
#endif
    return 0U;
}

ULONG VideoGetPresentCount(void) {
    return g_VideoPresentCount;
}

void VideoGetPresentStats(ULONG *out_submitted, ULONG *out_flushed, ULONG *out_coalesced) {
#ifdef __x86_64__
    M74_DIRTY_STATS st;
    M74DirtyQueueGetStats(g_VideoDirtyInit ? &g_VideoDirtyQueue : NULL, &st);
    if (out_submitted) *out_submitted = st.SubmittedRects;
    if (out_flushed)   *out_flushed   = st.FlushedRects;
    if (out_coalesced) *out_coalesced = st.CoalescedMerges;
#else
    if (out_submitted) *out_submitted = g_VideoPresentCount;
    if (out_flushed)   *out_flushed   = g_VideoPresentCount;
    if (out_coalesced) *out_coalesced = 0U;
#endif
}

void VideoPresentRect(LONG x, LONG y, LONG w, LONG h) {
#ifdef __x86_64__
    if (g_VideoBatchDepth > 0U && g_VideoDirtyInit) {
        (void)M74DirtyQueueAddRect(&g_VideoDirtyQueue, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
        return;
    }
#endif
    video_present_rect_raw(x, y, w, h);
}

void VideoPresentFull(void) {
    video_present_rect_raw(0, 0, (LONG)g_VideoMode.Width, (LONG)g_VideoMode.Height);
}

static BOOLEAN video_mode_supported(ULONG width, ULONG height) {
    return (width == 800U  && height == 600U) ||
           (width == 1024U && height == 768U) ||
           (width == 1280U && height == 720U);
}

NTSTATUS VideoSetMode(ULONG width, ULONG height) {
    if (!video_mode_supported(width, height)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!g_VideoMode.HardwareBacked) {
        g_VideoMode.Width      = width;
        g_VideoMode.Height     = height;
        g_VideoMode.PitchBytes = width * 4U;
        Ps2SetScreenBounds(width, height);
        return STATUS_SUCCESS;
    }
    if (g_VideoMode.Width == width && g_VideoMode.Height == height) {
        return STATUS_SUCCESS;
    }
#ifdef __x86_64__
    if (g_VideoMode.Backend == VideoBackendUefiGop) {
        return STATUS_NOT_IMPLEMENTED;
    }
    if (g_VideoMode.Backend == VideoBackendVirtioGpu2d) {
        NTSTATUS vst = VirtioGpuSetMode(width, height, &g_VideoMode);
        if (NT_SUCCESS(vst)) {
            Ps2SetScreenBounds(width, height);
        }
        return vst;
    }
#endif
    if (g_VideoMode.Backend == VideoBackendBga && g_VideoMode.PhysBase != 0U) {
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
        bga_write(VBE_DISPI_INDEX_XRES,   (uint16_t)width);
        bga_write(VBE_DISPI_INDEX_YRES,   (uint16_t)height);
        bga_write(VBE_DISPI_INDEX_BPP,    32);
        bga_write(VBE_DISPI_INDEX_VIRT_W, (uint16_t)width);
        bga_write(VBE_DISPI_INDEX_VIRT_H, (uint16_t)height);
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

        ULONG fb_bytes = width * height * 4U;
        ULONG pages    = (fb_bytes + PAGE_SIZE - 1U) >> PAGE_SHIFT;
        for (ULONG i = g_BgaMappedPages; i < pages; ++i) {
#ifdef __x86_64__
            NTSTATUS st = Mm64MapPage(VIDEO_FB_VA_BASE + ((uint64_t)i << PAGE_SHIFT),
                                      (uint64_t)g_VideoMode.PhysBase + ((uint64_t)i << PAGE_SHIFT),
                                      0x03ULL);
#else
            NTSTATUS st = MmMapPage(VIDEO_FB_VA_BASE + (i << PAGE_SHIFT),
                                    (uint32_t)g_VideoMode.PhysBase + (i << PAGE_SHIFT),
                                    PTE_PRESENT | PTE_WRITABLE);
#endif
            if (!NT_SUCCESS(st)) return st;
        }
        if (pages > g_BgaMappedPages) g_BgaMappedPages = pages;
        g_VideoMode.Width      = width;
        g_VideoMode.Height     = height;
        g_VideoMode.PitchBytes = width * 4U;
        Ps2SetScreenBounds(width, height);
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}
