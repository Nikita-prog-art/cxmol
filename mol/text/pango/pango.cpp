#include <mol/text/pango/pango.h>

#include <stdlib.h>

#if CX_PANGO_COMPILED_IN
#include <pango/pangoft2.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <cstring>
#include <new>

namespace cx {
    namespace {
        constexpr i32 maxPathBytes = 1024;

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
    }

    struct PangoTextBackend::Impl {
        PangoFontMap* map = nullptr;
        PangoContext* context = nullptr;
        FT_Library library = nullptr;
        FT_Face face = nullptr;
        mutable i32 pixelSize = 0;
        mutable u32 cachedSize = 0;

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

        PangoFontDescription* description = pango_font_description_new();
        pango_font_description_set_family(description, "DejaVu Sans");
        pango_font_description_set_absolute_size(description, static_cast<double>(style.size) * PANGO_SCALE);
        pango_context_set_font_description(impl_->context, description);

        PangoFontMetrics* fontMetrics = pango_context_get_metrics(impl_->context, description, nullptr);

        if (fontMetrics != nullptr) {
            shaped.ascent = static_cast<f32>(pango_font_metrics_get_ascent(fontMetrics)) / PANGO_SCALE;
            shaped.descent = static_cast<f32>(pango_font_metrics_get_descent(fontMetrics)) / PANGO_SCALE;
        }

        GList* items = pango_itemize(impl_->context, reinterpret_cast<const char*>(text.data()), 0, static_cast<int>(text.length()), nullptr, nullptr);
        f32 penX = 0.0f;
        size_t stored = 0;
        size_t total = 0;

        for (GList* link = items; link != nullptr; link = link->next) {
            PangoItem* item = static_cast<PangoItem*>(link->data);
            PangoGlyphString* glyphsRun = pango_glyph_string_new();

            pango_shape(reinterpret_cast<const char*>(text.data()) + item->offset, item->length, &item->analysis, glyphsRun);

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
                    ++stored;
                } else if (glyphs != nullptr) {
                    shaped.truncated = true;
                }

                penX += advance;
            }

            shaped.width = penX;
            shaped.clusters = static_cast<size_t>(item->offset + item->length);

            pango_glyph_string_free(glyphsRun);
            pango_item_free(item);
        }

        g_list_free(items);
        pango_font_description_free(description);

        shaped.count = stored;
        if (glyphs == nullptr) {
            shaped.count = total;
            shaped.truncated = false;
        } else if (total > stored) {
            shaped.truncated = true;
        }

        if (impl_->pixelSize != static_cast<i32>(style.size)) {
            impl_->pixelSize = static_cast<i32>(style.size);
            FT_Set_Pixel_Sizes(impl_->face, 0, static_cast<FT_UInt>(style.size));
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

            if (FT_Load_Char(impl_->face, glyph.codepoint, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0) {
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

        PangoFontDescription* description = pango_font_description_new();
        pango_font_description_set_family(description, "DejaVu Sans");
        pango_font_description_set_absolute_size(description, static_cast<double>(style.size) * PANGO_SCALE);

        PangoFontMetrics* fontMetrics = pango_context_get_metrics(impl_->context, description, nullptr);

        if (fontMetrics != nullptr) {
            result.ascent = static_cast<f32>(pango_font_metrics_get_ascent(fontMetrics)) / PANGO_SCALE;
            result.descent = static_cast<f32>(pango_font_metrics_get_descent(fontMetrics)) / PANGO_SCALE;
            result.lineHeight = result.ascent + result.descent;
        }

        PangoLayout* layout = pango_layout_new(impl_->context);
        pango_layout_set_font_description(layout, description);
        pango_layout_set_text(layout, "M", 1);

        PangoRectangle logical = {};

        pango_layout_get_extents(layout, nullptr, &logical);
        result.advance = static_cast<f32>(logical.width) / PANGO_SCALE;
        g_object_unref(layout);

        pango_font_description_free(description);

        return result;
    }
}
#endif
