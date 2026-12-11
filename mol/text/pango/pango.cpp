#include <mol/text/pango/pango.h>

#include <stdlib.h>

#if CX_PANGO_COMPILED_IN
#include <pango/pangofc-font.h>
#include <pango/pangoft2.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H

#include <cstring>
#include <new>

namespace cx {
    namespace {
        constexpr i32 maxPathBytes = 1024;

        // Shape/metrics cache sizing. Every entry is a fixed struct, so the
        // footprint is a compile-time constant and the hit path allocates
        // nothing. The key holds the exact UTF-8 bytes (up to shapeKeyBytes),
        // so matching is exact and a hash collision can never serve a wrong
        // shape; text longer than the key is not shape-cached. M5c raised the
        // key from 128 to 512 bytes so longer RTL/CJK lines stay cached and
        // halved the entry count to keep the fixed footprint bounded.
        constexpr u32 shapeCacheCapacity = 64;
        constexpr size_t shapeKeyBytes = 512;
        constexpr u32 shapeGlyphSlots = 512;
        constexpr u32 metricsCacheCapacity = 8;

        // A8 raster cache sizing. The table bounds the number of glyphs, the
        // arena bounds the coverage bytes; both are fixed arrays, so nothing on
        // the raster path allocates. Coverage is packed in cells of
        // glyphCellBytes: a glyph takes as many *contiguous* cells as its
        // bitmap needs (first fit from cell zero), so waste is under one cell
        // per glyph and a glyph of any size up to the whole arena is cacheable.
        constexpr u32 glyphCacheCapacity = 256;
        constexpr u32 glyphCellBytes = 1024;
        constexpr u32 glyphArenaBytes = 256u * 1024u;
        constexpr u32 glyphCellCount = glyphArenaBytes / glyphCellBytes;
        // Two table slots per entry keeps the linear probe short at full load.
        constexpr u32 glyphTableSlots = glyphCacheCapacity * 2;

        static_assert(glyphCellCount % 64u == 0u, "the cell bitmap is an array of u64 words");

        // A cached key is at most shapeKeyBytes bytes, so it can never carry
        // more glyphs than that; the fixed slots hold any cacheable run whole.
        static_assert(shapeGlyphSlots >= shapeKeyBytes);

        // __FILE__ is the path the build passed to the compiler: the face lives
        // next to the SDL_ttf backend, so the same asset is used by both and works
        // from a checkout or a linked worktree. Built once per backend into its
        // own storage: the same bytes, but no file-static memo shared by every
        // instance.
        stl::StringView buildFontPath(u8* buffer, size_t& length) noexcept {
            const char* overridePath = getenv("CX_FONT_PATH");

            length = 0;

            if (overridePath != nullptr && overridePath[0] != '\0') {
                size_t i = 0;

                while (overridePath[i] != '\0' && i + 1 < static_cast<size_t>(maxPathBytes)) {
                    buffer[i] = static_cast<u8>(overridePath[i]);
                    ++i;
                }

                length = i;

                return stl::StringView(buffer, length);
            }

            {
                const char* source = __FILE__;
                size_t end = 0;

                while (source[end] != '\0') {
                    ++end;
                }

                size_t cut = end;

                while (cut > 0 && source[cut - 1] != '/') {
                    --cut;
                }

                static const char suffix[] = "../sdl_ttf/DejaVuSans.ttf";
                constexpr size_t suffixLength = sizeof(suffix) - 1;

                if (cut + suffixLength < static_cast<size_t>(maxPathBytes)) {
                    for (size_t i = 0; i < cut; ++i) {
                        buffer[i] = static_cast<u8>(source[i]);
                    }
                    for (size_t i = 0; i < suffixLength; ++i) {
                        buffer[cut + i] = static_cast<u8>(suffix[i]);
                    }

                    length = cut + suffixLength;
                }
            }

            return stl::StringView(buffer, length);
        }

        u32 decodeUtf8(stl::StringView text, size_t offset) noexcept {
            if (offset >= text.length()) {
                return 0;
            }

            const u8* bytes = reinterpret_cast<const u8*>(text.data());
            const u8 first = bytes[offset];

            if (first < 0x80u) {
                return first;
            }

            u32 codepoint = 0;
            size_t extra = 0;

            if ((first & 0xE0u) == 0xC0u) {
                codepoint = first & 0x1Fu;
                extra = 1;
            } else if ((first & 0xF0u) == 0xE0u) {
                codepoint = first & 0x0Fu;
                extra = 2;
            } else if ((first & 0xF8u) == 0xF0u) {
                codepoint = first & 0x07u;
                extra = 3;
            } else {
                return first;
            }

            for (size_t i = 1; i <= extra && offset + i < text.length(); ++i) {
                codepoint = (codepoint << 6) | (bytes[offset + i] & 0x3Fu);
            }

            return codepoint;
        }

        u64 hashBytes(const u8* data, size_t length) noexcept {
            u64 hash = 1469598103934665603ull;

            for (size_t i = 0; i < length; ++i) {
                hash = (hash ^ static_cast<u64>(data[i])) * 1099511628211ull;
            }

            return hash;
        }

        // Exact bits of the style size: two sizes that differ in the last
        // mantissa bit must not share a shape.
        u32 floatBits(f32 value) noexcept {
            u32 bits = 0;

            std::memcpy(&bits, &value, sizeof(bits));
            return bits;
        }

        // Identity of a font program as FreeType sees it: the 'head' table's
        // checkSumAdjustment, which is derived from the whole file. Two faces
        // opened over the same bytes agree; another build or version of the same
        // family does not. 0 means "unknown".
        u32 faceIdentity(FT_Face face) noexcept {
            if (face == nullptr) {
                return 0;
            }

            // FT_Byte is unsigned char; cx::u8 is char8_t (ARCH §15).
            FT_Byte head[54] = {};
            FT_ULong length = sizeof(head);

            if (FT_Load_Sfnt_Table(face, FT_SFNT_HEAD, 0, head, &length) != 0 || length < 12) {
                return 0;
            }

            return (static_cast<u32>(head[8]) << 24) | (static_cast<u32>(head[9]) << 16) | (static_cast<u32>(head[10]) << 8) | static_cast<u32>(head[11]);
        }

        // True when the shaper's item font is the very font program rasterize()
        // loads glyph ids from. Pango resolves the family through fontconfig, so
        // "DejaVu Sans" is only assumed to be our committed face after this
        // check: a substituted or newer file numbers its glyphs differently, and
        // stamping those ids would paint the wrong outlines.
        bool sameFace(PangoFont* font, u32 ourIdentity) noexcept {
            if (font == nullptr || ourIdentity == 0 || !PANGO_IS_FC_FONT(font)) {
                return false;
            }

            // pango_fc_font_lock_face() is deprecated in favour of the HarfBuzz
            // font handle, which is not what rasterize() loads from, so the face
            // itself is the only answer to the question asked here.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
            FT_Face face = pango_fc_font_lock_face(PANGO_FC_FONT(font));
#pragma GCC diagnostic pop

            if (face == nullptr) {
                return false;
            }

            const u32 identity = faceIdentity(face);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
            pango_fc_font_unlock_face(PANGO_FC_FONT(font));
#pragma GCC diagnostic pop

            return identity != 0 && identity == ourIdentity;
        }

        // Blends one A8 glyph bitmap into the mask with the rasterize() rule:
        // a nonzero source pixel is added to its target with saturation, and
        // pixels outside the mask box or the bitmap are skipped. `sourcePitch`
        // may exceed `sourceWidth`; `left`/`top` are the bitmap's top-left in
        // mask coordinates. Returns the number of coverage pixels written.
        //
        // Both the cached and the freshly rasterized path go through this one
        // function, so a cache hit cannot change a single mask byte.
        u32 blendMask(const u8* source, i32 sourcePitch, u32 sourceWidth, u32 sourceHeight, i32 left, i32 top, u8* mask, i32 width, i32 height, i32 stride) noexcept {
            u32 covered = 0;

            for (u32 row = 0; row < sourceHeight; ++row) {
                const i32 y = top + static_cast<i32>(row);

                if (y < 0 || y >= height) {
                    continue;
                }

                const u8* line = source + static_cast<size_t>(row) * static_cast<size_t>(sourcePitch);

                for (u32 column = 0; column < sourceWidth; ++column) {
                    const i32 x = left + static_cast<i32>(column);

                    if (x < 0 || x >= width) {
                        continue;
                    }

                    const u8 value = line[column];

                    if (value == 0) {
                        continue;
                    }

                    u8& target = mask[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)];
                    const u32 sum = static_cast<u32>(target) + static_cast<u32>(value);

                    target = static_cast<u8>(sum > 255u ? 255u : sum);
                    ++covered;
                }
            }

            return covered;
        }

        // The 26.6 pixel size FreeType renders at. shape() stamps whole pixels
        // through FT_Set_Pixel_Sizes, so the stamped size is the effective one
        // and two style sizes that round to the same pixel size share entries.
        u32 size26FromPixels(i32 pixels) noexcept {
            return static_cast<u32>(pixels < 0 ? 0 : pixels) * 64u;
        }
    }

    struct PangoTextBackend::Impl {
        // One cached shape. `glyphs` is filled only when the whole run fit the
        // fixed slots; an entry without them still answers measure-only
        // requests (width, vertical metrics, cluster count) exactly.
        struct ShapeEntry {
            u64 hash = 0;
            u64 lastUse = 0;
            u32 keyLength = 0;
            u32 sizeBits = 0;
            u32 glyphCount = 0;
            u32 clusters = 0;
            f32 width = 0.0f;
            f32 ascent = 0.0f;
            f32 descent = 0.0f;
            bool used = false;
            bool hasGlyphs = false;
            u8 key[shapeKeyBytes] = {};
            Glyph glyphs[shapeGlyphSlots] = {};
        };

        struct MetricsEntry {
            u64 lastUse = 0;
            u32 sizeBits = 0;
            bool used = false;
            TextMetrics metrics = {};
        };

        // One cached A8 raster. The key is (face identity, 26.6 pixel size,
        // glyph), compared field by field, so a hash collision can never serve
        // a wrong mask. `byCodepoint` is part of the key: the same numeric value
        // as a glyph id can paint a different outline (the B4 isolated form),
        // so the two must never share an entry. `cell` is the first of
        // ceil(width * height / glyphCellBytes) contiguous arena cells.
        struct GlyphEntry {
            u64 hash = 0;
            u64 lastUse = 0;
            u32 face = 0;
            u32 size26 = 0;
            u32 glyph = 0;
            u32 cell = 0;
            u32 width = 0;
            u32 height = 0;
            i32 bearingX = 0;
            i32 bearingY = 0;
            bool used = false;
            bool byCodepoint = false;
        };

        PangoFontMap* map = nullptr;
        PangoContext* context = nullptr;
        FT_Library library = nullptr;
        FT_Face face = nullptr;
        // Identity of `face` (see faceIdentity): shaped glyph ids are stamped
        // only for items whose font resolves to this very program.
        u32 faceId = 0;
        mutable i32 pixelSize = 0;

        ShapeEntry shapeCache[shapeCacheCapacity];
        MetricsEntry metricsCache[metricsCacheCapacity];
        // A8 raster cache: an open-addressed table of entries over one arena of
        // glyphCellBytes cells. Occupancy is a cell bitmap (first fit), so an
        // eviction frees its cells in place and no compaction or allocation is
        // ever needed.
        GlyphEntry glyphCache[glyphCacheCapacity];
        u32 glyphTable[glyphTableSlots] = {};
        u64 glyphCells[glyphCellCount / 64u] = {};
        u8 glyphArena[glyphArenaBytes] = {};
        u32 glyphEntries = 0;
        u32 glyphLiveBytes = 0;
        u32 shapeEntries = 0;
        u32 metricsEntries = 0;
        // The resolved face path, built once when the backend starts.
        u8 fontPath[maxPathBytes] = {};
        size_t fontPathLength = 0;
        u64 useClock = 0;

        u64 shapeHits = 0;
        u64 shapeMisses = 0;
        u64 shapeEvictions = 0;
        u64 metricsHits = 0;
        u64 metricsMisses = 0;
        u64 metricsEvictions = 0;
        u64 allocations = 0;
        u64 inkGlyphLoads = 0;
        u64 inkCodepointLoads = 0;
        u64 inkFailedLoads = 0;
        u64 glyphHits = 0;
        u64 glyphMisses = 0;
        u64 glyphEvictions = 0;
        u64 glyphRasterLoads = 0;

        ~Impl() noexcept {
            if (face != nullptr) {
                FT_Done_Face(face);
            }
            if (library != nullptr) {
                FT_Done_FreeType(library);
            }
            if (context != nullptr) {
                g_object_unref(context);
            }
            if (map != nullptr) {
                g_object_unref(map);
            }
        }

        // Counts one Pango/GLib object this backend creates. The counter exists
        // so the tests can prove that a warm cache makes no Pango calls at all;
        // it is not a process-wide malloc counter.
        void noteAllocation() noexcept {
            ++allocations;
        }

        u64 nextUse() noexcept {
            return ++useClock;
        }

        ShapeEntry* findShape(stl::StringView text, u32 sizeBits) noexcept {
            if (text.length() > shapeKeyBytes) {
                return nullptr;
            }

            const u64 hash = hashBytes(text.data(), text.length());

            for (u32 i = 0; i < shapeCacheCapacity; ++i) {
                ShapeEntry& entry = shapeCache[i];

                if (!entry.used || entry.hash != hash || entry.sizeBits != sizeBits || entry.keyLength != text.length()) {
                    continue;
                }
                if (std::memcmp(entry.key, text.data(), text.length()) != 0) {
                    continue;
                }

                return &entry;
            }

            return nullptr;
        }

        // Victim selection: a free slot first, otherwise the least recently
        // used entry. Touching a used victim is one eviction.
        ShapeEntry* reserveShape() noexcept {
            ShapeEntry* victim = &shapeCache[0];

            for (u32 i = 0; i < shapeCacheCapacity; ++i) {
                ShapeEntry& entry = shapeCache[i];

                if (!entry.used) {
                    victim = &entry;
                    break;
                }
                if (entry.lastUse < victim->lastUse) {
                    victim = &entry;
                }
            }

            if (victim->used) {
                ++shapeEvictions;
            } else {
                ++shapeEntries;
            }

            *victim = ShapeEntry{};
            victim->used = true;
            return victim;
        }

        MetricsEntry* findMetrics(u32 sizeBits) noexcept {
            for (u32 i = 0; i < metricsCacheCapacity; ++i) {
                MetricsEntry& entry = metricsCache[i];

                if (entry.used && entry.sizeBits == sizeBits) {
                    return &entry;
                }
            }

            return nullptr;
        }

        MetricsEntry* reserveMetrics() noexcept {
            MetricsEntry* victim = &metricsCache[0];

            for (u32 i = 0; i < metricsCacheCapacity; ++i) {
                MetricsEntry& entry = metricsCache[i];

                if (!entry.used) {
                    victim = &entry;
                    break;
                }
                if (entry.lastUse < victim->lastUse) {
                    victim = &entry;
                }
            }

            if (victim->used) {
                ++metricsEvictions;
            } else {
                ++metricsEntries;
            }

            *victim = MetricsEntry{};
            victim->used = true;
            return victim;
        }

        static u32 glyphKeyHash(u32 face, u32 size26, u32 glyph, bool byCodepoint) noexcept {
            u32 hash = 2166136261u;

            hash = (hash ^ face) * 16777619u;
            hash = (hash ^ size26) * 16777619u;
            hash = (hash ^ glyph) * 16777619u;
            hash = (hash ^ (byCodepoint ? 0x9E3779B9u : 0u)) * 16777619u;

            return hash ^ (hash >> 16);
        }

        static u32 cellsFor(u32 width, u32 height) noexcept {
            const u64 bytes = static_cast<u64>(width) * static_cast<u64>(height);

            return static_cast<u32>((bytes + glyphCellBytes - 1u) / glyphCellBytes);
        }

        bool cellUsed(u32 cell) const noexcept {
            return (glyphCells[cell / 64u] & (u64{1} << (cell % 64u))) != 0;
        }

        void markCells(u32 start, u32 count, bool used) noexcept {
            for (u32 i = 0; i < count; ++i) {
                const u32 cell = start + i;
                const u64 bit = u64{1} << (cell % 64u);

                if (used) {
                    glyphCells[cell / 64u] |= bit;
                } else {
                    glyphCells[cell / 64u] &= ~bit;
                }
            }
        }

        // Lowest run of `count` free cells: deterministic first fit. A
        // fragmenting eviction only makes more cells free, so the caller can
        // retry after dropping one entry.
        bool findCells(u32 count, u32& start) const noexcept {
            if (count == 0) {
                start = 0;
                return true;
            }
            if (count > glyphCellCount) {
                return false;
            }

            u32 run = 0;

            for (u32 cell = 0; cell < glyphCellCount; ++cell) {
                if (cellUsed(cell)) {
                    run = 0;
                    continue;
                }

                ++run;

                if (run == count) {
                    start = cell + 1u - count;
                    return true;
                }
            }

            return false;
        }

        // Looks a raster up and marks it most recently used. Never allocates.
        GlyphEntry* findGlyph(u32 face, u32 size26, u32 glyph, bool byCodepoint) noexcept {
            const u32 hash = glyphKeyHash(face, size26, glyph, byCodepoint);
            u32 index = hash & (glyphTableSlots - 1);

            for (u32 probe = 0; probe < glyphTableSlots; ++probe) {
                const u32 slot = glyphTable[index];

                if (slot == 0) {
                    return nullptr;
                }

                GlyphEntry& entry = glyphCache[slot - 1];

                if (entry.hash == hash && entry.face == face && entry.size26 == size26 && entry.glyph == glyph && entry.byCodepoint == byCodepoint) {
                    entry.lastUse = nextUse();
                    return &entry;
                }

                index = (index + 1) & (glyphTableSlots - 1);
            }

            return nullptr;
        }

        // Removes `entryIndex` from the open-addressed table and closes the
        // probe cluster by shifting later members back, so an empty slot still
        // terminates a probe and no tombstones accumulate.
        void removeGlyphSlot(u32 entryIndex) noexcept {
            u32 hole = static_cast<u32>(glyphCache[entryIndex].hash) & (glyphTableSlots - 1);

            while (glyphTable[hole] != entryIndex + 1u) {
                hole = (hole + 1) & (glyphTableSlots - 1);
            }

            for (u32 next = (hole + 1) & (glyphTableSlots - 1); glyphTable[next] != 0; next = (next + 1) & (glyphTableSlots - 1)) {
                const u32 home = static_cast<u32>(glyphCache[glyphTable[next] - 1u].hash) & (glyphTableSlots - 1);

                // Move the entry into the hole when its own probe path reaches
                // the hole before it reaches the entry's slot.
                if (((hole - home) & (glyphTableSlots - 1)) < ((next - home) & (glyphTableSlots - 1))) {
                    glyphTable[hole] = glyphTable[next];
                    glyphTable[next] = 0;
                    hole = next;
                }
            }

            glyphTable[hole] = 0;
        }

        // Drops the least recently used raster: frees its cells in place, which
        // is what bounds the arena without compaction.
        void evictOldestGlyph() noexcept {
            GlyphEntry* victim = nullptr;

            for (u32 i = 0; i < glyphCacheCapacity; ++i) {
                GlyphEntry& entry = glyphCache[i];

                if (entry.used && (victim == nullptr || entry.lastUse < victim->lastUse)) {
                    victim = &entry;
                }
            }

            if (victim == nullptr) {
                return;
            }

            removeGlyphSlot(static_cast<u32>(victim - glyphCache));
            markCells(victim->cell, cellsFor(victim->width, victim->height), false);
            glyphLiveBytes -= victim->width * victim->height;
            ++glyphEvictions;
            --glyphEntries;
            *victim = GlyphEntry{};
        }

        // Caches one raster; returns false when the glyph alone cannot fit the
        // arena (the caller still blits the FreeType bitmap, it just is not
        // cached). Evicts LRU entries until a contiguous run exists.
        bool addGlyph(u32 face, u32 size26, u32 glyph, bool byCodepoint, u32 width, u32 height, i32 bearingX, i32 bearingY, const u8* pixels, i32 pitch) noexcept {
            const u32 cells = cellsFor(width, height);
            u32 start = 0;

            if (cells > glyphCellCount) {
                return false;
            }

            while (!findCells(cells, start)) {
                if (glyphEntries == 0) {
                    return false;
                }

                evictOldestGlyph();
            }

            u32 slot = glyphCacheCapacity;

            for (u32 i = 0; i < glyphCacheCapacity; ++i) {
                if (!glyphCache[i].used) {
                    slot = i;
                    break;
                }
            }

            if (slot == glyphCacheCapacity) {
                // Every entry is live although the arena had room (many tiny
                // glyphs): drop one, which only frees cells the run does not
                // need.
                evictOldestGlyph();

                for (u32 i = 0; i < glyphCacheCapacity; ++i) {
                    if (!glyphCache[i].used) {
                        slot = i;
                        break;
                    }
                }

                if (slot == glyphCacheCapacity) {
                    return false;
                }
            }

            markCells(start, cells, true);

            GlyphEntry& entry = glyphCache[slot];
            entry = GlyphEntry{};
            entry.used = true;
            entry.byCodepoint = byCodepoint;
            entry.hash = glyphKeyHash(face, size26, glyph, byCodepoint);
            entry.face = face;
            entry.size26 = size26;
            entry.glyph = glyph;
            entry.cell = start;
            entry.width = width;
            entry.height = height;
            entry.bearingX = bearingX;
            entry.bearingY = bearingY;
            entry.lastUse = nextUse();
            ++glyphEntries;
            glyphLiveBytes += width * height;

            u8* target = glyphArena + static_cast<size_t>(start) * glyphCellBytes;

            // A zero-sized bitmap (a space, a mark with no outline) has no
            // rows to copy and FreeType may leave the buffer null.
            for (u32 row = 0; pixels != nullptr && row < height; ++row) {
                const u8* source = pixels + static_cast<size_t>(row) * static_cast<size_t>(pitch);

                std::memcpy(target + static_cast<size_t>(row) * width, source, width);
            }

            u32 index = entry.hash & (glyphTableSlots - 1);

            while (glyphTable[index] != 0) {
                index = (index + 1) & (glyphTableSlots - 1);
            }

            glyphTable[index] = slot + 1u;
            return true;
        }
    };

    PangoTextBackend::PangoTextBackend() noexcept
        : PangoTextBackend(OwnPool{}) {
    }

    PangoTextBackend::PangoTextBackend(stl::ObjPool* pool) noexcept
        // The backend holds a reference to the pool it lives in: its caches and
        // its FreeType/Pango objects cannot outlive the arena.
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    PangoTextBackend::PangoTextBackend(OwnPool) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    void PangoTextBackend::init() noexcept {
        impl_ = pool_->make<Impl>();
        impl_->map = pango_ft2_font_map_new();
        if (impl_->map == nullptr) {
            return;
        }

        pango_ft2_font_map_set_resolution(PANGO_FT2_FONT_MAP(impl_->map), 96.0, 96.0);
        impl_->context = pango_font_map_create_context(impl_->map);

        if (FT_Init_FreeType(&impl_->library) != 0) {
            return;
        }

        const stl::StringView path = buildFontPath(impl_->fontPath, impl_->fontPathLength);
        if (path.length() == 0 || FT_New_Face(impl_->library, reinterpret_cast<const char*>(path.data()), 0, &impl_->face) != 0) {
            impl_->face = nullptr;
        }

        // The identity rasterize() loads glyph ids from; shape() stamps an id
        // only for a shaper item that resolves to this program.
        impl_->faceId = faceIdentity(impl_->face);
    }

    PangoTextBackend::~PangoTextBackend() noexcept {
        // impl_ belongs to the pool, and its destructor releases the FreeType and
        // Pango objects; the last reference to the pool runs it.
        impl_ = nullptr;
    }

    bool PangoTextBackend::valid() const noexcept {
        return impl_ != nullptr && impl_->map != nullptr && impl_->context != nullptr && impl_->face != nullptr;
    }

    bool PangoTextBackend::available() const noexcept {
        return valid();
    }

    bool PangoTextBackend::match(stl::StringView family) const noexcept {
        if (!valid() || family.length() == 0) {
            return valid();
        }

        // Only the family this backend actually loads: claiming every name would
        // silently shadow another backend in a chain.
        const char* known[] = {"sans", "pango", "dejavu", "dejavu sans", "dejavusans"};

        for (const char* name : known) {
            size_t nameLength = 0;

            while (name[nameLength] != '\0') {
                ++nameLength;
            }

            const stl::StringView candidate(reinterpret_cast<const u8*>(name), nameLength);
            if (family.length() == candidate.length()) {
                bool equal = true;
                for (size_t i = 0; i < family.length(); ++i) {
                    u8 a = static_cast<u8>(family[i]);
                    u8 b = static_cast<u8>(candidate[i]);
                    if (a >= u8'A' && a <= u8'Z') {
                        a = static_cast<u8>(a - u8'A' + u8'a');
                    }
                    if (a != b) {
                        equal = false;
                        break;
                    }
                }
                if (equal) {
                    return true;
                }
            }
        }

        return false;
    }

    ShapedText PangoTextBackend::shape(stl::StringView text, TextStyle style, Glyph* glyphs, size_t capacity) const noexcept {
        ShapedText shaped{};
        shaped.glyphs = glyphs;
        shaped.count = 0;
        shaped.width = 0.0f;
        shaped.ascent = 0.0f;
        shaped.descent = 0.0f;
        shaped.clusters = 0;
        shaped.truncated = false;

        if (!valid() || text.length() == 0) {
            return shaped;
        }

        // Rasterize() carries no style, so every shape stamps the FreeType face
        // size for the following rasterize. A cache hit must do this too: the
        // caller pairs the most recent shape with its rasterize call.
        if (impl_->pixelSize != static_cast<i32>(style.size)) {
            impl_->pixelSize = static_cast<i32>(style.size);
            FT_Set_Pixel_Sizes(impl_->face, 0, static_cast<FT_UInt>(style.size));
        }

        const u32 sizeBits = floatBits(style.size);
        PangoTextBackend::Impl::ShapeEntry* entry = impl_->findShape(text, sizeBits);

        if (entry != nullptr) {
            const size_t total = entry->glyphCount;
            const size_t copyable = glyphs == nullptr ? 0 : (total < capacity ? total : capacity);

            // A measure-only request needs no glyph data, and neither does a
            // glyph request with no room to copy; both are served from any
            // entry. Otherwise the entry must own the whole run.
            if (glyphs == nullptr || entry->hasGlyphs || copyable == 0) {
                for (size_t i = 0; i < copyable; ++i) {
                    glyphs[i] = entry->glyphs[i];
                }

                shaped.count = glyphs == nullptr ? 0 : copyable;
                shaped.width = entry->width;
                shaped.ascent = entry->ascent;
                shaped.descent = entry->descent;
                shaped.clusters = entry->clusters;
                shaped.truncated = glyphs == nullptr ? total != 0 : total > copyable;

                entry->lastUse = impl_->nextUse();
                ++impl_->shapeHits;
                return shaped;
            }

            // The entry has metrics but not the glyphs this caller can accept
            // (the run was longer than the slots, or the buffer was smaller
            // when it was cached): recompute below and refresh it.
        }

        ++impl_->shapeMisses;

        impl_->noteAllocation(); // PangoFontDescription
        PangoFontDescription* description = pango_font_description_new();
        pango_font_description_set_family(description, "DejaVu Sans");
        pango_font_description_set_absolute_size(description, static_cast<double>(style.size) * PANGO_SCALE);
        pango_context_set_font_description(impl_->context, description);

        impl_->noteAllocation(); // PangoFontMetrics
        PangoFontMetrics* fontMetrics = pango_context_get_metrics(impl_->context, description, nullptr);

        if (fontMetrics != nullptr) {
            shaped.ascent = static_cast<f32>(pango_font_metrics_get_ascent(fontMetrics)) / PANGO_SCALE;
            shaped.descent = static_cast<f32>(pango_font_metrics_get_descent(fontMetrics)) / PANGO_SCALE;
            pango_font_metrics_unref(fontMetrics);
        }

        // Paragraph direction comes from the first strong character: a pure RTL
        // line gets an RTL paragraph level, neutral text (digits, punctuation,
        // spaces) keeps the historical LTR default. Pango then assigns the
        // per-run levels of the Unicode bidi algorithm.
        const TextDirection baseDirection = textDirection(text);

        pango_context_set_base_dir(impl_->context, baseDirection == TextDirection::Rtl ? PANGO_DIRECTION_RTL : PANGO_DIRECTION_LTR);

        impl_->noteAllocation(); // item list and its PangoItems
        GList* items = pango_itemize(impl_->context, reinterpret_cast<const char*>(text.data()), 0, static_cast<int>(text.length()), nullptr, nullptr);

        // Itemization returns items in logical order and each PangoItem carries
        // the UAX#9 level Pango resolved for it. The line reorder is
        // mol/text's L2 (lineVisualOrder), not pango_reorder_items: the same
        // algorithm the stub/sdl_ttf path uses, so the whole line is reordered
        // rather than each run in isolation. Laying the runs left to right with
        // a growing pen is then correct for any mix, including an RTL paragraph
        // whose LTR runs sit to the left of the RTL ones.
        constexpr u32 itemSlots = 64;
        u32 itemCount = 0;

        for (GList* link = items; link != nullptr; link = link->next) {
            ++itemCount;
        }

        f32 penX = 0.0f;
        size_t stored = 0;
        size_t total = 0;

        auto shapeItem = [&](PangoItem* item) {
            impl_->noteAllocation(); // PangoGlyphString
            PangoGlyphString* glyphsRun = pango_glyph_string_new();

            pango_shape(reinterpret_cast<const char*>(text.data()) + item->offset, item->length, &item->analysis, glyphsRun);

            // The shaped glyph ids are only meaningful for the face that produced
            // them: stamp them when this item resolves to the very font program
            // rasterize() loads from, and leave noGlyphId otherwise so a joined
            // form is drawn isolated instead of wrong. The item level is the
            // shaper's own UAX#9 level; the caret and the tests read it.
            const bool ownFace = sameFace(item->analysis.font, impl_->faceId);
            const u8 level = static_cast<u8>(item->analysis.level);

            for (int i = 0; i < glyphsRun->num_glyphs; ++i) {
                const PangoGlyphInfo& info = glyphsRun->glyphs[i];
                const f32 advance = static_cast<f32>(info.geometry.width) / PANGO_SCALE;
                const size_t cluster = static_cast<size_t>(item->offset) + static_cast<size_t>(glyphsRun->log_clusters[i]);

                ++total;

                if (stored < capacity && glyphs != nullptr) {
                    Glyph& glyph = glyphs[stored];
                    glyph.codepoint = decodeUtf8(text, cluster);
                    glyph.byteOffset = static_cast<u32>(cluster);
                    glyph.cluster = static_cast<u32>(cluster);
                    glyph.x = penX;
                    glyph.advance = advance;
                    // PANGO_GLYPH_INVALID_INPUT is the noGlyphId bit pattern, so
                    // an entry Pango could not map falls back to the code point
                    // exactly like a run from a backend without a shaper.
                    glyph.glyph = ownFace ? static_cast<u32>(info.glyph) : noGlyphId;
                    glyph.level = level;
                    ++stored;
                }

                penX += advance;
            }

            pango_glyph_string_free(glyphsRun);
            pango_item_free(item);
        };

        if (itemCount <= itemSlots) {
            PangoItem* logical[itemSlots] = {};
            u8 levels[itemSlots] = {};
            u32 visual[itemSlots] = {};
            u32 index = 0;

            for (GList* link = items; link != nullptr; link = link->next) {
                PangoItem* item = static_cast<PangoItem*>(link->data);

                logical[index] = item;
                levels[index] = static_cast<u8>(item->analysis.level);
                ++index;
            }

            if (itemCount == 0 || lineVisualOrder(levels, itemCount, visual, itemSlots) == itemCount) {
                for (u32 i = 0; i < itemCount; ++i) {
                    shapeItem(logical[visual[i]]);
                }
            } else {
                // Unreachable unless the order/capacity contract changes; keep
                // the historical Pango reorder instead of painting logical order.
                items = pango_reorder_items(items);

                for (GList* link = items; link != nullptr; link = link->next) {
                    shapeItem(static_cast<PangoItem*>(link->data));
                }
            }

            g_list_free(items);
        } else {
            // More runs than the fixed L2 scratch holds: Pango's own L2 is
            // equivalent, so fall back to it rather than growing a buffer.
            items = pango_reorder_items(items);

            for (GList* link = items; link != nullptr; link = link->next) {
                shapeItem(static_cast<PangoItem*>(link->data));
            }

            g_list_free(items);
        }

        shaped.width = penX;
        // Whole-run cluster count, the same meaning as the stub and SDL_ttf
        // backends (their `clusters` is the glyph count). Summing here instead
        // of reading the last visual item's offset+length keeps the count
        // correct after reordering: in an RTL paragraph the last visual item is
        // usually the leftmost LTR run, not the end of the text.
        shaped.clusters = total;
        pango_font_description_free(description);

        // Contract conformance shared with the stub and SDL_ttf backends: with
        // no glyph buffer nothing was stored, so `count` is zero and
        // `truncated` reports that the (zero-capacity) buffer was too small.
        // The raster module grows its scratch from `truncated`; reporting the
        // whole glyph count as stored made it believe the run had been written
        // and Pango painted no text at all.
        if (glyphs == nullptr) {
            shaped.count = 0;
            shaped.truncated = total != 0;
        } else {
            shaped.count = stored;
            shaped.truncated = total > stored;
        }

        // Cache the result. Glyphs are kept only when the caller's buffer
        // received the whole run and it fits the fixed slots; a metrics-only
        // entry still answers measure-only requests exactly and is upgraded in
        // place by the next call that has room for the glyphs.
        if (text.length() <= shapeKeyBytes) {
            PangoTextBackend::Impl::ShapeEntry* slot = entry != nullptr ? entry : impl_->reserveShape();

            if (entry == nullptr) {
                slot->hash = hashBytes(text.data(), text.length());
                slot->keyLength = static_cast<u32>(text.length());
                slot->sizeBits = sizeBits;

                for (size_t i = 0; i < text.length(); ++i) {
                    slot->key[i] = text.data()[i];
                }
            }

            slot->glyphCount = static_cast<u32>(total);
            slot->clusters = static_cast<u32>(shaped.clusters);
            slot->width = shaped.width;
            slot->ascent = shaped.ascent;
            slot->descent = shaped.descent;
            slot->hasGlyphs = glyphs != nullptr && capacity >= total && total <= shapeGlyphSlots;

            if (slot->hasGlyphs) {
                for (size_t i = 0; i < total; ++i) {
                    slot->glyphs[i] = glyphs[i];
                }
            }

            slot->lastUse = impl_->nextUse();
        }

        return shaped;
    }

    bool PangoTextBackend::rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
        if (!valid() || mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.count == 0) {
            return false;
        }

        std::memset(mask, 0, static_cast<size_t>(stride) * static_cast<size_t>(height));

        const i32 baseline = static_cast<i32>(origin.y + shaped.ascent + 0.5f);
        // The size the face was stamped with by the last shape(); it is part of
        // the raster key because a hit must serve the mask FreeType would
        // render at this size, not one from another size.
        const u32 size26 = size26FromPixels(impl_->pixelSize);
        u32 covered = 0;

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];

            // Ink comes from the shaped glyph id when the shaper stamped one, and
            // from the code point only when it did not (a run shaped by a backend
            // without a shaper, a foreign-face item, or Pango's invalid-input
            // marker). Loading the code point for a joined form was B4: the
            // advance was right and the outline was the isolated one.
            const bool byId = glyph.glyph != noGlyphId;
            const u32 ink = byId ? glyph.glyph : glyph.codepoint;

            if (byId) {
                ++impl_->inkGlyphLoads;
            } else {
                ++impl_->inkCodepointLoads;
            }

            if (Impl::GlyphEntry* cached = impl_->findGlyph(impl_->faceId, size26, ink, !byId); cached != nullptr) {
                ++impl_->glyphHits;

                const u8* pixels = impl_->glyphArena + static_cast<size_t>(cached->cell) * glyphCellBytes;
                const i32 left = static_cast<i32>(origin.x + glyph.x) + cached->bearingX;
                const i32 top = baseline - cached->bearingY;

                covered += blendMask(pixels, static_cast<i32>(cached->width), cached->width, cached->height, left, top, mask, width, height, stride);
                continue;
            }

            ++impl_->glyphMisses;

            const FT_UInt index = byId ? static_cast<FT_UInt>(glyph.glyph) : FT_Get_Char_Index(impl_->face, glyph.codepoint);

            ++impl_->glyphRasterLoads;

            if (FT_Load_Glyph(impl_->face, index, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0) {
                ++impl_->inkFailedLoads;
                continue;
            }

            FT_GlyphSlot slot = impl_->face->glyph;
            const FT_Bitmap& bitmap = slot->bitmap;
            const i32 left = static_cast<i32>(origin.x + glyph.x) + slot->bitmap_left;
            const i32 top = baseline - slot->bitmap_top;

            // Store the exact A8 bytes this miss rendered. The mask below is
            // blended from the same FreeType bitmap, so the cached path is
            // byte-identical by construction rather than by a re-render.
            if (bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && bitmap.pitch >= 0) {
                impl_->addGlyph(impl_->faceId, size26, ink, !byId, static_cast<u32>(bitmap.width), static_cast<u32>(bitmap.rows), slot->bitmap_left, slot->bitmap_top, reinterpret_cast<const u8*>(bitmap.buffer), bitmap.pitch);
            }

            covered += blendMask(reinterpret_cast<const u8*>(bitmap.buffer), bitmap.pitch, bitmap.width, bitmap.rows, left, top, mask, width, height, stride);
        }

        return covered != 0;
    }

    TextMetrics PangoTextBackend::metrics(TextStyle style) const noexcept {
        TextMetrics result{};

        if (!valid()) {
            return result;
        }

        const u32 sizeBits = floatBits(style.size);
        PangoTextBackend::Impl::MetricsEntry* entry = impl_->findMetrics(sizeBits);

        if (entry != nullptr) {
            entry->lastUse = impl_->nextUse();
            ++impl_->metricsHits;
            return entry->metrics;
        }

        ++impl_->metricsMisses;

        impl_->noteAllocation(); // PangoFontDescription
        PangoFontDescription* description = pango_font_description_new();
        pango_font_description_set_family(description, "DejaVu Sans");
        pango_font_description_set_absolute_size(description, static_cast<double>(style.size) * PANGO_SCALE);

        impl_->noteAllocation(); // PangoFontMetrics
        PangoFontMetrics* fontMetrics = pango_context_get_metrics(impl_->context, description, nullptr);

        if (fontMetrics != nullptr) {
            result.ascent = static_cast<f32>(pango_font_metrics_get_ascent(fontMetrics)) / PANGO_SCALE;
            result.descent = static_cast<f32>(pango_font_metrics_get_descent(fontMetrics)) / PANGO_SCALE;
            result.lineHeight = result.ascent + result.descent;
            pango_font_metrics_unref(fontMetrics);
        }

        impl_->noteAllocation(); // PangoLayout
        PangoLayout* layout = pango_layout_new(impl_->context);
        pango_layout_set_font_description(layout, description);
        pango_layout_set_text(layout, "M", 1);

        PangoRectangle logical = {};

        pango_layout_get_extents(layout, nullptr, &logical);
        result.advance = static_cast<f32>(logical.width) / PANGO_SCALE;
        g_object_unref(layout);

        pango_font_description_free(description);

        PangoTextBackend::Impl::MetricsEntry* slot = impl_->reserveMetrics();

        slot->sizeBits = sizeBits;
        slot->metrics = result;
        slot->lastUse = impl_->nextUse();

        return result;
    }

    PangoTextBackend::CacheStats PangoTextBackend::cacheStats() const noexcept {
        CacheStats stats{};

        stats.capacity = shapeCacheCapacity;
        stats.metricsCapacity = metricsCacheCapacity;
        stats.bytes = static_cast<u64>(sizeof(Impl::ShapeEntry)) * static_cast<u64>(shapeCacheCapacity) + static_cast<u64>(sizeof(Impl::MetricsEntry)) * static_cast<u64>(metricsCacheCapacity);

        if (impl_ == nullptr) {
            return stats;
        }

        stats.hits = impl_->shapeHits;
        stats.misses = impl_->shapeMisses;
        stats.evictions = impl_->shapeEvictions;
        stats.allocations = impl_->allocations;
        stats.entries = impl_->shapeEntries;
        stats.metricsHits = impl_->metricsHits;
        stats.metricsMisses = impl_->metricsMisses;
        stats.metricsEvictions = impl_->metricsEvictions;
        stats.metricsEntries = impl_->metricsEntries;

        return stats;
    }

    PangoTextBackend::InkStats PangoTextBackend::inkStats() const noexcept {
        InkStats stats{};

        if (impl_ == nullptr) {
            return stats;
        }

        stats.glyphLoads = impl_->inkGlyphLoads;
        stats.codepointLoads = impl_->inkCodepointLoads;
        stats.failedLoads = impl_->inkFailedLoads;

        return stats;
    }

    void PangoTextBackend::resetInkStats() noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->inkGlyphLoads = 0;
        impl_->inkCodepointLoads = 0;
        impl_->inkFailedLoads = 0;
    }

    PangoTextBackend::GlyphCacheStats PangoTextBackend::glyphCacheStats() const noexcept {
        GlyphCacheStats stats{};

        stats.capacity = glyphCacheCapacity;
        stats.arenaBytes = glyphArenaBytes;

        if (impl_ == nullptr) {
            return stats;
        }

        stats.hits = impl_->glyphHits;
        stats.misses = impl_->glyphMisses;
        stats.evictions = impl_->glyphEvictions;
        stats.rasterLoads = impl_->glyphRasterLoads;
        stats.entries = impl_->glyphEntries;
        stats.bytes = impl_->glyphLiveBytes;

        return stats;
    }

    void PangoTextBackend::resetGlyphCacheStats() noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->glyphHits = 0;
        impl_->glyphMisses = 0;
        impl_->glyphEvictions = 0;
        impl_->glyphRasterLoads = 0;
    }

    void PangoTextBackend::clearGlyphCache() noexcept {
        if (impl_ == nullptr) {
            return;
        }

        for (u32 i = 0; i < glyphCacheCapacity; ++i) {
            impl_->glyphCache[i] = Impl::GlyphEntry{};
        }
        for (u32 i = 0; i < glyphTableSlots; ++i) {
            impl_->glyphTable[i] = 0;
        }
        for (u32 i = 0; i < glyphCellCount / 64u; ++i) {
            impl_->glyphCells[i] = 0;
        }

        impl_->glyphEntries = 0;
        impl_->glyphLiveBytes = 0;
    }

    void PangoTextBackend::clearCache() noexcept {
        if (impl_ == nullptr) {
            return;
        }

        for (u32 i = 0; i < shapeCacheCapacity; ++i) {
            impl_->shapeCache[i] = Impl::ShapeEntry{};
        }
        for (u32 i = 0; i < metricsCacheCapacity; ++i) {
            impl_->metricsCache[i] = Impl::MetricsEntry{};
        }

        impl_->shapeEntries = 0;
        impl_->metricsEntries = 0;
    }

    void PangoTextBackend::resetCacheStats() noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->shapeHits = 0;
        impl_->shapeMisses = 0;
        impl_->shapeEvictions = 0;
        impl_->metricsHits = 0;
        impl_->metricsMisses = 0;
        impl_->metricsEvictions = 0;
        impl_->allocations = 0;
    }
}
#endif
