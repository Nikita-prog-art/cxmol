#pragma once

// A TextBackend over several single-face backends: the font chain.
//
// An app that does not want to ship fonts builds its typography from what the
// system has: a UI face (Latin, Cyrillic, Greek, punctuation) and, say, an emoji
// face. No single face covers both, so the chain picks the face for each cluster
// by coverage and dispatches rasterization back to the face that shaped the
// glyphs.
//
// The common case is a pass-through: when one face covers the whole run (plain
// Latin or Cyrillic text in a chain that also has an emoji face), shape() and
// rasterize() delegate without copying, so a chain costs nothing until the run
// actually mixes faces.
//
// Runs that mix faces are shaped per face; the resulting glyphs are laid out in
// logical order with a growing pen, so the chain is LTR: bidi is the business of
// a shaper backend (Pango) and of a single-face run inside the chain, not of the
// seam between two faces.
//
// Color: a face that reports hasColor() (COLR/CPAL, CBDT/CBLC, sbix) contributes
// color glyphs. When a shaped run carries any, the raster module calls
// rasterizeColor(), and the chain composes per-face groups into one premultiplied
// RGBA buffer: monochrome glyphs are tinted with the text color, color glyphs
// keep their own colors.

#include <mol/text/text.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    class FontChain final: public TextBackend {
    public:
        FontChain() noexcept;
        ~FontChain() noexcept override;

        FontChain(const FontChain&) = delete;
        FontChain& operator=(const FontChain&) = delete;

        // Faces are borrowed, tried in order, and never owned. Before 0 in order:
        // the first face is the primary (it supplies the metrics). Up to 4.
        bool add(const TextBackend* backend) noexcept;

        size_t size() const noexcept { return count_; }

        bool valid() const noexcept { return count_ != 0; }

        // Any face matches the family; empty means the default.
        bool match(stl::StringView family) const noexcept override;

        // Any face has a glyph for the code point.
        bool covers(u32 codepoint) const noexcept override;

        // Any face carries color glyphs.
        bool hasColor() const noexcept override;

        ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;

        bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        bool rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept override;

        // The primary face's metrics.
        TextMetrics metrics(TextStyle style) const noexcept override;

        // Sum of the per-face advances of the same run split shape() uses, so
        // breakLines() wraps at the width the chain actually paints.
        f32 lineAdvance(stl::StringView text, TextStyle style) const noexcept override;

    private:
        // One face's slice of the shaped run: glyphs [first, first + count) of
        // the caller's buffer. minX/maxX are the ink bounds relative to the run
        // origin and are what the per-face raster scratch is sized from.
        struct Group {
            const TextBackend* face;
            size_t first;
            size_t count;
            f32 minX;
            f32 maxX;
        };

        static constexpr size_t maxFaces = 4;
        static constexpr size_t maxGroups = 32;

        // The face groups of the most recent shape(); rasterize() is paired with
        // it, exactly like the backends stamp their last size.
        mutable Group groups_[maxGroups] = {};
        mutable size_t groupCount_ = 0;
        mutable const TextBackend* lastFace_ = nullptr;

        const TextBackend* faces_[maxFaces] = {};
        size_t count_ = 0;
    };
}
