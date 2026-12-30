/*
 * Paragon OS — Milestone 74 (v0.5.5) Ring 3 DPI-Tiered SVG/Pixmap Atlas Cache
 * & SSE2 Premultiplied ARGB Compositor.
 *
 * SPDX-License-Identifier: MIT
 *
 * Strictly Ring 3 user-mode library (never linked into Ring 0 kernel).
 */
#ifndef PARAGON_ATLAS_CACHE_H
#define PARAGON_ATLAS_CACHE_H

#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace paragon {

/* Strict per-process memory cap mandated by WO-M74: <= 8 MiB */
constexpr size_t kAtlasCacheDefaultMaxBytes = 8U * 1024U * 1024U;

/* Valid DPI tiers mandated by WO-M74 */
constexpr uint32_t kAtlasDpiTier96  = 96U;
constexpr uint32_t kAtlasDpiTier120 = 120U;
constexpr uint32_t kAtlasDpiTier144 = 144U;
constexpr uint32_t kAtlasDpiTier192 = 192U;

/* Snap an arbitrary DPI value to the nearest supported tier in {96, 120, 144, 192}. */
uint32_t normalizeAtlasDpiTier(uint32_t raw_dpi);

/* Deterministic FNV-1a 64-bit hash for color-scheme payloads / asset keys. */
uint64_t computeAtlasSchemeHash(const void *data, size_t len);

/*
 * Ring 3 SSE2 premultiplied ARGB over-blend span (with scalar fallback on non-SSE2).
 * 100% bit-exact parity with M74ScalarBlendPremulOver / M74SwarBlendPremulOverSpan.
 */
void paragonBlendPremulOverSse2(uint32_t *dst, const uint32_t *src, uint32_t count);

struct AtlasCacheKey {
    std::string asset_id;
    uint64_t    color_scheme_hash = 0ULL;
    uint32_t    dpi_tier          = kAtlasDpiTier96;

    bool operator==(const AtlasCacheKey &o) const {
        return dpi_tier == o.dpi_tier &&
               color_scheme_hash == o.color_scheme_hash &&
               asset_id == o.asset_id;
    }
};

struct AtlasCacheKeyHash {
    size_t operator()(const AtlasCacheKey &k) const;
};

struct AtlasPixmap {
    uint32_t              width  = 0U;
    uint32_t              height = 0U;
    uint32_t              dpi_tier = kAtlasDpiTier96;
    std::vector<uint32_t> pixels; /* Premultiplied 32-bpp ARGB */

    size_t byteSize() const { return pixels.size() * sizeof(uint32_t); }
};

struct AtlasCacheStats {
    size_t   bytes_live   = 0U;
    size_t   max_bytes    = kAtlasCacheDefaultMaxBytes;
    size_t   entry_count  = 0U;
    uint64_t hits         = 0ULL;
    uint64_t misses       = 0ULL;
    uint64_t evictions    = 0ULL;
    uint64_t rejections   = 0ULL;
};

/*
 * Bounded O(1) LRU SVG/pixmap atlas cache keyed by:
 *   (asset_id, color_scheme_hash, dpi_tier in {96, 120, 144, 192})
 * Enforces a hard <= max_bytes (default 8 MiB) per-process cap.
 */
class ParagonAtlasCache {
public:
    explicit ParagonAtlasCache(size_t max_bytes = kAtlasCacheDefaultMaxBytes);

    /* Insert or update an entry; returns false if the single pixmap exceeds max_bytes or is empty. */
    bool put(const AtlasCacheKey &key, AtlasPixmap pixmap);

    /* O(1) lookup; promotes entry to MRU head on hit. Returns nullptr on miss. */
    const AtlasPixmap *get(const AtlasCacheKey &key);

    /* Remove all entries matching a given color_scheme_hash (e.g., on live theme change). */
    size_t invalidateScheme(uint64_t color_scheme_hash);

    /* Remove all entries matching a given dpi_tier. */
    size_t invalidateDpiTier(uint32_t dpi_tier);

    /* Clear all cached entries and reset bytes_live to 0. */
    void clear();

    AtlasCacheStats stats() const;
    size_t          maxBytes() const { return max_bytes_; }
    size_t          bytesLive() const { return bytes_live_; }
    size_t          entryCount() const { return index_.size(); }

private:
    struct Node {
        AtlasCacheKey key;
        AtlasPixmap   pixmap;
        size_t        bytes = 0U;
    };

    void evictIfNeeded(size_t incoming_bytes);

    size_t max_bytes_;
    size_t bytes_live_ = 0U;
    uint64_t hits_       = 0ULL;
    uint64_t misses_     = 0ULL;
    uint64_t evictions_  = 0ULL;
    uint64_t rejections_ = 0ULL;

    std::list<Node> lru_;
    std::unordered_map<AtlasCacheKey, std::list<Node>::iterator, AtlasCacheKeyHash> index_;
};

} // namespace paragon

#endif /* PARAGON_ATLAS_CACHE_H */
