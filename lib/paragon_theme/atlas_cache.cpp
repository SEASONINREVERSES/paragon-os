/*
 * Paragon OS — Milestone 74 (v0.5.5) Ring 3 DPI-Tiered SVG/Pixmap Atlas Cache
 * & SSE2 Premultiplied ARGB Compositor.
 *
 * SPDX-License-Identifier: MIT
 */
#include "paragon_atlas_cache.h"

#include <algorithm>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define PARAGON_HAVE_SSE2 1
#else
#define PARAGON_HAVE_SSE2 0
#endif

namespace paragon {

uint32_t normalizeAtlasDpiTier(uint32_t raw_dpi) {
    if (raw_dpi <= 108U) return kAtlasDpiTier96;
    if (raw_dpi <= 132U) return kAtlasDpiTier120;
    if (raw_dpi <= 168U) return kAtlasDpiTier144;
    return kAtlasDpiTier192;
}

uint64_t computeAtlasSchemeHash(const void *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    const uint8_t *p = static_cast<const uint8_t *>(data);
    if (!p) return h;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

size_t AtlasCacheKeyHash::operator()(const AtlasCacheKey &k) const {
    uint64_t h = computeAtlasSchemeHash(k.asset_id.data(), k.asset_id.size());
    h ^= k.color_scheme_hash + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
    h ^= static_cast<uint64_t>(k.dpi_tier) + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
    return static_cast<size_t>(h);
}

static inline uint32_t blendPremulScalarRef(uint32_t dst, uint32_t src) {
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

void paragonBlendPremulOverSse2(uint32_t *dst, const uint32_t *src, uint32_t count) {
    if (!dst || !src || count == 0U) return;
    uint32_t i = 0U;

#if PARAGON_HAVE_SSE2
    const __m128i zero     = _mm_setzero_si128();
    const __m128i c_255    = _mm_set1_epi16(255);
    const __m128i c_128    = _mm_set1_epi16(128);
    const __m128i a_opaque = _mm_set1_epi32(static_cast<int>(0xFF000000U));

    /* Process 4 pixels per SSE2 iteration (2 pixels per 16-bit unpacked lane pair). */
    for (; i + 3U < count; i += 4U) {
        __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src + i));
        __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i *>(dst + i));

        /* Unpack 4 x ARGB8888 -> two 16-bit vectors [B0,G0,R0,A0, B1,G1,R1,A1] */
        __m128i s_lo = _mm_unpacklo_epi8(s, zero);
        __m128i s_hi = _mm_unpackhi_epi8(s, zero);
        __m128i d_lo = _mm_unpacklo_epi8(d, zero);
        __m128i d_hi = _mm_unpackhi_epi8(d, zero);

        /* Broadcast each pixel's alpha (lane 3 & lane 7) across its 4 channels */
        __m128i a_lo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s_lo, _MM_SHUFFLE(3, 3, 3, 3)),
                                           _MM_SHUFFLE(3, 3, 3, 3));
        __m128i a_hi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s_hi, _MM_SHUFFLE(3, 3, 3, 3)),
                                           _MM_SHUFFLE(3, 3, 3, 3));

        __m128i inv_lo = _mm_sub_epi16(c_255, a_lo);
        __m128i inv_hi = _mm_sub_epi16(c_255, a_hi);

        /* t = d * inv_a + 128; q = (t + (t >> 8)) >> 8 (exact unsigned 16-bit math) */
        __m128i t_lo = _mm_add_epi16(_mm_mullo_epi16(d_lo, inv_lo), c_128);
        __m128i t_hi = _mm_add_epi16(_mm_mullo_epi16(d_hi, inv_hi), c_128);

        __m128i q_lo = _mm_srli_epi16(_mm_add_epi16(t_lo, _mm_srli_epi16(t_lo, 8)), 8);
        __m128i q_hi = _mm_srli_epi16(_mm_add_epi16(t_hi, _mm_srli_epi16(t_hi, 8)), 8);

        /* Saturating add s + q -> packus_epi16 clamps [0..255] identically to scalar */
        __m128i sum_lo = _mm_add_epi16(s_lo, q_lo);
        __m128i sum_hi = _mm_add_epi16(s_hi, q_hi);
        __m128i blended = _mm_or_si128(_mm_packus_epi16(sum_lo, sum_hi), a_opaque);

        /* Preserve exact dst (including original dst alpha) where src alpha == 0 */
        __m128i sa_zero = _mm_cmpeq_epi32(_mm_and_si128(s, a_opaque), zero);
        __m128i out = _mm_or_si128(_mm_and_si128(sa_zero, d),
                                   _mm_andnot_si128(sa_zero, blended));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + i), out);
    }
#endif

    for (; i < count; ++i) {
        dst[i] = blendPremulScalarRef(dst[i], src[i]);
    }
}

ParagonAtlasCache::ParagonAtlasCache(size_t max_bytes)
    : max_bytes_(max_bytes == 0U ? kAtlasCacheDefaultMaxBytes :
                 (max_bytes > kAtlasCacheDefaultMaxBytes ? kAtlasCacheDefaultMaxBytes : max_bytes)) {}

void ParagonAtlasCache::evictIfNeeded(size_t incoming_bytes) {
    while (!lru_.empty() && (bytes_live_ + incoming_bytes > max_bytes_)) {
        const Node &victim = lru_.back();
        if (bytes_live_ >= victim.bytes) {
            bytes_live_ -= victim.bytes;
        } else {
            bytes_live_ = 0U;
        }
        index_.erase(victim.key);
        lru_.pop_back();
        evictions_++;
    }
}

bool ParagonAtlasCache::put(const AtlasCacheKey &raw_key, AtlasPixmap pixmap) {
    if (raw_key.asset_id.empty() || pixmap.width == 0U || pixmap.height == 0U) {
        rejections_++;
        return false;
    }
    const size_t expected_px = static_cast<size_t>(pixmap.width) * static_cast<size_t>(pixmap.height);
    if (pixmap.pixels.size() != expected_px) {
        rejections_++;
        return false;
    }

    const size_t entry_bytes = pixmap.byteSize();
    if (entry_bytes == 0U || entry_bytes > max_bytes_) {
        rejections_++;
        return false;
    }

    AtlasCacheKey key = raw_key;
    key.dpi_tier = normalizeAtlasDpiTier(raw_key.dpi_tier);
    pixmap.dpi_tier = key.dpi_tier;

    auto it = index_.find(key);
    if (it != index_.end()) {
        if (bytes_live_ >= it->second->bytes) {
            bytes_live_ -= it->second->bytes;
        } else {
            bytes_live_ = 0U;
        }
        lru_.erase(it->second);
        index_.erase(it);
    }

    evictIfNeeded(entry_bytes);
    if (bytes_live_ + entry_bytes > max_bytes_) {
        rejections_++;
        return false;
    }

    Node node;
    node.key    = key;
    node.pixmap = std::move(pixmap);
    node.bytes  = entry_bytes;

    lru_.push_front(std::move(node));
    index_[key] = lru_.begin();
    bytes_live_ += entry_bytes;
    return true;
}

const AtlasPixmap *ParagonAtlasCache::get(const AtlasCacheKey &raw_key) {
    AtlasCacheKey key = raw_key;
    key.dpi_tier = normalizeAtlasDpiTier(raw_key.dpi_tier);

    auto it = index_.find(key);
    if (it == index_.end()) {
        misses_++;
        return nullptr;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    hits_++;
    return &it->second->pixmap;
}

size_t ParagonAtlasCache::invalidateScheme(uint64_t color_scheme_hash) {
    size_t removed = 0U;
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        if (it->key.color_scheme_hash == color_scheme_hash) {
            if (bytes_live_ >= it->bytes) bytes_live_ -= it->bytes;
            else bytes_live_ = 0U;
            index_.erase(it->key);
            it = lru_.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    return removed;
}

size_t ParagonAtlasCache::invalidateDpiTier(uint32_t dpi_tier) {
    uint32_t norm = normalizeAtlasDpiTier(dpi_tier);
    size_t removed = 0U;
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        if (it->key.dpi_tier == norm) {
            if (bytes_live_ >= it->bytes) bytes_live_ -= it->bytes;
            else bytes_live_ = 0U;
            index_.erase(it->key);
            it = lru_.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    return removed;
}

void ParagonAtlasCache::clear() {
    lru_.clear();
    index_.clear();
    bytes_live_ = 0U;
}

AtlasCacheStats ParagonAtlasCache::stats() const {
    AtlasCacheStats s;
    s.bytes_live  = bytes_live_;
    s.max_bytes   = max_bytes_;
    s.entry_count = index_.size();
    s.hits        = hits_;
    s.misses      = misses_;
    s.evictions   = evictions_;
    s.rejections  = rejections_;
    return s;
}

} // namespace paragon
