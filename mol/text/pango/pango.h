#pragma once

#include <mol/text/text.h>

#include <std/mem/obj_pool.h>

#if __has_include(<pango/pangoft2.h>) && __has_include(<ft2build.h>)
#define CX_PANGO_COMPILED_IN 1
#else
#define CX_PANGO_COMPILED_IN 0
#endif

namespace cx {
#if CX_PANGO_COMPILED_IN
    // Native shaping backend: Pango itemize + shape over a FreeType-backed font
    // map (pangoft2), rasterization through FreeType with the same A8 mask
    // contract as SdlTtfBackend. This is the M3 "native text" path; it is
    // deterministic for the same committed font bytes and never opens a window.
    class PangoTextBackend final: public TextBackend {
    public:
        // `pool` owns the backend's caches and its FreeType/Pango objects: the
        // backend lives in the arena like every other cxmol object. The default
        // form makes a pool of its own so a test can keep one on the stack.
        PangoTextBackend() noexcept;
        explicit PangoTextBackend(stl::ObjPool* pool) noexcept;
        ~PangoTextBackend() noexcept override;

        PangoTextBackend(const PangoTextBackend&) = delete;
        PangoTextBackend& operator=(const PangoTextBackend&) = delete;

        bool valid() const noexcept;
        bool available() const noexcept;

        bool match(stl::StringView family) const noexcept override;

        ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;

        bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        TextMetrics metrics(TextStyle style) const noexcept override;

        // Per-instance shaping/metrics cache diagnostics. The cache is bounded
        // and preallocated: `capacity` entries of fixed size, LRU eviction,
        // nothing is allocated on a hit. `allocations` counts the Pango/GLib
        // objects this backend created (font descriptions, font metrics, items,
        // glyph strings, layouts); a fully warm cache never grows it.
        struct CacheStats {
            u64 hits;
            u64 misses;
            u64 evictions;
            u64 allocations;
            u32 entries;
            u32 capacity;
            u64 bytes; // fixed preallocated footprint of shape + metrics cache

            u64 metricsHits;
            u64 metricsMisses;
            u64 metricsEvictions;
            u32 metricsEntries;
            u32 metricsCapacity;
        };

        // Deterministic snapshot; never allocates.
        CacheStats cacheStats() const noexcept;

        // What rasterize() asked the face for, accumulated per instance. The two
        // load counters are the shaped-ink gate: a run that carries shaped glyph
        // ids must be loaded by id, a run without them by code point, and never
        // the other way round. `failedLoads` counts glyphs the face refused (an
        // id that does not exist, an empty glyph); rasterize skips those instead
        // of falling back, so a broken id can never paint the wrong outline.
        struct InkStats {
            u64 glyphLoads;
            u64 codepointLoads;
            u64 failedLoads;
        };

        InkStats inkStats() const noexcept;

        void resetInkStats() noexcept;

        // A8 raster cache diagnostics. The cache is a fixed table of
        // `capacity` entries over a fixed `arenaBytes` arena (cells of
        // glyphCellBytes, first fit), evicted least recently used first; every
        // array is a member, so neither a hit nor a miss allocates. A glyph
        // larger than the whole arena is not cached and is blitted straight
        // from FreeType. Key: (face identity, 26.6 pixel size, shaped glyph id
        // or code point).
        //
        // `hits` is a glyph served from the arena, `misses` a glyph that had to
        // be loaded, `rasterLoads` the FT_Load_Glyph calls actually made (a
        // glyph too large for the arena misses and rasterizes on every draw),
        // `evictions` the entries dropped to make room. `bytes` is the live
        // coverage sum, always <= arenaBytes; `entries` is always <= capacity.
        // A warm frame leaves `rasterLoads` unchanged.
        struct GlyphCacheStats {
            u64 hits;
            u64 misses;
            u64 evictions;
            u64 rasterLoads;
            u32 entries;
            u32 capacity;
            u32 bytes;      // live cached A8 coverage, bytes
            u32 arenaBytes; // fixed arena bound, bytes
        };

        // Deterministic snapshot; never allocates.
        GlyphCacheStats glyphCacheStats() const noexcept;

        // Zeroes the hit/miss/eviction/raster counters; entries stay warm.
        void resetGlyphCacheStats() noexcept;

        // Drops every cached raster but keeps the shape and metrics caches and
        // the counters. The layout restarts at cell zero, so a cleared cache
        // packs exactly like a freshly constructed one.
        void clearGlyphCache() noexcept;

        // Drops every cached shape and metric but keeps the counters. The next
        // call for each key is a cold miss that recomputes the uncached result.
        void clearCache() noexcept;

        // Zeroes the hit/miss/eviction/allocation counters; entries stay warm.
        void resetCacheStats() noexcept;

        static stl::StringView fontPath() noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        PangoTextBackend(OwnPool) noexcept;
        void init() noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
#endif
}
