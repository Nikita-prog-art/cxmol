#pragma once

#include <mol/text/text.h>

#include <std/mem/obj_pool.h>

#include <std/str/view.h>
#include <std/sys/types.h>

// DirectWrite capability (M3): the backend needs the committed DejaVuSans.ttf
// bytes, because Windows ships no "DejaVu Sans" family, so it reads the font
// file itself and hands the bytes to DirectWrite through a custom font-file
// stream. Everything is behind the platform guard: a non-Windows build has no
// class at all and `directWriteAvailable()` is a constant false.
#if defined(_WIN32) && __has_include(<dwrite.h>)
#define CX_DWRITE_COMPILED_IN 1
#define CX_DWRITE_AVAILABLE 1
#else
#define CX_DWRITE_COMPILED_IN 0
#define CX_DWRITE_AVAILABLE 0
#endif

namespace cx {
#if CX_DWRITE_COMPILED_IN
    // True when the shared DirectWrite factory can be created on this machine
    // (one process-wide probe; no COM initialization, no window, no exit()).
    bool directWriteAvailable() noexcept;

    // The Windows text backend: shaping through IDWriteTextAnalyzer
    // (AnalyzeScript + GetGlyphs + GetGlyphPlacements, advances in DIPs), line
    // metrics from a cached IDWriteTextLayout (DWRITE_LINE_METRICS), A8 masks
    // from the hinted ClearType 3x1 texture averaged to coverage the way
    // Chromium/Skia paints grayscale terminal text, and native ClearType 3x1 RGB
    // masks via rasterizeSubpixel(). Regular faces use NATURAL_SYMMETRIC
    // smoothing; bold faces keep NATURAL smoothing so their stems do not get
    // visibly thinner. A DirectWrite without the ClearType analysis falls back
    // to IDWriteFactory2 GRAYSCALE + DWRITE_TEXTURE_ALIASED_1x1, and the
    // historical 1-bit ALIASED texture remains the last resort.
    //
    // The font is the committed DejaVuSans.ttf next to the SDL_ttf backend.
    // Windows has no DejaVu family, so the backend reads the TTF itself and
    // serves it to DirectWrite as an in-memory font-file stream.
    //
    // Font path, in order: CX_DWRITE_FONT (a Windows-visible path, e.g. a copy
    // in %TEMP% or a \\wsl.localhost UNC path), CX_FONT_PATH (the same override
    // the SDL_ttf backend reads), then the compile-time path of the committed
    // asset derived from __FILE__.
    //
    // A backend that cannot read its font reports valid() == false and every
    // query degrades to an empty/zero/false result; nothing exits the process.
    class DirectWriteTextBackend final: public TextBackend {
    public:
        // The resolved font path (UTF-8). Reads CX_DWRITE_FONT and CX_FONT_PATH
        // on every call, so a test can point at a fixture without rebuilding.
        static stl::StringView defaultFontPath() noexcept;

        // True when the DirectWrite factory is available in this build and on
        // this host. A backend can still be invalid (font missing) even when
        // this is true.
        static bool available() noexcept;

        static constexpr f32 defaultFontSize = 16.0f;

        explicit DirectWriteTextBackend(stl::StringView fontPath = defaultFontPath(), f32 fontSize = defaultFontSize) noexcept;
        // `pool` owns the backend's caches, its scratch buffers and its DirectWrite
        // objects; the default form makes a pool of its own so a test can keep a
        // backend on the stack.
        DirectWriteTextBackend(stl::ObjPool* pool, stl::StringView fontPath = defaultFontPath(), f32 fontSize = defaultFontSize) noexcept;

        // A caller-owned static font blob, for a face the app embeds itself
        // (an icon or bundled text font). DirectWrite reads it through the same
        // in-memory font loader the path constructors use for their file bytes.
        DirectWriteTextBackend(FontBlob blob, f32 fontSize = defaultFontSize) noexcept;
        DirectWriteTextBackend(stl::ObjPool* pool, FontBlob blob, f32 fontSize = defaultFontSize) noexcept;
        ~DirectWriteTextBackend() noexcept override;

        DirectWriteTextBackend(const DirectWriteTextBackend&) = delete;
        DirectWriteTextBackend& operator=(const DirectWriteTextBackend&) = delete;

        // The TTF was readable and DirectWrite accepted it as a face. An invalid
        // backend is inert but safe to call.
        bool valid() const noexcept override;

        // Claims the default family (empty string), the committed face's name
        // and the generic sans aliases; never claims an unrelated family.
        bool match(stl::StringView family) const noexcept override;

        // The face's cmap decides coverage; the font chain asks this per
        // cluster.
        bool covers(u32 codepoint) const noexcept override;

        // True when the face is a COLR/CPAL color font (Segoe UI Emoji); the run
        // then goes through rasterizeColor(), which renders the palette layers.
        bool hasColor() const noexcept override;

        // Shapes at `style.size` DIPs, clamped to [1, 512]; a non-positive size
        // falls back to the constructor size. The size of the most recent call
        // is stamped on the backend, because TextBackend::rasterize carries no
        // style: shape() and rasterize() are paired on one backend, exactly like
        // the SDL_ttf backend.
        ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;

        // A8 coverage clipped to the caller's mask. `origin` is the top-left of
        // the line box, so the baseline is origin.y + shaped.ascent. Glyph masks
        // are merged with max(), and every pixel of the mask is written (padding
        // bytes are not). Edge pixels carry intermediate coverage (grayscale
        // antialiasing), never just 0/255 on a curved glyph. Uses the size
        // stamped by the last shape().
        bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        // ClearType 3x1 coverage: three bytes per pixel (R, G, B channel
        // coverage), `stride` bytes per row. This is the native Windows text
        // look; rasterize() remains the grayscale A8 path for callers that ask
        // for it directly.
        bool rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        // Premultiplied RGBA8 for a run with color glyphs: each COLR/CPAL layer
        // in its palette color, a monochrome glyph of the same face in textColor.
        bool rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept override;

        // Shaped width of the text, so wrapping measures what rasterize draws.
        f32 lineAdvance(stl::StringView text, TextStyle style) const noexcept override;

        TextMetrics metrics(TextStyle style) const noexcept override;

        // Diagnostics for tests: the last failing step and its HRESULT (a Win32
        // file error is stored as the negative HRESULT-style code). Empty and 0
        // after successful calls.
        stl::StringView lastErrorStep() const noexcept override;
        i32 lastErrorHr() const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        DirectWriteTextBackend(OwnPool, stl::StringView fontPath, f32 fontSize) noexcept;
        DirectWriteTextBackend(OwnPool, FontBlob blob, f32 fontSize) noexcept;
        void init(stl::StringView fontPath, FontBlob blob, f32 fontSize) noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
#else
    inline bool directWriteAvailable() noexcept {
        return false;
    }
#endif
}
