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

        // A cached key is at most shapeKeyBytes bytes, so it can never carry
        // more glyphs than that; the fixed slots hold any cacheable run whole.
        static_assert(shapeGlyphSlots >= shapeKeyBytes);

        stl::StringView buildFontPath() noexcept {
            const char* overridePath = getenv("CX_FONT_PATH");

            if (overridePath != nullptr && overridePath[0] != '\0') {
                return stl::StringView(overridePath);
            }

            // __FILE__ is the path the build passed to the compiler: the face
            // lives next to the SDL_ttf backend, so the same asset is used by
            // both and works from a checkout or a linked worktree.
            static u8 buffer[maxPathBytes];
            static size_t length = 0;
            static bool built = false;

            if (!built) {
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

                if (cut + suffixLength < sizeof(buffer)) {
                    for (size_t i = 0; i < cut; ++i) {
                        buffer[i] = static_cast<u8>(source[i]);
                    }
                    for (size_t i = 0; i < suffixLength; ++i) {
                        buffer[cut + i] = static_cast<u8>(suffix[i]);
                    }

                    length = cut + suffixLength;
                    built = true;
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
        u32 shapeEntries = 0;
        u32 metricsEntries = 0;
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
    };

    stl::StringView PangoTextBackend::fontPath() noexcept {
        return buildFontPath();
    }

    PangoTextBackend::PangoTextBackend() noexcept : impl_(new Impl()) {
        impl_->map = pango_ft2_font_map_new();
        if (impl_->map == nullptr) {
            return;
        }

        pango_ft2_font_map_set_resolution(PANGO_FT2_FONT_MAP(impl_->map), 96.0, 96.0);
        impl_->context = pango_font_map_create_context(impl_->map);

        if (FT_Init_FreeType(&impl_->library) != 0) {
            return;
        }

        const stl::StringView path = buildFontPath();
        if (path.length() == 0 || FT_New_Face(impl_->library, reinterpret_cast<const char*>(path.data()), 0, &impl_->face) != 0) {
            impl_->face = nullptr;
        }

        // The identity rasterize() loads glyph ids from; shape() stamps an id
        // only for a shaper item that resolves to this program.
        impl_->faceId = faceIdentity(impl_->face);
    }

    PangoTextBackend::~PangoTextBackend() noexcept {
        delete impl_;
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

        // Itemization returns items in logical order; pango_reorder_items turns
        // them into visual order using the levels above (it takes ownership of
        // the logical list). Laying the reordered items left to right with a
        // growing pen is then correct for any mix of runs, including an RTL
        // paragraph whose LTR runs sit to the left of the RTL ones. Without the
        // reorder a pure RTL run only worked because it is a single item.
        items = pango_reorder_items(items);

        f32 penX = 0.0f;
        size_t stored = 0;
        size_t total = 0;

        for (GList* link = items; link != nullptr; link = link->next) {
            PangoItem* item = static_cast<PangoItem*>(link->data);
            impl_->noteAllocation(); // PangoGlyphString
            PangoGlyphString* glyphsRun = pango_glyph_string_new();

            pango_shape(reinterpret_cast<const char*>(text.data()) + item->offset, item->length, &item->analysis, glyphsRun);

            // The shaped glyph ids are only meaningful for the face that produced
            // them: stamp them when this item resolves to the very font program
            // rasterize() loads from, and leave noGlyphId otherwise so a joined
            // form is drawn isolated instead of wrong.
            const bool ownFace = sameFace(item->analysis.font, impl_->faceId);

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
                    ++stored;
                }

                penX += advance;
            }

            pango_glyph_string_free(glyphsRun);
            pango_item_free(item);
        }

        g_list_free(items);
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
        u32 covered = 0;

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];

            // Ink comes from the shaped glyph id when the shaper stamped one, and
            // from the code point only when it did not (a run shaped by a backend
            // without a shaper, a foreign-face item, or Pango's invalid-input
            // marker). Loading the code point for a joined form was B4: the
            // advance was right and the outline was the isolated one.
            const bool byId = glyph.glyph != noGlyphId;
            const FT_UInt index = byId ? static_cast<FT_UInt>(glyph.glyph) : FT_Get_Char_Index(impl_->face, glyph.codepoint);

            if (byId) {
                ++impl_->inkGlyphLoads;
            } else {
                ++impl_->inkCodepointLoads;
            }

            if (FT_Load_Glyph(impl_->face, index, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0) {
                ++impl_->inkFailedLoads;
                continue;
            }

            FT_GlyphSlot slot = impl_->face->glyph;
            const FT_Bitmap& bitmap = slot->bitmap;
            const i32 left = static_cast<i32>(origin.x + glyph.x) + slot->bitmap_left;
            const i32 top = baseline - slot->bitmap_top;

            for (u32 row = 0; row < bitmap.rows; ++row) {
                const i32 y = top + static_cast<i32>(row);

                if (y < 0 || y >= height) {
                    continue;
                }

                const u8* source = reinterpret_cast<const u8*>(bitmap.buffer) + static_cast<size_t>(row) * static_cast<size_t>(bitmap.pitch);

                for (u32 column = 0; column < bitmap.width; ++column) {
                    const i32 x = left + static_cast<i32>(column);

                    if (x < 0 || x >= width) {
                        continue;
                    }

                    const u8 value = source[column];

                    if (value == 0) {
                        continue;
                    }

                    u8& target = mask[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)];
                    const u32 sum = static_cast<u32>(target) + static_cast<u32>(value);

                    target = static_cast<u8>(sum > 255u ? 255u : sum);
                    ++covered;
                }
            }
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
