#include <mol/text/sdl_ttf/embedded_font.h>

#include <std/alg/destruct.h>
#include <new>
#include <mol/text/sdl_ttf/ttf.h>

#include <stdlib.h>

#if CX_SDL_TTF_COMPILED_IN
    #include <SDL3_ttf/SDL_ttf.h>
    #include <ft2build.h>
    #include FT_FREETYPE_H
    #include <freetype/ftlcdfil.h>
    #include <new>
#endif

// HarfBuzz shapes the clusters FreeType cannot: GSUB/GPOS is what turns a ZWJ
// sequence, a flag or a keycap into one glyph. Plain text keeps the per-code
// point path below, so its metrics are bit-identical to the pre-HarfBuzz
// backend.
#if CX_SDL_TTF_COMPILED_IN && __has_include(<hb.h>) && __has_include(<hb-ft.h>)
    #include <hb-ft.h>
    #include <hb.h>
    #define CX_HB_COMPILED_IN 1
#else
    #define CX_HB_COMPILED_IN 0
#endif

namespace cx {
    namespace {
        constexpr i32 maxPathBytes = 1024;

#if CX_SDL_TTF_COMPILED_IN
        constexpr i32 minPixelSize = 1;
        constexpr i32 maxPixelSize = 512;

        struct GlyphMask {
            const u8* pixels;
            i32 width;
            i32 height;
            i32 pitch;
        };

        u32 hashBytes(const u8* data, size_t length) noexcept {
            u32 hash = 2166136261u;

            for (size_t i = 0; i < length; ++i) {
                hash = (hash ^ static_cast<u32>(data[i])) * 16777619u;
            }

            return hash;
        }

        i32 clampInt(i32 value, i32 low, i32 high) noexcept {
            if (value < low) {
                return low;
            }
            if (value > high) {
                return high;
            }

            return value;
        }

        i32 roundToI32(f32 value) noexcept {
            if (value >= 0.0f) {
                return static_cast<i32>(value + 0.5f);
            }

            return static_cast<i32>(value - 0.5f);
        }

        // Pixel size as the 26.6 value FreeType expects; 0 means "unset", which
        // makes the caller fall back to the constructor size.
        i32 size26FromPixels(f32 pixels) noexcept {
            if (!(pixels > 0.0f)) {
                return 0;
            }

            const f32 clamped = pixels < static_cast<f32>(minPixelSize) ? static_cast<f32>(minPixelSize) : (pixels > static_cast<f32>(maxPixelSize) ? static_cast<f32>(maxPixelSize) : pixels);
            return static_cast<i32>(clamped * 64.0f + 0.5f);
        }

        bool copyPath(stl::StringView source, char* out, size_t capacity) noexcept {
            if (source.length() + 1 > capacity) {
                return false;
            }

            for (size_t i = 0; i < source.length(); ++i) {
                out[i] = static_cast<char>(source[i]);
            }

            out[source.length()] = '\0';
            return true;
        }

        char lowerAscii(char value) noexcept {
            if (value >= 'A' && value <= 'Z') {
                return static_cast<char>(value + 32);
            }

            return value;
        }

        bool equalsAsciiIgnoreCase(stl::StringView view, const char* text) noexcept {
            size_t i = 0;

            for (; i < view.length(); ++i) {
                if (text[i] == '\0') {
                    return false;
                }
                if (lowerAscii(static_cast<char>(view[i])) != lowerAscii(text[i])) {
                    return false;
                }
            }

            return text[i] == '\0';
        }

        // Byte length of the UTF-8 sequence at `ptr` and its decoded code point.
        // Same policy as mol/text/text.cpp: malformed or truncated input advances
        // one byte and reports that byte, so shaping is deterministic for
        // arbitrary input and never loops.
        size_t decodeUtf8(const u8* ptr, size_t left, u32& codepoint) noexcept {
            const u32 b0 = ptr[0];

            if (b0 < 0x80) {
                codepoint = b0;
                return 1;
            }

            if ((b0 & 0xE0) == 0xC0 && left >= 2) {
                const u32 b1 = ptr[1];

                if ((b1 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x1F) << 6) | (b1 & 0x3F);

                    if (value >= 0x80) {
                        codepoint = value;
                        return 2;
                    }
                }
            } else if ((b0 & 0xF0) == 0xE0 && left >= 3) {
                const u32 b1 = ptr[1];
                const u32 b2 = ptr[2];

                if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);

                    if (value >= 0x800 && (value < 0xD800 || value > 0xDFFF)) {
                        codepoint = value;
                        return 3;
                    }
                }
            } else if ((b0 & 0xF8) == 0xF0 && left >= 4) {
                const u32 b1 = ptr[1];
                const u32 b2 = ptr[2];
                const u32 b3 = ptr[3];

                if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);

                    if (value >= 0x10000 && value <= 0x10FFFF) {
                        codepoint = value;
                        return 4;
                    }
                }
            }

            codepoint = b0;
            return 1;
        }

        // Copies one glyph's A8 coverage into `mask`, clipped to the mask and
        // combined with max() so overlapping glyphs never overflow. Padding
        // bytes and pixels outside the mask are never written.
        void blitGlyph(const GlyphMask& glyph, i32 targetX, i32 targetY, u8* mask, i32 width, i32 height, i32 stride) noexcept {
            if (glyph.pixels == nullptr || glyph.width <= 0 || glyph.height <= 0) {
                return;
            }

            i32 startX = 0;
            i32 endX = glyph.width;

            if (targetX < 0) {
                startX = -targetX;
            }
            if (targetX + glyph.width > width) {
                endX = width - targetX;
            }
            if (startX >= endX) {
                return;
            }

            i32 startY = 0;
            i32 endY = glyph.height;

            if (targetY < 0) {
                startY = -targetY;
            }
            if (targetY + glyph.height > height) {
                endY = height - targetY;
            }
            if (startY >= endY) {
                return;
            }

            // The column base is `targetX + startX`, never `targetX`: with a
            // negative targetX the latter would be a huge unsigned offset added
            // to the pointer (UB) even though the final address is in bounds.
            const i32 span = endX - startX;

            for (i32 y = startY; y < endY; ++y) {
                const u8* source = glyph.pixels + static_cast<size_t>(y) * static_cast<size_t>(glyph.pitch) + static_cast<size_t>(startX);
                u8* target = mask + static_cast<size_t>(targetY + y) * static_cast<size_t>(stride) + static_cast<size_t>(targetX + startX);

                for (i32 i = 0; i < span; ++i) {
                    const u8 value = source[i];

                    if (value > target[i]) {
                        target[i] = value;
                    }
                }
            }
        }

        // Copies one glyph's RGB LCD coverage into a three-bytes-per-pixel
        // mask, clipped to the mask and combined with max() per channel.
        // `pixels` is tightly stored RGB with `sourcePitch` bytes per row;
        // `pixelWidth` is the logical pixel width (bitmap.width / 3).
        void blitSubpixelGlyph(const u8* pixels, i32 pixelWidth, i32 pixelHeight, i32 sourcePitch, i32 targetX, i32 targetY, u8* mask, i32 width, i32 height, i32 stride) noexcept {
            if (pixels == nullptr || pixelWidth <= 0 || pixelHeight <= 0 || sourcePitch < pixelWidth * 3) {
                return;
            }

            i32 startX = 0;
            i32 endX = pixelWidth;

            if (targetX < 0) {
                startX = -targetX;
            }
            if (targetX + pixelWidth > width) {
                endX = width - targetX;
            }
            if (startX >= endX) {
                return;
            }

            i32 startY = 0;
            i32 endY = pixelHeight;

            if (targetY < 0) {
                startY = -targetY;
            }
            if (targetY + pixelHeight > height) {
                endY = height - targetY;
            }
            if (startY >= endY) {
                return;
            }

            const i32 spanBytes = (endX - startX) * 3;

            for (i32 y = startY; y < endY; ++y) {
                const u8* source = pixels + static_cast<size_t>(y) * static_cast<size_t>(sourcePitch) + static_cast<size_t>(startX) * 3u;
                u8* target = mask + static_cast<size_t>(targetY + y) * static_cast<size_t>(stride) + static_cast<size_t>(targetX + startX) * 3u;

                for (i32 i = 0; i < spanBytes; ++i) {
                    if (source[i] > target[i]) {
                        target[i] = source[i];
                    }
                }
            }
        }

        // Box-averaged downscale of a gray coverage mask: bitmap strikes (Noto
        // Color Emoji ships only 128 px strikes) are rendered at their strike
        // size and averaged into the requested em size. Coverage merges with
        // max(), exactly like the unscaled blit.
        void blitGlyphScaled(const GlyphMask& glyph, f32 scale, i32 targetX, i32 targetY, u8* mask, i32 width, i32 height, i32 stride) noexcept {
            if (glyph.pixels == nullptr || glyph.width <= 0 || glyph.height <= 0 || !(scale > 0.0f)) {
                return;
            }

            const i32 outWidth = glyph.width * scale > 1.0f ? static_cast<i32>(glyph.width * scale + 0.5f) : 1;
            const i32 outHeight = glyph.height * scale > 1.0f ? static_cast<i32>(glyph.height * scale + 0.5f) : 1;

            for (i32 y = 0; y < outHeight; ++y) {
                const i32 targetYp = targetY + y;

                if (targetYp < 0 || targetYp >= height) {
                    continue;
                }

                const i32 sy0 = static_cast<i32>(static_cast<f32>(y) / scale);
                i32 sy1 = static_cast<i32>(static_cast<f32>(y + 1) / scale);

                if (sy1 <= sy0) {
                    sy1 = sy0 + 1;
                }
                if (sy1 > glyph.height) {
                    sy1 = glyph.height;
                }

                for (i32 x = 0; x < outWidth; ++x) {
                    const i32 targetXp = targetX + x;

                    if (targetXp < 0 || targetXp >= width) {
                        continue;
                    }

                    const i32 sx0 = static_cast<i32>(static_cast<f32>(x) / scale);
                    i32 sx1 = static_cast<i32>(static_cast<f32>(x + 1) / scale);

                    if (sx1 <= sx0) {
                        sx1 = sx0 + 1;
                    }
                    if (sx1 > glyph.width) {
                        sx1 = glyph.width;
                    }

                    u32 sum = 0;
                    u32 count = 0;

                    for (i32 sy = sy0; sy < sy1; ++sy) {
                        const u8* row = glyph.pixels + static_cast<size_t>(sy) * static_cast<size_t>(glyph.pitch);

                        for (i32 sx = sx0; sx < sx1; ++sx) {
                            sum += row[sx];
                            ++count;
                        }
                    }

                    if (count == 0) {
                        continue;
                    }

                    const u8 value = static_cast<u8>((sum + count / 2u) / count);
                    u8* target = mask + static_cast<size_t>(targetYp) * static_cast<size_t>(stride) + static_cast<size_t>(targetXp);

                    if (value > *target) {
                        *target = value;
                    }
                }
            }
        }

        // Box-averaged downscale of a premultiplied BGRA bitmap into a
        // premultiplied RGBA buffer, source-over. Averaging premultiplied
        // channels is valid, so the edge pixels blend correctly after the scale.
        void blitColorScaled(const u8* src, i32 srcWidth, i32 srcHeight, i32 pitch, f32 scale, i32 targetX, i32 targetY, u8* rgba, i32 width, i32 height, i32 stride) noexcept {
            if (src == nullptr || srcWidth <= 0 || srcHeight <= 0 || !(scale > 0.0f)) {
                return;
            }

            const i32 outWidth = srcWidth * scale > 1.0f ? static_cast<i32>(srcWidth * scale + 0.5f) : 1;
            const i32 outHeight = srcHeight * scale > 1.0f ? static_cast<i32>(srcHeight * scale + 0.5f) : 1;

            for (i32 y = 0; y < outHeight; ++y) {
                const i32 targetYp = targetY + y;

                if (targetYp < 0 || targetYp >= height) {
                    continue;
                }

                const i32 sy0 = static_cast<i32>(static_cast<f32>(y) / scale);
                i32 sy1 = static_cast<i32>(static_cast<f32>(y + 1) / scale);

                if (sy1 <= sy0) {
                    sy1 = sy0 + 1;
                }
                if (sy1 > srcHeight) {
                    sy1 = srcHeight;
                }

                for (i32 x = 0; x < outWidth; ++x) {
                    const i32 targetXp = targetX + x;

                    if (targetXp < 0 || targetXp >= width) {
                        continue;
                    }

                    const i32 sx0 = static_cast<i32>(static_cast<f32>(x) / scale);
                    i32 sx1 = static_cast<i32>(static_cast<f32>(x + 1) / scale);

                    if (sx1 <= sx0) {
                        sx1 = sx0 + 1;
                    }
                    if (sx1 > srcWidth) {
                        sx1 = srcWidth;
                    }

                    u32 blue = 0;
                    u32 green = 0;
                    u32 red = 0;
                    u32 alpha = 0;
                    u32 count = 0;

                    for (i32 sy = sy0; sy < sy1; ++sy) {
                        const u8* row = src + static_cast<size_t>(sy) * static_cast<size_t>(pitch);

                        for (i32 sx = sx0; sx < sx1; ++sx) {
                            const u8* pixel = row + static_cast<size_t>(sx) * 4u;

                            blue += pixel[0];
                            green += pixel[1];
                            red += pixel[2];
                            alpha += pixel[3];
                            ++count;
                        }
                    }

                    if (count == 0) {
                        continue;
                    }

                    blue = (blue + count / 2u) / count;
                    green = (green + count / 2u) / count;
                    red = (red + count / 2u) / count;
                    alpha = (alpha + count / 2u) / count;

                    if (alpha == 0) {
                        continue;
                    }

                    u8* target = rgba + static_cast<size_t>(targetYp) * static_cast<size_t>(stride) + static_cast<size_t>(targetXp) * 4u;
                    const u32 keep = 255u - alpha;

                    target[0] = static_cast<u8>(red + (static_cast<u32>(target[0]) * keep + 127u) / 255u);
                    target[1] = static_cast<u8>(green + (static_cast<u32>(target[1]) * keep + 127u) / 255u);
                    target[2] = static_cast<u8>(blue + (static_cast<u32>(target[2]) * keep + 127u) / 255u);
                    target[3] = static_cast<u8>(alpha + (static_cast<u32>(target[3]) * keep + 127u) / 255u);
                }
            }
        }

        // The same scaled box, tinted with one color (a monochrome glyph inside
        // a color run).
        void blitGrayColorScaled(const u8* src, i32 srcWidth, i32 srcHeight, i32 pitch, f32 scale, i32 targetX, i32 targetY, Color color, u8* rgba, i32 width, i32 height, i32 stride) noexcept {
            if (src == nullptr || srcWidth <= 0 || srcHeight <= 0 || !(scale > 0.0f)) {
                return;
            }

            const i32 outWidth = srcWidth * scale > 1.0f ? static_cast<i32>(srcWidth * scale + 0.5f) : 1;
            const i32 outHeight = srcHeight * scale > 1.0f ? static_cast<i32>(srcHeight * scale + 0.5f) : 1;

            for (i32 y = 0; y < outHeight; ++y) {
                const i32 targetYp = targetY + y;

                if (targetYp < 0 || targetYp >= height) {
                    continue;
                }

                const i32 sy0 = static_cast<i32>(static_cast<f32>(y) / scale);
                i32 sy1 = static_cast<i32>(static_cast<f32>(y + 1) / scale);

                if (sy1 <= sy0) {
                    sy1 = sy0 + 1;
                }
                if (sy1 > srcHeight) {
                    sy1 = srcHeight;
                }

                for (i32 x = 0; x < outWidth; ++x) {
                    const i32 targetXp = targetX + x;

                    if (targetXp < 0 || targetXp >= width) {
                        continue;
                    }

                    const i32 sx0 = static_cast<i32>(static_cast<f32>(x) / scale);
                    i32 sx1 = static_cast<i32>(static_cast<f32>(x + 1) / scale);

                    if (sx1 <= sx0) {
                        sx1 = sx0 + 1;
                    }
                    if (sx1 > srcWidth) {
                        sx1 = srcWidth;
                    }

                    u32 sum = 0;
                    u32 count = 0;

                    for (i32 sy = sy0; sy < sy1; ++sy) {
                        const u8* row = src + static_cast<size_t>(sy) * static_cast<size_t>(pitch);

                        for (i32 sx = sx0; sx < sx1; ++sx) {
                            sum += row[sx];
                            ++count;
                        }
                    }

                    if (count == 0) {
                        continue;
                    }

                    const u32 coverage = (sum + count / 2u) / count;
                    const u32 alpha = (static_cast<u32>(color.a) * coverage + 127u) / 255u;

                    if (alpha == 0) {
                        continue;
                    }

                    u8* target = rgba + static_cast<size_t>(targetYp) * static_cast<size_t>(stride) + static_cast<size_t>(targetXp) * 4u;
                    const u32 keep = 255u - alpha;

                    target[0] = static_cast<u8>((static_cast<u32>(color.r) * alpha + 127u) / 255u + (static_cast<u32>(target[0]) * keep + 127u) / 255u);
                    target[1] = static_cast<u8>((static_cast<u32>(color.g) * alpha + 127u) / 255u + (static_cast<u32>(target[1]) * keep + 127u) / 255u);
                    target[2] = static_cast<u8>((static_cast<u32>(color.b) * alpha + 127u) / 255u + (static_cast<u32>(target[2]) * keep + 127u) / 255u);
                    target[3] = static_cast<u8>(alpha + (static_cast<u32>(target[3]) * keep + 127u) / 255u);
                }
            }
        }
#endif
    }

    u32 GlyphAtlas::hash(const Key& key) noexcept {
        u32 hash = 2166136261u;

        hash = (hash ^ key.font) * 16777619u;
        hash = (hash ^ key.size) * 16777619u;
        hash = (hash ^ key.dpi) * 16777619u;
        hash = (hash ^ key.codepoint) * 16777619u;
        return hash ^ (hash >> 15);
    }

    bool GlyphAtlas::find(const Key& key, Glyph& glyph) const noexcept {
        u32 index = hash(key) & (tableSize - 1);

        for (u32 probe = 0; probe < tableSize; ++probe) {
            const Slot& slot = slots_[index];

            if (!slot.used) {
                return false;
            }

            if (slot.key.font == key.font && slot.key.size == key.size && slot.key.dpi == key.dpi && slot.key.codepoint == key.codepoint) {
                glyph = slot.glyph;
                return true;
            }

            index = (index + 1) & (tableSize - 1);
        }

        return false;
    }

    const GlyphAtlas::Glyph* GlyphAtlas::add(const Key& key, i32 width, i32 height, i32 bearingX, i32 bearingY, f32 advance, const u8* pixels, i32 pitch) noexcept {
        if (width < 0 || height < 0) {
            return nullptr;
        }
        if (width > 0 && (pixels == nullptr || pitch < width)) {
            return nullptr;
        }

        const u32 bytes = static_cast<u32>(width) * static_cast<u32>(height);

        if (bytes > arenaBytes) {
            return nullptr;
        }

        // Bounded capacity: either whole-arena eviction, then insert the current
        // glyph. No per-glyph LRU, so the arena contents are a pure function of
        // the request order since the last clear.
        if (count_ >= glyphCapacity || used_ + bytes > arenaBytes) {
            clear();
        }

        const u32 offset = used_;

        for (i32 y = 0; y < height; ++y) {
            const u8* source = pixels + static_cast<size_t>(y) * static_cast<size_t>(pitch);
            u8* target = arena_ + static_cast<size_t>(offset) + static_cast<size_t>(y) * static_cast<size_t>(width);

            for (i32 x = 0; x < width; ++x) {
                target[x] = source[x];
            }
        }

        used_ += bytes;

        u32 index = hash(key) & (tableSize - 1);

        while (slots_[index].used) {
            index = (index + 1) & (tableSize - 1);
        }

        Slot& slot = slots_[index];
        slot.used = true;
        slot.key = key;
        slot.glyph = Glyph{width, height, bearingX, bearingY, advance, offset};
        ++count_;
        return &slot.glyph;
    }

    void GlyphAtlas::clear() noexcept {
        for (u32 i = 0; i < tableSize; ++i) {
            slots_[i].used = false;
        }

        count_ = 0;
        used_ = 0;
    }

    const u8* GlyphAtlas::pixels() const noexcept {
        return arena_;
    }

    u32 GlyphAtlas::size() const noexcept {
        return count_;
    }

    stl::StringView SdlTtfBackend::overrideFontPath() noexcept {
        const char* overridePath = getenv("CX_FONT_PATH");

        if (overridePath != nullptr && overridePath[0] != '\0') {
            return stl::StringView(overridePath);
        }

        return stl::StringView();
    }

    stl::StringView SdlTtfBackend::defaultFontPath() noexcept {
        const stl::StringView overridePath = overrideFontPath();

        if (!overridePath.empty()) {
            return overridePath;
        }

        // __FILE__ is the path the build passed to the compiler, so the default
        // finds the committed asset both from the checkout root and from a
        // linked worktree, without baking a working directory into the source.
        // The backend itself reads the embedded bytes; this path is how tools
        // and tests reach the committed file.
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

            static const char asset[] = "DejaVuSans.ttf";
            constexpr size_t assetLength = sizeof(asset) - 1;

            if (cut + assetLength < sizeof(buffer)) {
                for (size_t i = 0; i < cut; ++i) {
                    buffer[i] = static_cast<u8>(source[i]);
                }
                for (size_t i = 0; i < assetLength; ++i) {
                    buffer[cut + i] = static_cast<u8>(asset[i]);
                }

                length = cut + assetLength;
                buffer[length] = static_cast<u8>(0);
            } else {
                static const char fallback[] = "mol/text/sdl_ttf/DejaVuSans.ttf";

                length = sizeof(fallback) - 1;

                for (size_t i = 0; i < length; ++i) {
                    buffer[i] = static_cast<u8>(fallback[i]);
                }

                buffer[length] = static_cast<u8>(0);
            }

            built = true;
        }

        return stl::StringView(buffer, length);
    }
}

#if CX_SDL_TTF_COMPILED_IN
namespace cx {
    namespace {

        // FreeType 26.6 pixels to whole pixels, rounded up so a line box never
        // cuts the last row of a glyph.
        f32 ceilPixels(long value) noexcept {
            if (value <= 0) {
                return 0.0f;
            }

            return static_cast<f32>((value + 63) >> 6);
        }

        bool setFaceSize(FT_Face face, i32& currentSize26, i32& currentDpi, i32 size26, i32 dpi, f32& bitmapScale) noexcept {
            if (face == nullptr || size26 <= 0) {
                return false;
            }
            if (currentSize26 == size26 && currentDpi == dpi) {
                return true;
            }

            if (FT_Set_Char_Size(face, static_cast<FT_F26Dot6>(size26), 0, static_cast<FT_UInt>(dpi), 0) == 0) {
                bitmapScale = 1.0f;
                currentSize26 = size26;
                currentDpi = dpi;
                return true;
            }

            // A bitmap-only face (Noto Color Emoji's CBDT strikes) has no
            // scalable size: FreeType picks a strike and the backend scales the
            // bitmaps and advances to the requested size itself.
            if ((face->face_flags & FT_FACE_FLAG_SCALABLE) == 0 && face->num_fixed_sizes > 0) {
                const f32 wanted = static_cast<f32>(size26) / 64.0f;
                i32 best = 0;
                f32 bestDelta = -1.0f;

                for (i32 i = 0; i < face->num_fixed_sizes; ++i) {
                    const f32 height = static_cast<f32>(face->available_sizes[i].height);
                    const f32 delta = __builtin_fabsf(height - wanted);

                    if (bestDelta < 0.0f || delta < bestDelta) {
                        bestDelta = delta;
                        best = i;
                    }
                }

                if (FT_Select_Size(face, best) != 0) {
                    return false;
                }

                const f32 strike = static_cast<f32>(face->available_sizes[best].height);

                bitmapScale = strike > 0.0f ? wanted / strike : 1.0f;
                currentSize26 = size26;
                currentDpi = dpi;
                return true;
            }

            return false;
        }
    }

    // A cluster needs HarfBuzz when it is an emoji sequence: without GSUB the
    // parts would be drawn as separate glyphs (four people instead of a family,
    // two letters instead of a flag, a digit plus tofu instead of a keycap).
    bool needsEmojiShaping(stl::StringView text, size_t start, size_t end) noexcept {
        size_t position = start;

        while (position < end) {
            u32 codepoint = 0;
            const size_t bytes = decodeUtf8(text.data() + position, end - position, codepoint);

            if (bytes == 0) {
                break;
            }
            if (codepoint == 0xFE0Fu || codepoint == 0xFE0Eu || codepoint == 0x20E3u ||
                codepoint == 0x200Du || (codepoint >= 0x1F3FBu && codepoint <= 0x1F3FFu) ||
                (codepoint >= 0xE0020u && codepoint <= 0xE007Fu) ||
                (codepoint >= 0x1F1E6u && codepoint <= 0x1F1FFu)) {
                return true;
            }

            position += bytes;
        }

        return false;
    }

    struct SdlTtfBackend::Impl {
        FT_Library library = nullptr;
        FT_Face face = nullptr;
        TTF_Font* font = nullptr;
        // In-memory stream for the embedded bytes. Ownership stays here
        // (TTF_OpenFontIO is called with closeio = false), so a failed open
        // cannot double-close it and the stream outlives the font exactly.
        SDL_IOStream* stream = nullptr;
        GlyphAtlas atlas;
        GlyphAtlas subpixelAtlas;
        char path[maxPathBytes] = {};
        u32 fontId = 0;
        i32 dpi = 72;
        i32 baseSize26 = 16 * 64;
        i32 currentSize26 = 0;
        i32 currentDpi = 0;
        // Bitmap-only faces (CBDT color fonts) have no scalable size: the
        // requested size divided by the selected strike's size. 1 for a
        // scalable face.
        f32 bitmapScale = 1.0f;
        i32 stampSize26 = 0;
        bool stamped = false;
        bool ready = false;
#if CX_HB_COMPILED_IN
        // HarfBuzz view of the same FreeType face: only emoji sequences go
        // through it, so plain text keeps the FreeType-per-code-point metrics.
        hb_font_t* hbFont = nullptr;
#endif

        // lineAdvance() caches. Both are fixed open-addressed tables keyed by
        // the 26.6 size (the DPI is fixed per backend, so it needs no key), and
        // hold no pointers: the contents are a pure function of the requests
        // since the last clear, and a full table is cleared as a whole, so the
        // atlas-style determinism argument applies here too. An entry stores the
        // exact f32 the shaping path would accumulate, so a sum of cache hits is
        // bit-identical to shape().width.
        static constexpr u32 advanceCapacity = 1024;
        static constexpr u32 kernCapacity = 512;

        struct AdvanceEntry {
            bool used;
            i32 size26;
            u32 codepoint;
            f32 advance;
        };

        struct KernEntry {
            bool used;
            i32 size26;
            u32 left;
            u32 right;
            f32 kerning;
        };

        AdvanceEntry advances[advanceCapacity] = {};
        u32 advanceCount = 0;
        KernEntry kernings[kernCapacity] = {};
        u32 kernCount = 0;

        ~Impl() noexcept {
            if (font != nullptr) {
                TTF_CloseFont(font);
            }
            if (stream != nullptr) {
                SDL_CloseIO(stream);
            }
#if CX_HB_COMPILED_IN
            if (hbFont != nullptr) {
                hb_font_destroy(hbFont);
            }
#endif
            if (face != nullptr) {
                FT_Done_Face(face);
            }
            if (library != nullptr) {
                FT_Done_FreeType(library);
            }
        }

        i32 resolveSize26(f32 pixels) const noexcept {
            const i32 requested = size26FromPixels(pixels);
            return requested > 0 ? requested : baseSize26;
        }

        static u32 advanceHash(i32 size26, u32 codepoint) noexcept {
            u32 hash = 2166136261u;

            hash = (hash ^ static_cast<u32>(size26)) * 16777619u;
            hash = (hash ^ codepoint) * 16777619u;
            return hash ^ (hash >> 15);
        }

        static u32 kernHash(i32 size26, u32 left, u32 right) noexcept {
            u32 hash = 2166136261u;

            hash = (hash ^ static_cast<u32>(size26)) * 16777619u;
            hash = (hash ^ left) * 16777619u;
            hash = (hash ^ right) * 16777619u;
            return hash ^ (hash >> 15);
        }

        // Advance of one code point at `size26`, cached. The FreeType query is
        // exactly the one shape() uses, so the value is the shaped advance.
        f32 advanceOf(i32 size26, u32 codepoint) noexcept {
            if (advanceCount >= advanceCapacity) {
                for (u32 i = 0; i < advanceCapacity; ++i) {
                    advances[i].used = false;
                }

                advanceCount = 0;
            }

            u32 index = advanceHash(size26, codepoint) & (advanceCapacity - 1);

            while (advances[index].used) {
                if (advances[index].size26 == size26 && advances[index].codepoint == codepoint) {
                    return advances[index].advance;
                }

                index = (index + 1) & (advanceCapacity - 1);
            }

            const FT_UInt glyphIndex = FT_Get_Char_Index(face, codepoint);
            f32 advance = 0.0f;

            if (FT_Load_Glyph(face, glyphIndex, FT_LOAD_DEFAULT) == 0) {
                advance = static_cast<f32>(face->glyph->advance.x) / 64.0f;
            }

            advances[index].used = true;
            advances[index].size26 = size26;
            advances[index].codepoint = codepoint;
            advances[index].advance = advance;
            ++advanceCount;
            return advance;
        }

        // Kerning between two glyph indices at `size26`, cached; the query and
        // the 26.6 conversion match shape().
        f32 kerningOf(i32 size26, u32 left, u32 right) noexcept {
            if (kernCount >= kernCapacity) {
                for (u32 i = 0; i < kernCapacity; ++i) {
                    kernings[i].used = false;
                }

                kernCount = 0;
            }

            u32 index = kernHash(size26, left, right) & (kernCapacity - 1);

            while (kernings[index].used) {
                if (kernings[index].size26 == size26 && kernings[index].left == left && kernings[index].right == right) {
                    return kernings[index].kerning;
                }

                index = (index + 1) & (kernCapacity - 1);
            }

            FT_Vector vector{};
            f32 kerning = 0.0f;

            if (FT_Get_Kerning(face, static_cast<FT_UInt>(left), static_cast<FT_UInt>(right), FT_KERNING_UNFITTED, &vector) == 0) {
                kerning = static_cast<f32>(vector.x) / 64.0f;
            }

            kernings[index].used = true;
            kernings[index].size26 = size26;
            kernings[index].left = left;
            kernings[index].right = right;
            kernings[index].kerning = kerning;
            ++kernCount;
            return kerning;
        }

        bool init(stl::StringView fontPath, FontBlob blob, f32 pixelSize, i32 resolution) noexcept {
            // An empty path selects the supplied blob: for the default
            // constructors it is the embedded DejaVu bytes, and for the blob
            // constructor it is the app's face. Both live in static storage for
            // the whole process, which is exactly the lifetime
            // FT_New_Memory_Face and SDL_IOFromConstMem require. A non-empty path
            // is the CX_FONT_PATH / explicit-constructor experiment.
            const bool fromFile = !fontPath.empty();

            if (fromFile && !copyPath(fontPath, path, sizeof(path))) {
                return false;
            }

            dpi = resolution < 1 ? 72 : clampInt(resolution, 1, 1000);

            const i32 requested = size26FromPixels(pixelSize);
            baseSize26 = requested > 0 ? requested : 16 * 64;

            if (FT_Init_FreeType(&library) != 0) {
                library = nullptr;
                return false;
            }

            // ClearType-style five-tap LCD filter; the default FreeType filter
            // is the same weight set, set explicitly so a host library built
            // with another default still renders comparable subpixel fringes.
            FT_Library_SetLcdFilter(library, FT_LCD_FILTER_DEFAULT);

            if (fromFile) {
                if (FT_New_Face(library, path, 0, &face) != 0) {
                    face = nullptr;
                    return false;
                }
            } else {
                if (blob.data == nullptr || blob.size == 0) {
                    return false;
                }
                if (FT_New_Memory_Face(library, reinterpret_cast<const FT_Byte*>(blob.data), static_cast<FT_Long>(blob.size), 0, &face) != 0) {
                    face = nullptr;
                    return false;
                }
            }

            // A scalable face serves every size. A color face with bitmap
            // strikes only (Noto Color Emoji) is still useful: it renders emoji
            // at its nearest strike, which is what the fallback face is for.
            if ((face->face_flags & FT_FACE_FLAG_SCALABLE) == 0) {
                if (!FT_HAS_COLOR(face) || face->num_fixed_sizes == 0) {
                    return false;
                }
            }

            // SDL_ttf opens the same bytes through its own loader; a face its
            // parser rejects is not served even when FreeType was more lenient.
            // The handle is kept as the backend's SDL_ttf ownership; FreeType
            // renders because it exposes A8 buffers and 26.6 metrics directly.
            if (fromFile) {
                font = TTF_OpenFont(path, static_cast<float>(baseSize26) / 64.0f);
            } else {
                stream = SDL_IOFromConstMem(blob.data, blob.size);

                if (stream == nullptr) {
                    return false;
                }

                font = TTF_OpenFontIO(stream, false, static_cast<float>(baseSize26) / 64.0f);
            }

            if (font == nullptr) {
                return false;
            }

            if (fromFile) {
                size_t pathLength = 0;

                while (path[pathLength] != '\0') {
                    ++pathLength;
                }

                fontId = hashBytes(reinterpret_cast<const u8*>(path), pathLength);
            } else {
                // Identity is the font bytes: two backends over the embedded font
                // share atlas entries, and an experiment file holding a different
                // face can never collide with them.
                fontId = hashBytes(blob.data, blob.size);
            }

            if (!setFaceSize(face, currentSize26, currentDpi, baseSize26, dpi, bitmapScale)) {
                return false;
            }

#if CX_HB_COMPILED_IN
            hbFont = hb_ft_font_create_referenced(face);

            if (hbFont == nullptr) {
                return false;
            }
#endif

            ready = true;
            return true;
        }

#if CX_HB_COMPILED_IN
        // Shapes one emoji cluster and appends its glyphs. Advances come from
        // HarfBuzz in 26.6 pixels (the scale is the requested size), so a
        // shaped flag or keycap lays out at the same em size as the text.
        bool shapeEmojiCluster(stl::StringView text, size_t start, size_t end, i32 size26, f32& pen, Glyph* glyphs, size_t capacity, size_t& total) noexcept {
            if (hbFont == nullptr) {
                return false;
            }

            hb_buffer_t* buffer = hb_buffer_create();

            if (buffer == nullptr) {
                return false;
            }

            hb_buffer_add_utf8(buffer, reinterpret_cast<const char*>(text.data() + start), static_cast<int>(end - start), 0, static_cast<int>(end - start));
            hb_buffer_set_direction(buffer, HB_DIRECTION_LTR);
            hb_buffer_guess_segment_properties(buffer);

            hb_font_set_scale(hbFont, size26, size26);
            hb_shape(hbFont, buffer, nullptr, 0);

            unsigned int count = 0;
            const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
            const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);

            if (count == 0) {
                hb_buffer_destroy(buffer);
                return false;
            }

            u32 base = 0;

            decodeUtf8(text.data() + start, end - start, base);

            // A bitmap-only face (Noto Color Emoji) has no unitsPerEm, so
            // HarfBuzz reports advances in the selected strike's 26.6 pixels;
            // bitmapScale brings them to the requested em size. A scalable face
            // answers in the requested size already (bitmapScale is 1).
            const f32 scale = bitmapScale;
            f32 originX = pen;

            for (unsigned int i = 0; i < count; ++i) {
                const f32 advance = static_cast<f32>(positions[i].x_advance) / 64.0f * scale;
                const f32 offsetX = static_cast<f32>(positions[i].x_offset) / 64.0f * scale;

                if (glyphs != nullptr && total < capacity) {
                    // The shaped glyph id is the identity: rasterize() loads it
                    // directly, and the atlas is keyed by it.
                    glyphs[total] = Glyph{base, static_cast<u32>(start), static_cast<u32>(start), originX + offsetX, advance, infos[i].codepoint};
                }

                originX += advance;
                ++total;
            }

            pen = originX;

            hb_buffer_destroy(buffer);

            return true;
        }
#endif

        TextMetrics metricsFor(TextStyle style) noexcept {
            TextMetrics result{0.0f, 0.0f, 0.0f, 0.0f};

            if (!ready || !setFaceSize(face, currentSize26, currentDpi, resolveSize26(style.size), dpi, bitmapScale)) {
                return result;
            }

            result.ascent = ceilPixels(face->size->metrics.ascender) * bitmapScale;
            result.descent = ceilPixels(-face->size->metrics.descender) * bitmapScale;
            result.lineHeight = ceilPixels(face->size->metrics.height) * bitmapScale;

            // Nominal advance: the advance of 'M'. breakLines() no longer
            // reads it (it measures through lineAdvance()), so this stays a
            // representative single-line-box value for callers that only want a
            // per-character estimate.
            const FT_UInt index = FT_Get_Char_Index(face, 'M');

            if (index != 0 && FT_Load_Glyph(face, index, FT_LOAD_DEFAULT) == 0) {
                result.advance = static_cast<f32>(face->glyph->advance.x) / 64.0f * bitmapScale;
            }

            return result;
        }
    };

    bool SdlTtfBackend::available() noexcept {
        // One process-wide probe: TTF_Init stays active for the fonts this
        // backend opens, and the FreeType library used by the probe is released
        // immediately. No branch calls exit().
        static const bool initialized = []() noexcept -> bool {
            if (!TTF_Init()) {
                return false;
            }

            FT_Library probe = nullptr;

            if (FT_Init_FreeType(&probe) != 0) {
                return false;
            }

            FT_Done_FreeType(probe);
            return true;
        }();

        return initialized;
    }

    SdlTtfBackend::SdlTtfBackend(stl::StringView fontPath, f32 pixelSize, i32 dpi) noexcept
        : SdlTtfBackend(OwnPool{}, fontPath, pixelSize, dpi) {
    }

    SdlTtfBackend::SdlTtfBackend(OwnPool, stl::StringView fontPath, f32 pixelSize, i32 dpi) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init(fontPath, embeddedDejaVuSans(), pixelSize, dpi);
    }

    SdlTtfBackend::SdlTtfBackend(stl::ObjPool* pool, stl::StringView fontPath, f32 pixelSize, i32 dpi) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init(fontPath, embeddedDejaVuSans(), pixelSize, dpi);
    }

    SdlTtfBackend::SdlTtfBackend(FontBlob blob, f32 pixelSize, i32 dpi) noexcept
        : SdlTtfBackend(OwnPool{}, blob, pixelSize, dpi) {
    }

    SdlTtfBackend::SdlTtfBackend(OwnPool, FontBlob blob, f32 pixelSize, i32 dpi) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init(stl::StringView(), blob, pixelSize, dpi);
    }

    SdlTtfBackend::SdlTtfBackend(stl::ObjPool* pool, FontBlob blob, f32 pixelSize, i32 dpi) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init(stl::StringView(), blob, pixelSize, dpi);
    }

    void SdlTtfBackend::init(stl::StringView fontPath, FontBlob blob, f32 pixelSize, i32 dpi) noexcept {
        if (!available()) {
            return;
        }

        impl_ = new (pool_->allocate(sizeof(Impl))) Impl();

        // A failed init keeps the backend inert, but the impl was still
        // constructed: run its destructor so any FreeType state acquired
        // before the failure is released.
        if (!impl_->init(fontPath, blob, pixelSize, dpi)) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    SdlTtfBackend::~SdlTtfBackend() noexcept {
        // The implementation owns the FreeType face and the SDL_ttf font; its
        // destructor runs here, while they can still be released.
        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    bool SdlTtfBackend::valid() const noexcept {
        return impl_ != nullptr && impl_->ready;
    }

    u32 SdlTtfBackend::atlasGlyphs() const noexcept {
        return impl_ == nullptr ? 0 : impl_->atlas.size();
    }

    u32 SdlTtfBackend::atlasCapacity() const noexcept {
        return GlyphAtlas::capacity();
    }

    bool SdlTtfBackend::match(stl::StringView family) const noexcept {
        if (!valid()) {
            return false;
        }
        if (family.empty()) {
            return true;
        }

        return equalsAsciiIgnoreCase(family, "dejavu sans") || equalsAsciiIgnoreCase(family, "dejavusans") || equalsAsciiIgnoreCase(family, "sans-serif") || equalsAsciiIgnoreCase(family, "sans") || equalsAsciiIgnoreCase(family, "default");
    }

    ShapedText SdlTtfBackend::shape(stl::StringView text, TextStyle style, Glyph* glyphs, size_t capacity) const noexcept {
        ShapedText shaped{glyphs, 0, 0.0f, 0.0f, 0.0f, 0, false};

        if (impl_ == nullptr || !impl_->ready) {
            return shaped;
        }

        Impl& impl = *impl_;
        const i32 size26 = impl.resolveSize26(style.size);

        if (!setFaceSize(impl.face, impl.currentSize26, impl.currentDpi, size26, impl.dpi, impl.bitmapScale)) {
            return shaped;
        }

        // TextBackend::rasterize carries no style, so remember the size of the
        // most recent shape. shape() and rasterize() are paired on one backend;
        // the M1 raster-text path does exactly that.
        impl.stampSize26 = size26;
        impl.stamped = true;

        shaped.ascent = ceilPixels(impl.face->size->metrics.ascender) * impl.bitmapScale;
        shaped.descent = ceilPixels(-impl.face->size->metrics.descender) * impl.bitmapScale;

        const size_t length = text.length();
        size_t offset = 0;
        size_t total = 0;
        f32 pen = 0.0f;
        FT_UInt previous = 0;
        bool havePrevious = false;
        u32 clusterStart = 0;
        u32 previousOffset = 0;
        bool clusterOpen = false;

        while (offset < length) {
            const size_t clusterEnd = nextClusterBoundary(text, static_cast<u32>(offset));

#if CX_HB_COMPILED_IN
            if (needsEmojiShaping(text, offset, clusterEnd) && impl.shapeEmojiCluster(text, offset, clusterEnd, size26, pen, glyphs, capacity, total)) {
                // A shaped cluster is one unit: no kerning across it, and the
                // per-code-point bookkeeping starts over after it.
                havePrevious = false;
                clusterOpen = false;
                offset = clusterEnd;
                continue;
            }
#endif

            u32 codepoint = 0;
            const size_t bytes = decodeUtf8(text.data() + offset, length - offset, codepoint);
            const FT_UInt index = FT_Get_Char_Index(impl.face, codepoint);

            // A base and its marks are one editing cluster, so bidiGlyphs can
            // keep them together while reordering the line. nextClusterBoundary
            // is the public cluster seam; previousOffset is always a code point
            // start, so equality means this code point starts a new cluster.
            if (!clusterOpen || nextClusterBoundary(text, previousOffset) <= offset) {
                clusterStart = static_cast<u32>(offset);
                clusterOpen = true;
            }
            previousOffset = static_cast<u32>(offset);

            if (havePrevious && impl.bitmapScale == 1.0f) {
                FT_Vector kerning{};

                if (FT_Get_Kerning(impl.face, previous, index, FT_KERNING_UNFITTED, &kerning) == 0) {
                    pen += static_cast<f32>(kerning.x) / 64.0f;
                }
            }

            f32 advance = 0.0f;

            if (FT_Load_Glyph(impl.face, index, FT_LOAD_DEFAULT) == 0) {
                // A bitmap strike reports its advance in strike pixels; the
                // backend lays out at the requested em size.
                advance = static_cast<f32>(impl.face->glyph->advance.x) / 64.0f * impl.bitmapScale;
            }

            if (glyphs != nullptr && total < capacity) {
                // No shaper: advances come from FreeType per code point (plus
                // kerning), so the shaped glyph id stays noGlyphId and the ink
                // is the isolated form. This backend keeps its pre-B4 result.
                glyphs[total] = Glyph{codepoint, static_cast<u32>(offset), clusterStart, pen, advance};
            }

            pen += advance;
            previous = index;
            havePrevious = true;
            offset += bytes;
            ++total;
        }

        shaped.width = pen;
        shaped.clusters = total;

        // A color face (Noto Color Emoji, Segoe UI Emoji via FreeType) paints
        // palette/bitmap glyphs; the raster module then takes the RGBA path.
        if (FT_HAS_COLOR(impl.face)) {
            shaped.colorGlyphs = total;
        }

        if (glyphs != nullptr) {
            shaped.count = capacity < total ? capacity : total;
        }

        shaped.truncated = shaped.count < total;

        // No shaper and no bidi in FreeType: run the mol/text line algorithm so
        // mixed runs are visual, odd-level punctuation is mirrored (the ink is
        // loaded from the mirrored codepoint) and every glyph carries its level.
        // A truncated buffer is reordered as far as it was filled.
        if (shaped.count > 0) {
            bidiGlyphs(glyphs, shaped.count, bidiParagraphLevel(text));
        }

        return shaped;
    }

    f32 SdlTtfBackend::lineAdvance(stl::StringView text, TextStyle style) const noexcept {
        if (impl_ == nullptr || !impl_->ready) {
            return 0.0f;
        }

        Impl& impl = *impl_;
        const i32 size26 = impl.resolveSize26(style.size);

        if (!setFaceSize(impl.face, impl.currentSize26, impl.currentDpi, size26, impl.dpi, impl.bitmapScale)) {
            return 0.0f;
        }

        // Same accumulation order as shape(): kerning of the previous pair,
        // then the glyph advance. That makes the total bit-identical to
        // shape(text).width for the same style instead of a second, slightly
        // different sum.
        const size_t length = text.length();
        size_t offset = 0;
        f32 pen = 0.0f;
        u32 previous = 0;
        bool havePrevious = false;

        while (offset < length) {
            u32 codepoint = 0;
            const size_t bytes = decodeUtf8(text.data() + offset, length - offset, codepoint);
            const u32 index = static_cast<u32>(FT_Get_Char_Index(impl.face, codepoint));

            if (havePrevious) {
                pen += impl.kerningOf(size26, previous, index);
            }

            pen += impl.advanceOf(size26, codepoint) * impl.bitmapScale;
            previous = index;
            havePrevious = true;
            offset += bytes;
        }

        return pen;
    }

    bool SdlTtfBackend::rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
        if (mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.glyphs == nullptr || shaped.count == 0) {
            return false;
        }

        for (i32 y = 0; y < height; ++y) {
            u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = 0; x < width; ++x) {
                row[x] = static_cast<u8>(0);
            }
        }

        if (impl_ == nullptr || !impl_->ready) {
            return false;
        }

        Impl& impl = *impl_;
        const i32 size26 = impl.stamped ? impl.stampSize26 : impl.baseSize26;

        if (!setFaceSize(impl.face, impl.currentSize26, impl.currentDpi, size26, impl.dpi, impl.bitmapScale)) {
            return false;
        }

        const i32 baseline = roundToI32(origin.y + shaped.ascent);
        const i32 originX = roundToI32(origin.x);

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];
            // Ink is keyed and loaded by the FreeType glyph index: a plain code
            // point maps through the cmap, a HarfBuzz-shaped sequence already
            // carries the final index (a flag or a keycap ligature). An id from a
            // foreign face would be meaningless here (see the face pairing rule
            // in text.h).
            const FT_UInt index = glyph.glyph != noGlyphId ? static_cast<FT_UInt>(glyph.glyph) : FT_Get_Char_Index(impl.face, glyph.codepoint);
            const GlyphAtlas::Key key{impl.fontId, static_cast<u32>(size26), static_cast<u32>(impl.dpi), static_cast<u32>(index)};
            const i32 targetX = originX + roundToI32(glyph.x);
            GlyphAtlas::Glyph cached{};

            const f32 scale = impl.bitmapScale;

            if (impl.atlas.find(key, cached)) {
                const GlyphMask cachedMask{impl.atlas.pixels() + cached.offset, cached.width, cached.height, cached.width};

                if (scale == 1.0f) {
                    blitGlyph(cachedMask, targetX + cached.bearingX, baseline - cached.bearingY, mask, width, height, stride);
                } else {
                    blitGlyphScaled(cachedMask, scale, targetX + roundToI32(static_cast<f32>(cached.bearingX) * scale), baseline - roundToI32(static_cast<f32>(cached.bearingY) * scale), mask, width, height, stride);
                }
                continue;
            }

            if (FT_Load_Glyph(impl.face, index, FT_LOAD_RENDER) != 0) {
                continue;
            }

            const FT_GlyphSlot slot = impl.face->glyph;
            const FT_Bitmap& bitmap = slot->bitmap;

            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.pitch < 0) {
                continue;
            }

            const i32 glyphWidth = static_cast<i32>(bitmap.width);
            const i32 glyphHeight = static_cast<i32>(bitmap.rows);
            const i32 bearingX = slot->bitmap_left;
            const i32 bearingY = slot->bitmap_top;
            const f32 advance = static_cast<f32>(slot->advance.x) / 64.0f;
            const u8* pixels = reinterpret_cast<const u8*>(bitmap.buffer);

            const GlyphAtlas::Glyph* added = impl.atlas.add(key, glyphWidth, glyphHeight, bearingX, bearingY, advance, pixels, bitmap.pitch);

            if (added != nullptr) {
                const GlyphMask addedMask{impl.atlas.pixels() + added->offset, added->width, added->height, added->width};

                if (scale == 1.0f) {
                    blitGlyph(addedMask, targetX + added->bearingX, baseline - added->bearingY, mask, width, height, stride);
                } else {
                    blitGlyphScaled(addedMask, scale, targetX + roundToI32(static_cast<f32>(added->bearingX) * scale), baseline - roundToI32(static_cast<f32>(added->bearingY) * scale), mask, width, height, stride);
                }
            } else {
                // Too large for the atlas budget: blit the FreeType bitmap
                // directly so rasterize still succeeds without caching.
                const GlyphMask directMask{pixels, glyphWidth, glyphHeight, bitmap.pitch};

                if (scale == 1.0f) {
                    blitGlyph(directMask, targetX + bearingX, baseline - bearingY, mask, width, height, stride);
                } else {
                    blitGlyphScaled(directMask, scale, targetX + roundToI32(static_cast<f32>(bearingX) * scale), baseline - roundToI32(static_cast<f32>(bearingY) * scale), mask, width, height, stride);
                }
            }
        }

        return true;
    }

    bool SdlTtfBackend::rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
        if (mask == nullptr || width <= 0 || height <= 0 || stride < width * 3 || shaped.glyphs == nullptr || shaped.count == 0) {
            return false;
        }

        for (i32 y = 0; y < height; ++y) {
            u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = 0; x < width * 3; ++x) {
                row[x] = static_cast<u8>(0);
            }
        }

        if (impl_ == nullptr || !impl_->ready) {
            return false;
        }

        Impl& impl = *impl_;
        const i32 size26 = impl.stamped ? impl.stampSize26 : impl.baseSize26;

        if (!setFaceSize(impl.face, impl.currentSize26, impl.currentDpi, size26, impl.dpi, impl.bitmapScale)) {
            return false;
        }
        if (impl.bitmapScale != 1.0f) {
            return false;
        }

        const i32 baseline = roundToI32(origin.y + shaped.ascent);
        const i32 originX = roundToI32(origin.x);

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];
            const FT_UInt index = glyph.glyph != noGlyphId ? static_cast<FT_UInt>(glyph.glyph) : FT_Get_Char_Index(impl.face, glyph.codepoint);
            const GlyphAtlas::Key key{impl.fontId, static_cast<u32>(size26), static_cast<u32>(impl.dpi), static_cast<u32>(index)};
            const i32 targetX = originX + roundToI32(glyph.x);
            GlyphAtlas::Glyph cached{};

            if (impl.subpixelAtlas.find(key, cached)) {
                const i32 pixelWidth = cached.width / 3;

                if (pixelWidth > 0) {
                    blitSubpixelGlyph(impl.subpixelAtlas.pixels() + cached.offset, pixelWidth, cached.height, cached.width, targetX + cached.bearingX, baseline - cached.bearingY, mask, width, height, stride);
                }
                continue;
            }

            if (FT_Load_Glyph(impl.face, index, FT_LOAD_TARGET_LCD | FT_LOAD_RENDER) != 0) {
                continue;
            }

            const FT_GlyphSlot slot = impl.face->glyph;
            const FT_Bitmap& bitmap = slot->bitmap;

            if (bitmap.rows == 0 || bitmap.width == 0) {
                continue;
            }
            if (bitmap.pixel_mode != FT_PIXEL_MODE_LCD || bitmap.pitch < 0 || bitmap.buffer == nullptr) {
                return false;
            }

            const i32 byteWidth = static_cast<i32>(bitmap.width);

            if (byteWidth <= 0 || byteWidth % 3 != 0 || bitmap.pitch < byteWidth) {
                return false;
            }

            const i32 glyphHeight = static_cast<i32>(bitmap.rows);
            const i32 bearingX = slot->bitmap_left;
            const i32 bearingY = slot->bitmap_top;
            const f32 advance = static_cast<f32>(slot->advance.x) / 64.0f;
            const u8* pixels = reinterpret_cast<const u8*>(bitmap.buffer);

            const GlyphAtlas::Glyph* added = impl.subpixelAtlas.add(key, byteWidth, glyphHeight, bearingX, bearingY, advance, pixels, bitmap.pitch);

            if (added != nullptr) {
                const i32 pixelWidth = added->width / 3;

                if (pixelWidth > 0) {
                    blitSubpixelGlyph(impl.subpixelAtlas.pixels() + added->offset, pixelWidth, added->height, added->width, targetX + added->bearingX, baseline - added->bearingY, mask, width, height, stride);
                }
            } else {
                blitSubpixelGlyph(pixels, byteWidth / 3, glyphHeight, bitmap.pitch, targetX + bearingX, baseline - bearingY, mask, width, height, stride);
            }
        }

        return true;
    }

    bool SdlTtfBackend::covers(u32 codepoint) const noexcept {
        if (impl_ == nullptr || !impl_->ready) {
            return false;
        }

        return FT_Get_Char_Index(impl_->face, codepoint) != 0;
    }

    bool SdlTtfBackend::hasColor() const noexcept {
        return impl_ != nullptr && impl_->ready && FT_HAS_COLOR(impl_->face) != 0;
    }

    // Color text: FreeType hands back a premultiplied BGRA bitmap for a color
    // glyph (CBDT/CBLC or COLR layers, FT_LOAD_COLOR renders both), and a plain
    // A8 mask for a monochrome glyph of the same run, which is tinted here. The
    // output is premultiplied RGBA8, the buffer raster.cpp blends.
    bool SdlTtfBackend::rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept {
        if (rgba == nullptr || width <= 0 || height <= 0 || stride < width * 4 || shaped.glyphs == nullptr || shaped.count == 0) {
            return false;
        }

        for (i32 y = 0; y < height; ++y) {
            u8* row = rgba + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = 0; x < width * 4; ++x) {
                row[x] = 0;
            }
        }

        if (impl_ == nullptr || !impl_->ready) {
            return false;
        }

        Impl& impl = *impl_;
        const i32 size26 = impl.stamped ? impl.stampSize26 : impl.baseSize26;

        if (!setFaceSize(impl.face, impl.currentSize26, impl.currentDpi, size26, impl.dpi, impl.bitmapScale)) {
            return false;
        }

        const i32 baseline = roundToI32(origin.y + shaped.ascent);
        const i32 originX = roundToI32(origin.x);

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];
            const FT_UInt index = glyph.glyph != noGlyphId ? static_cast<FT_UInt>(glyph.glyph) : FT_Get_Char_Index(impl.face, glyph.codepoint);

            if (index == 0) {
                continue;
            }

            // FT_LOAD_COLOR turns a color glyph into a BGRA bitmap and leaves a
            // monochrome glyph as an ordinary gray one.
            if (FT_Load_Glyph(impl.face, index, FT_LOAD_COLOR | FT_LOAD_RENDER) != 0) {
                continue;
            }

            const FT_GlyphSlot slot = impl.face->glyph;
            const FT_Bitmap& bitmap = slot->bitmap;

            if (bitmap.pitch < 0 || bitmap.buffer == nullptr) {
                continue;
            }

            const u8* pixels = reinterpret_cast<const u8*>(bitmap.buffer);

            const f32 scale = impl.bitmapScale;
            const i32 scaledLeft = originX + roundToI32(glyph.x) + roundToI32(static_cast<f32>(slot->bitmap_left) * scale);
            const i32 scaledTop = baseline - roundToI32(static_cast<f32>(slot->bitmap_top) * scale);

            if (bitmap.pixel_mode == FT_PIXEL_MODE_BGRA && bitmap.pitch >= static_cast<int>(bitmap.width) * 4) {
                blitColorScaled(pixels, static_cast<i32>(bitmap.width), static_cast<i32>(bitmap.rows), bitmap.pitch, scale, scaledLeft, scaledTop, rgba, width, height, stride);
                continue;
            }

            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) {
                continue;
            }

            blitGrayColorScaled(pixels, static_cast<i32>(bitmap.width), static_cast<i32>(bitmap.rows), bitmap.pitch, scale, scaledLeft, scaledTop, textColor, rgba, width, height, stride);
        }

        return true;
    }

    TextMetrics SdlTtfBackend::metrics(TextStyle style) const noexcept {
        if (impl_ == nullptr) {
            return TextMetrics{0.0f, 0.0f, 0.0f, 0.0f};
        }

        return impl_->metricsFor(style);
    }
}
#else
namespace cx {
    bool SdlTtfBackend::available() noexcept {
        return false;
    }

    SdlTtfBackend::SdlTtfBackend(stl::StringView, f32, i32) noexcept
        : impl_(nullptr) {
    }

    SdlTtfBackend::SdlTtfBackend(FontBlob, f32, i32) noexcept
        : impl_(nullptr) {
    }

    SdlTtfBackend::SdlTtfBackend(stl::ObjPool*, FontBlob, f32, i32) noexcept
        : impl_(nullptr) {
    }

    SdlTtfBackend::~SdlTtfBackend() noexcept {
    }

    bool SdlTtfBackend::valid() const noexcept {
        return false;
    }

    u32 SdlTtfBackend::atlasGlyphs() const noexcept {
        return 0;
    }

    u32 SdlTtfBackend::atlasCapacity() const noexcept {
        return GlyphAtlas::capacity();
    }

    bool SdlTtfBackend::match(stl::StringView) const noexcept {
        return false;
    }

    ShapedText SdlTtfBackend::shape(stl::StringView, TextStyle, Glyph* glyphs, size_t) const noexcept {
        ShapedText shaped{glyphs, 0, 0.0f, 0.0f, 0.0f, 0, false};

        return shaped;
    }

    bool SdlTtfBackend::rasterize(const ShapedText&, Point, u8*, i32, i32, i32) const noexcept {
        return false;
    }

    f32 SdlTtfBackend::lineAdvance(stl::StringView, TextStyle) const noexcept {
        return 0.0f;
    }

    TextMetrics SdlTtfBackend::metrics(TextStyle) const noexcept {
        return TextMetrics{0.0f, 0.0f, 0.0f, 0.0f};
    }

    bool SdlTtfBackend::covers(u32) const noexcept {
        return false;
    }

    bool SdlTtfBackend::hasColor() const noexcept {
        return false;
    }

    bool SdlTtfBackend::rasterizeColor(const ShapedText&, Point, Color, u8*, i32, i32, i32) const noexcept {
        return false;
    }
}
#endif
