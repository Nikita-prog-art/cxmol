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

        static stl::StringView fontPath() noexcept;

    private:
        struct Impl;
        Impl* impl_;
    };
#endif
}
