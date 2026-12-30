/*
 * Paragon OS — Milestone 74 (v0.5.5) Ring 0 64-Bit Integer SWAR Compositor
 * & 'Sw74' Dirty-Rect Coalescer.
 *
 * SPDX-License-Identifier: MIT
 *
 * Strictly integer GPR arithmetic (zero FPU, MMX, SSE, or XMM instructions).
 * Bit-exact parity with M74ScalarBlendPremulOver across all 256 alpha values
 * and all 256^3 RGB combinations.
 */
#ifndef APEX_M74_SWAR_H
#define APEX_M74_SWAR_H

#include "apex_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pool tag 'Sw74' (little-endian: 'S','w','7','4') */
#define M74_POOL_TAG_SWAR          0x34377753U
#define M74_DIRTY_DEFAULT_CAP      64U
#define M74_DIRTY_MAX_CAP          256U

/* Safe unaligned 64-bit load/store (compiles to single mov on x86-64, UBSan-clean) */
static inline uint64_t M74LoadU64(const void *p) {
    uint64_t v = 0ULL;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}

static inline void M74StoreU64(void *p, uint64_t v) {
    __builtin_memcpy(p, &v, sizeof(v));
}

/*
 * Scalar reference premultiplied ARGB over-blend:
 *   dst_out = clamp255(src_c + ((dst_c * (255 - src_a) + 128) * 257) >> 16)
 * Identical to m69_blend_premul_over().
 */
static inline uint32_t M74ScalarBlendPremulOver(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFFU;
    if (sa == 0U) return dst;
    if (sa == 255U) return 0xFF000000U | (src & 0x00FFFFFFU);

    uint32_t inv_a = 255U - sa;
    uint32_t sr = (src >> 16) & 0xFFU;
    uint32_t sg = (src >> 8)  & 0xFFU;
    uint32_t sb =  src        & 0xFFU;

    uint32_t dr = (dst >> 16) & 0xFFU;
    uint32_t dg = (dst >> 8)  & 0xFFU;
    uint32_t db =  dst        & 0xFFU;

    uint32_t tr = dr * inv_a + 128U;
    uint32_t tg = dg * inv_a + 128U;
    uint32_t tb = db * inv_a + 128U;

    uint32_t rr = sr + ((tr + (tr >> 8)) >> 8);
    uint32_t rg = sg + ((tg + (tg >> 8)) >> 8);
    uint32_t rb = sb + ((tb + (tb >> 8)) >> 8);

    if (rr > 255U) rr = 255U;
    if (rg > 255U) rg = 255U;
    if (rb > 255U) rb = 255U;
    return 0xFF000000U | (rr << 16) | (rg << 8) | rb;
}

/*
 * Single-pixel 64-bit integer SWAR premultiplied ARGB over-blend.
 * Packs B (bits 0..7), R (bits 16..23), G (bits 32..39) into three 16-bit lanes.
 * Max lane value during multiply-add: 255*255 + 128 = 65153 < 65536 (zero cross-lane carry).
 * Branchless saturation via bit-8 overflow mask.
 */
static inline uint32_t M74SwarBlendPremulOver1(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFFU;
    if (sa == 0U) return dst;
    if (sa == 255U) return 0xFF000000U | (src & 0x00FFFFFFU);

    uint64_t inv = (uint64_t)(255U - sa);
    uint64_t d_rbg = ((uint64_t)(dst & 0x00FF00FFU)) |
                     (((uint64_t)(dst & 0x0000FF00U)) << 24);
    uint64_t s_rbg = ((uint64_t)(src & 0x00FF00FFU)) |
                     (((uint64_t)(src & 0x0000FF00U)) << 24);

    uint64_t t = d_rbg * inv + 0x0000008000800080ULL;
    uint64_t q = ((t + ((t >> 8) & 0x000000FF00FF00FFULL)) >> 8) & 0x000000FF00FF00FFULL;

    uint64_t sum = s_rbg + q;
    uint64_t ov  = (sum & 0x0000010001000100ULL);
    ov = ov - (ov >> 8);
    uint64_t sat = (sum | ov) & 0x000000FF00FF00FFULL;

    return 0xFF000000U |
           (uint32_t)(sat & 0x00FF00FFULL) |
           (uint32_t)((sat >> 24) & 0x0000FF00ULL);
}

/*
 * 2-pixel-at-a-time 64-bit integer SWAR premultiplied ARGB over-blend span.
 * - Fast-skips fully transparent pairs (a0 == 0 && a1 == 0) with zero dst reads.
 * - Fast-stores fully opaque pairs (a0 == 255 && a1 == 255) in one 64-bit store.
 * - Blends equal-alpha pairs (a0 == a1) in parallel across 4 RB lanes + 2 G lanes.
 * - Blends mixed-alpha pairs using 64-bit SWAR per pixel packed into one 64-bit store.
 */
static inline void M74SwarBlendPremulOverSpan(uint32_t *dst, const uint32_t *src, uint32_t count) {
    uint32_t i = 0U;
    for (; i + 1U < count; i += 2U) {
        uint64_t s64 = M74LoadU64(src + i);
        uint64_t a_mask = s64 & 0xFF000000FF000000ULL;
        if (a_mask == 0ULL) {
            continue;
        }
        if (a_mask == 0xFF000000FF000000ULL) {
            M74StoreU64(dst + i, s64 | 0xFF000000FF000000ULL);
            continue;
        }

        uint32_t sa0 = (uint32_t)((s64 >> 24) & 0xFFULL);
        uint32_t sa1 = (uint32_t)((s64 >> 56) & 0xFFULL);
        uint64_t d64 = M74LoadU64(dst + i);

        if (sa0 == sa1) {
            uint64_t inv = (uint64_t)(255U - sa0);

            /* 4 x 16-bit RB lanes across both pixels simultaneously */
            uint64_t d_rb   = d64 & 0x00FF00FF00FF00FFULL;
            uint64_t t_rb   = d_rb * inv + 0x0080008000800080ULL;
            uint64_t q_rb   = ((t_rb + ((t_rb >> 8) & 0x00FF00FF00FF00FFULL)) >> 8) & 0x00FF00FF00FF00FFULL;
            uint64_t sum_rb = (s64 & 0x00FF00FF00FF00FFULL) + q_rb;
            uint64_t ov_rb  = sum_rb & 0x0100010001000100ULL;
            ov_rb = ov_rb - (ov_rb >> 8);
            uint64_t out_rb = (sum_rb | ov_rb) & 0x00FF00FF00FF00FFULL;

            /* 2 x 16-bit G lanes across both pixels simultaneously */
            uint64_t d_g    = (d64 >> 8) & 0x000000FF000000FFULL;
            uint64_t t_g    = d_g * inv + 0x0000008000000080ULL;
            uint64_t q_g    = ((t_g + ((t_g >> 8) & 0x000000FF000000FFULL)) >> 8) & 0x000000FF000000FFULL;
            uint64_t sum_g  = ((s64 >> 8) & 0x000000FF000000FFULL) + q_g;
            uint64_t ov_g   = sum_g & 0x0000010000000100ULL;
            ov_g = ov_g - (ov_g >> 8);
            uint64_t out_g  = ((sum_g | ov_g) & 0x000000FF000000FFULL) << 8;

            M74StoreU64(dst + i, 0xFF000000FF000000ULL | out_rb | out_g);
        } else {
            uint32_t p0 = M74SwarBlendPremulOver1((uint32_t)d64, (uint32_t)s64);
            uint32_t p1 = M74SwarBlendPremulOver1((uint32_t)(d64 >> 32), (uint32_t)(s64 >> 32));
            M74StoreU64(dst + i, (uint64_t)p0 | ((uint64_t)p1 << 32));
        }
    }
    if (i < count) {
        dst[i] = M74SwarBlendPremulOver1(dst[i], src[i]);
    }
}

/* 2-pixel-at-a-time 64-bit integer opaque span copy */
static inline void M74SwarCopyOpaqueSpan(uint32_t *dst, const uint32_t *src, uint32_t count) {
    uint32_t i = 0U;
    for (; i + 1U < count; i += 2U) {
        M74StoreU64(dst + i, M74LoadU64(src + i));
    }
    if (i < count) {
        dst[i] = src[i];
    }
}

/* ============================================================================
 * 'Sw74' Dirty-Rect Coalescing Queue
 * ============================================================================ */
typedef struct _M74_DIRTY_RECT {
    int32_t X;
    int32_t Y;
    int32_t W;
    int32_t H;
} M74_DIRTY_RECT;

typedef struct _M74_DIRTY_STATS {
    uint32_t SubmittedRects;
    uint32_t CoalescedMerges;
    uint32_t FlushedRects;
    uint32_t FlushCalls;
    uint32_t ActiveRects;
    uint32_t Sw74BytesLive;
} M74_DIRTY_STATS;

typedef struct _M74_DIRTY_QUEUE {
    M74_DIRTY_RECT *Rects;     /* Allocated with M74_POOL_TAG_SWAR ('Sw74') */
    uint32_t        Capacity;
    uint32_t        Count;
    uint32_t        AllocBytes;
    int32_t         BoundsW;
    int32_t         BoundsH;
    uint32_t        SubmittedRects;
    uint32_t        CoalescedMerges;
    uint32_t        FlushedRects;
    uint32_t        FlushCalls;
} M74_DIRTY_QUEUE;

typedef void (*M74_PRESENT_RECT_FN)(LONG x, LONG y, LONG w, LONG h);

NTSTATUS M74DirtyQueueInit(M74_DIRTY_QUEUE *q, uint32_t capacity, int32_t bounds_w, int32_t bounds_h);
void     M74DirtyQueueDestroy(M74_DIRTY_QUEUE *q);
void     M74DirtyQueueReset(M74_DIRTY_QUEUE *q);
void     M74DirtyQueueSetBounds(M74_DIRTY_QUEUE *q, int32_t bounds_w, int32_t bounds_h);
BOOLEAN  M74DirtyQueueAddRect(M74_DIRTY_QUEUE *q, int32_t x, int32_t y, int32_t w, int32_t h);
uint32_t M74DirtyQueueFlush(M74_DIRTY_QUEUE *q, M74_PRESENT_RECT_FN present_fn);
void     M74DirtyQueueGetStats(const M74_DIRTY_QUEUE *q, M74_DIRTY_STATS *out_stats);
uint32_t M74GetSw74BytesLive(void);

/* 2D Premultiplied ARGB DIB/Layered surface blitters (SWAR vs scalar reference) */
void Gdi67CompositePremulArgbOverSwar(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                      const uint32_t *src, int32_t src_w, int32_t src_h,
                                      int32_t dst_x, int32_t dst_y);
void Gdi67CompositePremulArgbOverScalar(uint32_t *dst, int32_t dst_w, int32_t dst_h,
                                        const uint32_t *src, int32_t src_w, int32_t src_h,
                                        int32_t dst_x, int32_t dst_y);

#ifdef __cplusplus
}
#endif

#endif /* APEX_M74_SWAR_H */
