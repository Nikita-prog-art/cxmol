#pragma once

#include <std/mem/obj_pool.h>

#include <mol/text/text.h>

#include <std/str/view.h>
#include <std/sys/types.h>

// Compile-time capability of the real backend. It requires both SDL_ttf and
// FreeType headers, because the backend validates the font through SDL_ttf and
// reads A8 glyph coverage through FreeType. A build without either (the Windows
// cross build) still compiles: every method degrades to an inert backend.
#if defined(__has_include)
    #if __has_include(<SDL3_ttf/SDL_ttf.h>) && __has_include(<ft2build.h>)
        #define CX_SDL_TTF_COMPILED_IN 1
    #else
        #define CX_SDL_TTF_COMPILED_IN 0
    #endif
#else
    #define CX_SDL_TTF_COMPILED_IN 0
#endif

namespace cx {
    // True when SdlTtfBackend has a real implementation in this build. Tests
    // compare SdlTtfBackend::available() against it; available() additionally
    // probes the runtime libraries once, so it is false only when SDL_ttf or
    // FreeType fails to initialize on this host.
    inline constexpr bool sdlTtfCompiledIn = CX_SDL_TTF_COMPILED_IN != 0;

    //
    // Key = (font identity, pixel size, dpi, codepoint). Font identity is an
    // FNV-1a hash of the font path; pixel size is 1/64 px (the FreeType 26.6
    // size), so two styles that round to the same size share entries.
    //
    // Storage is one bump arena of tight, row-major A8 glyph images plus an
    // open-addressed key table. Packing is a pure function of the order glyphs
    // are first requested, which makes offsets deterministic; there are no
    // pointers, hash seeds or addresses in the result. The atlas never
    // allocates: both arrays are members, so after the first request of a
    // glyph the backend only copies cached bytes.
    //
    // Capacity is bounded: glyphCapacity entries and arenaBytes of coverage.
    // A glyph larger than the whole arena is not cached (the backend blits it
    // straight from FreeType). When either limit is reached the arena is
    // cleared as a whole and refilled from the current request: eviction is
    // all-or-nothing rather than LRU, so it stays deterministic and needs no
    // per-glyph bookkeeping. A backend therefore measures at most
    // glyphCapacity glyphs and caches at most arenaBytes of coverage.
    class GlyphAtlas {
    public:
        static constexpr u32 glyphCapacity = 1024;
        static constexpr u32 arenaBytes = 512u * 1024u;
        static constexpr u32 tableSize = glyphCapacity * 2;

        struct Key {
            u32 font;
            u32 size;
            u32 dpi;
            u32 codepoint;
        };

        struct Glyph {
            i32 width;
            i32 height;
            i32 bearingX;
            i32 bearingY;
            f32 advance;
            u32 offset; // byte offset into pixels()
        };

        // Looks `key` up. Returns false and leaves `glyph` untouched on a miss.
        bool find(const Key& key, Glyph& glyph) const noexcept;

        // Caches one glyph, evicting everything when the table or arena is full.
        // `pixels` is `height` rows of `width` A8 bytes with pitch >= width;
        // zero-sized glyphs are cached without consuming arena bytes. Returns
        // null when the glyph alone cannot fit the arena or the input is
        // malformed, in which case the caller must blit it directly.
        const Glyph* add(const Key& key, i32 width, i32 height, i32 bearingX, i32 bearingY, f32 advance, const u8* pixels, i32 pitch) noexcept;

        // Drops every entry. Offsets restart at zero, so a cleared atlas packs
        // in exactly the same order as a freshly constructed one.
        void clear() noexcept;

        const u8* pixels() const noexcept;

        u32 size() const noexcept;

        static constexpr u32 capacity() noexcept {
            return glyphCapacity;
        }

    private:
        struct Slot {
            bool used;
            Key key;
            Glyph glyph;
        };

        static u32 hash(const Key& key) noexcept;

        Slot slots_[tableSize]{};
        u8 arena_[arenaBytes]{};
        u32 count_ = 0;
        u32 used_ = 0;
    };

    // The real text backend: SDL_ttf opens and validates the font, FreeType
    // produces A8 coverage and 26.6 advances. No SDL or FreeType error path
    // exits the process; a backend that cannot load its font reports
    // valid() == false and every query degrades to an empty/zero/false result.
    //
    // The font is embedded in libmol: `embeddedDejaVuSans()` holds the committed
    // DejaVuSans.ttf byte for byte (generated at build time by
    // tools/embed_font.py), so the default backend needs no file and a copied
    // binary has text. A file is opened only for an explicit constructor path or
    // when the CX_FONT_PATH experiment knob is set.
    class SdlTtfBackend final: public TextBackend {
    public:
        // The CX_FONT_PATH experiment knob: the file the default constructor
        // reads instead of the embedded bytes, or empty when it is not set. Read
        // on every call, so a test can point at a fixture without rebuilding.
        static stl::StringView overrideFontPath() noexcept;

        // The file a path-backed experiment would read: overrideFontPath() when
        // it is set, otherwise the compile-time path of the committed
        // DejaVuSans.ttf next to this header. The default backend does not open
        // it (the bytes are embedded); tools and the byte-identity test use it to
        // find the committed asset.
        static stl::StringView defaultFontPath() noexcept;

        // True when the headers were present at build time AND SDL_ttf plus
        // FreeType initialize on this host. The probe runs once per process;
        // a build without the headers is inert and always reports false.
        static bool available() noexcept;

        static constexpr f32 defaultPixelSize = 16.0f;
        static constexpr i32 defaultDpi = 72;

        // An empty `fontPath` means the embedded bytes; the omitted form uses
        // overrideFontPath(), so CX_FONT_PATH still wins when it is exported.
        // A non-empty path opens that file instead.
        explicit SdlTtfBackend(stl::StringView fontPath = overrideFontPath(), f32 pixelSize = defaultPixelSize, i32 dpi = defaultDpi) noexcept;
        // `pool` owns the backend's state; the default form makes a pool of its own.
        SdlTtfBackend(stl::ObjPool* pool, stl::StringView fontPath = overrideFontPath(), f32 pixelSize = defaultPixelSize, i32 dpi = defaultDpi) noexcept;

        // A caller-owned static font blob, for faces the app embeds itself
        // (an icon font, a bundled text face). The blob must stay alive for the
        // backend's lifetime; the path constructors above are unchanged and
        // still select the embedded DejaVu or a file.
        SdlTtfBackend(FontBlob blob, f32 pixelSize = defaultPixelSize, i32 dpi = defaultDpi) noexcept;
        SdlTtfBackend(stl::ObjPool* pool, FontBlob blob, f32 pixelSize = defaultPixelSize, i32 dpi = defaultDpi) noexcept;
        ~SdlTtfBackend() noexcept override;

        SdlTtfBackend(const SdlTtfBackend&) = delete;
        SdlTtfBackend& operator=(const SdlTtfBackend&) = delete;

        // Per-instance availability: the font bytes (embedded, or the file of an
        // explicit path) opened in both SDL_ttf and FreeType and FreeType created
        // a scalable face. A backend that reports false is inert (empty shapes,
        // zero metrics, rasterize returns false) but still safe to call.
        bool valid() const noexcept override;

        // Claims the default family (empty string), the committed face's names
        // and the generic sans aliases; never claims an unrelated family.
        bool match(stl::StringView family) const noexcept override;

        // FreeType's cmap decides coverage; the fallback chain asks this per
        // cluster.
        bool covers(u32 codepoint) const noexcept override;

        // True for a color face (FT_HAS_COLOR: CBDT/CBLC or COLR/CPAL); the run
        // then goes through rasterizeColor(), which renders palette bitmaps.
        bool hasColor() const noexcept override;

        // Shapes at `style.size` pixels (clamped to [1, 512]); a non-positive
        // size falls back to the constructor size. The size and DPI of the most
        // recent call are stamped on the backend, because TextBackend::rasterize
        // carries no style: shape() and rasterize() must be paired on one
        // backend. The M1 raster-text path does exactly that.
        ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;

        // A8 coverage clipped to the caller's mask. `origin` is the top-left of
        // the line box, so the baseline is origin.y + shaped.ascent. Overlapping
        // ink combines with max(), and every mask pixel is written (padding
        // bytes are not). Uses the size/DPI stamped by the last shape().
        bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        // RGB subpixel coverage from FreeType's LCD renderer: three bytes per
        // pixel (R, G, B channel coverage), `stride` bytes per row. Returns
        // false for faces or glyphs that cannot render in LCD mode (bitmap
        // strikes, color glyphs), so the rasterizer falls back to rasterize().
        bool rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        // Premultiplied RGBA8 for a run with color glyphs: FreeType's BGRA
        // bitmap for a color glyph, the text color for a monochrome one.
        bool rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept override;

        TextMetrics metrics(TextStyle style) const noexcept override;

        // Exact advance width for line breaking: the per-glyph advances of
        // `text` plus the kerning between adjacent glyphs, which is exactly
        // shape(text, style).width — the sum is accumulated in the same order as
        // shape() and from the same FreeType queries. Advances and kerning are
        // cached in fixed open-addressed tables keyed by (26.6 size, code point)
        // and (26.6 size, glyph pair), so breaking a paragraph does not reload
        // every glyph: no allocation, no pointers, deterministic. It uses the
        // size of `style` and never touches the stamp that pairs shape() with
        // rasterize().
        f32 lineAdvance(stl::StringView text, TextStyle style) const noexcept override;

        // Diagnostics for tests and the integrator: the number of cached glyph
        // entries and the fixed bound.
        u32 atlasGlyphs() const noexcept;
        u32 atlasCapacity() const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        SdlTtfBackend(OwnPool, stl::StringView fontPath, f32 pixelSize, i32 dpi) noexcept;
        SdlTtfBackend(OwnPool, FontBlob blob, f32 pixelSize, i32 dpi) noexcept;
        void init(stl::StringView fontPath, FontBlob blob, f32 pixelSize, i32 dpi) noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
}
