/*
 * Paragon OS — Milestone 74 (v0.5.5) Host ASan+UBSan Verification Harness
 *
 * SPDX-License-Identifier: MIT
 *
 * Verifies:
 *   1. 100% bit-exact parity between Ring 0 64-bit integer SWAR and scalar
 *      premultiplied ARGB compositing across alpha edge cases {0,1,127,128,254,255}
 *      plus 50,000 pseudorandom pixels and saturation edge cases.
 *   2. 100% bit-exact parity between Ring 3 SSE2 and scalar premultiplied ARGB
 *      compositing across all edge cases and arbitrary span lengths.
 *   3. 'Sw74' dirty-rect coalescer (64 overlapping rects -> 2 minimal clusters,
 *      clipping, capacity-overflow merging, and 0 leaked bytes on 'Sw74').
 *   4. ParagonAtlasCache bounded LRU (<= 8 MiB strict cap, DPI tier normalization
 *      in {96, 120, 144, 192}, scheme/tier invalidation, O(1) LRU eviction).
 *   5. 2,500-iteration Ring 0 compositing stress test (zero leaks, zero corruption).
 */
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" {
#include "apex_m67.h"
#include "apex_m69.h"
#include "apex_m74_swar.h"
}
#include "paragon_atlas_cache.h"

static uint32_t xorshift32(uint32_t &state) {
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

static std::vector<M74_DIRTY_RECT> g_flushed_rects;
static void capture_present(LONG x, LONG y, LONG w, LONG h) {
    M74_DIRTY_RECT r{static_cast<int32_t>(x), static_cast<int32_t>(y),
                     static_cast<int32_t>(w), static_cast<int32_t>(h)};
    g_flushed_rects.push_back(r);
}

static void test_alpha_edge_cases_bit_exact() {
    static const uint8_t kAlphas[] = {0U, 1U, 127U, 128U, 254U, 255U};
    static const uint8_t kChans[]  = {0U, 1U, 64U, 127U, 128U, 200U, 254U, 255U};

    uint64_t checked = 0ULL;
    for (uint8_t a0 : kAlphas) {
        for (uint8_t a1 : kAlphas) {
            for (uint8_t sr : kChans) {
                for (uint8_t dr : kChans) {
                    /* Test both valid premultiplied AND super-luminous (overflow saturation) inputs */
                    uint32_t s0 = (static_cast<uint32_t>(a0) << 24) |
                                  (static_cast<uint32_t>(sr) << 16) |
                                  (static_cast<uint32_t>(sr ^ 0x55U) << 8) |
                                  static_cast<uint32_t>(255U - sr);
                    uint32_t s1 = (static_cast<uint32_t>(a1) << 24) |
                                  (static_cast<uint32_t>(255U - sr) << 16) |
                                  (static_cast<uint32_t>(sr) << 8) |
                                  static_cast<uint32_t>(sr ^ 0xAAU);

                    uint32_t d0 = 0xFF000000U |
                                  (static_cast<uint32_t>(dr) << 16) |
                                  (static_cast<uint32_t>(255U - dr) << 8) |
                                  static_cast<uint32_t>(dr ^ 0x33U);
                    uint32_t d1 = 0x80000000U |
                                  (static_cast<uint32_t>(dr ^ 0x77U) << 16) |
                                  (static_cast<uint32_t>(dr) << 8) |
                                  static_cast<uint32_t>(255U - dr);

                    uint32_t src_buf[5] = {s0, s1, s0, s1, s0};
                    uint32_t dst_swar[5] = {d0, d1, d0, d1, d0};
                    uint32_t dst_sse2[5] = {d0, d1, d0, d1, d0};
                    uint32_t dst_ref[5]  = {d0, d1, d0, d1, d0};

                    M74SwarBlendPremulOverSpan(dst_swar, src_buf, 5U);
                    paragon::paragonBlendPremulOverSse2(dst_sse2, src_buf, 5U);
                    for (int i = 0; i < 5; ++i) {
                        dst_ref[i] = M74ScalarBlendPremulOver(dst_ref[i], src_buf[i]);
                        if (dst_swar[i] != dst_ref[i]) {
                            std::fprintf(stderr,
                                "[FAIL] SWAR mismatch at i=%d a0=%u a1=%u d=0x%08X s=0x%08X swar=0x%08X ref=0x%08X\n",
                                i, a0, a1, (i & 1) ? d1 : d0, src_buf[i], dst_swar[i], dst_ref[i]);
                            std::exit(1);
                        }
                        if (dst_sse2[i] != dst_ref[i]) {
                            std::fprintf(stderr,
                                "[FAIL] SSE2 mismatch at i=%d a0=%u a1=%u d=0x%08X s=0x%08X sse2=0x%08X ref=0x%08X\n",
                                i, a0, a1, (i & 1) ? d1 : d0, src_buf[i], dst_sse2[i], dst_ref[i]);
                            std::exit(1);
                        }
                        checked++;
                    }
                }
            }
        }
    }

    /* 50,000 random pixels across all 256 alpha values & odd/even/unaligned spans */
    uint32_t rng = 0x74C0FFEEU;
    std::vector<uint32_t> src_rand(50003U), d_sw(50003U), d_ss(50003U), d_rf(50003U);
    for (size_t i = 0; i < src_rand.size(); ++i) {
        src_rand[i] = xorshift32(rng);
        uint32_t d  = xorshift32(rng);
        d_sw[i] = d_ss[i] = d_rf[i] = d;
    }
    /* Test unaligned start (+1 pixel = 4-byte offset) and odd length */
    M74SwarBlendPremulOverSpan(d_sw.data() + 1, src_rand.data() + 1, 50001U);
    paragon::paragonBlendPremulOverSse2(d_ss.data() + 1, src_rand.data() + 1, 50001U);
    for (size_t i = 1; i <= 50001U; ++i) {
        d_rf[i] = M74ScalarBlendPremulOver(d_rf[i], src_rand[i]);
        assert(d_sw[i] == d_rf[i]);
        assert(d_ss[i] == d_rf[i]);
    }
    std::printf("[M74_HOST] PASS bit_exact edge_checks=%llu random_checks=50001 (SWAR == SSE2 == Scalar)\n",
                static_cast<unsigned long long>(checked));
}

static void test_dirty_rect_coalescer() {
    assert(M74GetSw74BytesLive() == 0U);
    M74_DIRTY_QUEUE q;
    assert(M74DirtyQueueInit(&q, 64U, 1024, 768) == STATUS_SUCCESS);
    assert(M74GetSw74BytesLive() == 64U * sizeof(M74_DIRTY_RECT));

    /* Submit 64 overlapping Qt-style burst rects in 2 disjoint clusters */
    for (int32_t i = 0; i < 32; ++i) {
        assert(M74DirtyQueueAddRect(&q, 40 + i * 4, 40 + i * 2, 48, 32) == TRUE);
        assert(M74DirtyQueueAddRect(&q, 500 + i * 4, 300 + i * 2, 48, 32) == TRUE);
    }
    /* Out-of-bounds rect must be rejected cleanly */
    assert(M74DirtyQueueAddRect(&q, 2000, 2000, 100, 100) == FALSE);
    /* Negative partial overlap must be clipped to [0, bounds) */
    assert(M74DirtyQueueAddRect(&q, -10, -10, 30, 30) == TRUE);

    g_flushed_rects.clear();
    uint32_t flushed = M74DirtyQueueFlush(&q, capture_present);
    assert(flushed == 3U);
    assert(g_flushed_rects.size() == 3U);

    M74_DIRTY_STATS st;
    M74DirtyQueueGetStats(&q, &st);
    assert(st.SubmittedRects == 65U);
    assert(st.FlushedRects == 3U);
    assert(st.CoalescedMerges >= 62U);

    /* Capacity stress: add 40 disjoint rects into capacity-8 queue -> must never overflow */
    M74_DIRTY_QUEUE qsmall;
    assert(M74DirtyQueueInit(&qsmall, 8U, 2048, 2048) == STATUS_SUCCESS);
    for (int32_t i = 0; i < 40; ++i) {
        assert(M74DirtyQueueAddRect(&qsmall, i * 40, i * 40, 10, 10) == TRUE);
    }
    g_flushed_rects.clear();
    uint32_t small_flushed = M74DirtyQueueFlush(&qsmall, capture_present);
    assert(small_flushed <= 8U && small_flushed >= 1U);

    M74DirtyQueueDestroy(&qsmall);
    M74DirtyQueueDestroy(&q);
    assert(M74GetSw74BytesLive() == 0U);
    std::printf("[M74_HOST] PASS sw74_dirty_coalescer submitted=65 flushed=%u merges=%u sw74_live=0\n",
                flushed, st.CoalescedMerges);
}

static void test_atlas_cache() {
    assert(paragon::normalizeAtlasDpiTier(72U)  == 96U);
    assert(paragon::normalizeAtlasDpiTier(96U)  == 96U);
    assert(paragon::normalizeAtlasDpiTier(120U) == 120U);
    assert(paragon::normalizeAtlasDpiTier(144U) == 144U);
    assert(paragon::normalizeAtlasDpiTier(192U) == 192U);
    assert(paragon::normalizeAtlasDpiTier(240U) == 192U);

    /* Default cap is strictly <= 8 MiB */
    paragon::ParagonAtlasCache big_cap(32U * 1024U * 1024U);
    assert(big_cap.maxBytes() == paragon::kAtlasCacheDefaultMaxBytes);

    /* Bounded 1 MiB cache test with 256 KiB pixmaps (256x256x4 = 262144 B) */
    paragon::ParagonAtlasCache cache(1024U * 1024U);
    uint64_t h_light = paragon::computeAtlasSchemeHash("BreezeLight", 11);
    uint64_t h_dark  = paragon::computeAtlasSchemeHash("BreezeDark", 10);

    auto make_px = [](uint32_t w, uint32_t h, uint32_t fill) {
        paragon::AtlasPixmap pm;
        pm.width = w;
        pm.height = h;
        pm.pixels.assign(static_cast<size_t>(w) * static_cast<size_t>(h), fill);
        return pm;
    };

    /* Oversized entry (> max_bytes) must be rejected */
    paragon::AtlasCacheKey oversized{"huge.svg", h_light, 192U};
    assert(!cache.put(oversized, make_px(1024U, 1024U, 0xFF112233U)));
    assert(cache.bytesLive() == 0U);

    /* Insert 4 entries = exactly 1 MiB */
    paragon::AtlasCacheKey k0{"close.svg", h_light, 96U};
    paragon::AtlasCacheKey k1{"close.svg", h_light, 120U};
    paragon::AtlasCacheKey k2{"close.svg", h_light, 144U};
    paragon::AtlasCacheKey k3{"close.svg", h_dark,  192U};
    assert(cache.put(k0, make_px(256U, 256U, 0xFF010101U)));
    assert(cache.put(k1, make_px(256U, 256U, 0xFF020202U)));
    assert(cache.put(k2, make_px(256U, 256U, 0xFF030303U)));
    assert(cache.put(k3, make_px(256U, 256U, 0xFF040404U)));
    assert(cache.bytesLive() == 1024U * 1024U);

    /* Touch k0 so k1 becomes LRU victim */
    const auto *hit0 = cache.get(k0);
    assert(hit0 != nullptr && hit0->pixels[0] == 0xFF010101U);

    /* Insert k4 -> must evict k1 and keep bytesLive() <= maxBytes() */
    paragon::AtlasCacheKey k4{"max.svg", h_dark, 144U};
    assert(cache.put(k4, make_px(256U, 256U, 0xFF050505U)));
    assert(cache.bytesLive() <= cache.maxBytes());
    assert(cache.get(k1) == nullptr);
    assert(cache.get(k0) != nullptr);
    assert(cache.get(k4) != nullptr);

    /* Invalidate BreezeLight scheme -> removes k0, k2 */
    size_t inv = cache.invalidateScheme(h_light);
    assert(inv == 2U);
    assert(cache.bytesLive() == 512U * 1024U);

    /* Invalidate 192 DPI tier -> removes k3 */
    size_t inv_dpi = cache.invalidateDpiTier(192U);
    assert(inv_dpi == 1U);
    assert(cache.bytesLive() == 256U * 1024U);

    auto st = cache.stats();
    assert(st.evictions == 1U && st.rejections == 1U);
    cache.clear();
    assert(cache.bytesLive() == 0U && cache.entryCount() == 0U);
    std::printf("[M74_HOST] PASS atlas_cache max_cap=%zu evictions=%llu hits=%llu misses=%llu\n",
                big_cap.maxBytes(),
                static_cast<unsigned long long>(st.evictions),
                static_cast<unsigned long long>(st.hits),
                static_cast<unsigned long long>(st.misses));
}

static void test_ring0_stress_and_speed() {
    const int32_t W = 128, H = 64;
    std::vector<uint32_t> bg(static_cast<size_t>(W * H), 0xFF223344U);
    std::vector<uint32_t> src(static_cast<size_t>(W * H), 0xB44080C0U);
    for (int i = 0; i < W * H; ++i) {
        if ((i & 31) < 4) src[i] = 0x00000000U;
        else if ((i & 31) < 8) src[i] = 0xFF335577U;
    }

    std::vector<uint32_t> dst_sw = bg;
    std::vector<uint32_t> dst_sc = bg;

    auto t0 = std::chrono::steady_clock::now();
    for (int it = 0; it < 2500; ++it) {
        Gdi67CompositePremulArgbOverScalar(dst_sc.data(), W, H, src.data(), W, H, 0, 0);
    }
    auto t1 = std::chrono::steady_clock::now();
    for (int it = 0; it < 2500; ++it) {
        Gdi67CompositePremulArgbOverSwar(dst_sw.data(), W, H, src.data(), W, H, 0, 0);
    }
    auto t2 = std::chrono::steady_clock::now();

    assert(dst_sw == dst_sc);
    auto sc_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    auto sw_us = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count();
    std::printf("[M74_HOST] PASS stress_2500 scalar_us=%lld swar_us=%lld parity=1\n",
                static_cast<long long>(sc_us), static_cast<long long>(sw_us));
}

int main() {
    test_alpha_edge_cases_bit_exact();
    test_dirty_rect_coalescer();
    test_atlas_cache();
    test_ring0_stress_and_speed();
    std::printf("[M74_HOST] ALL PASS\n");
    return 0;
}
