#pragma once

#include <mol/text/text.h>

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
        PangoTextBackend() noexcept;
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

        // Drops every cached shape and metric but keeps the counters. The next
        // call for each key is a cold miss that recomputes the uncached result.
        void clearCache() noexcept;

        // Zeroes the hit/miss/eviction/allocation counters; entries stay warm.
        void resetCacheStats() noexcept;

        static stl::StringView fontPath() noexcept;

    private:
        struct Impl;
        Impl* impl_;
    };
#endif
}
