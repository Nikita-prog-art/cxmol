#pragma once

// Shared geometry for mouse text selection in read-only text widgets.
//
// A widget lays its visible text out as an ordered list of runs. Each run is a
// slice of display text with a baseline and a box; `breakAfter` records the
// separator the flattened selectable text inserts after it (a space for a soft
// wrap, a newline for a hard break between lines or blocks). Selection offsets
// are byte offsets into that flattened text. A run marked `atomic` (a TeX
// formula) is selected and copied as a whole: its text is the raw source and a
// click anywhere in its box picks one of the two edges.

#include <mol/paint/draw_list.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    enum class SelectionBreak : u8 {
        None,
        Space,
        Newline,
    };

    struct SelectionRun {
        stl::StringView text{};
        f32 x = 0.0f;
        f32 baseline = 0.0f;
        f32 width = 0.0f;
        f32 ascent = 0.0f;
        f32 descent = 0.0f;
        TextStyle style{};
        SelectionBreak breakAfter = SelectionBreak::None;
        bool atomic = false;
    };

    // Total byte length of the flattened selectable text: every run's text plus
    // one byte per Space/Newline separator.
    u32 selectionTextLength(SelectionRun const* runs, size_t count) noexcept;

    // Closest flat byte offset to `point` (content-local coordinates). The
    // nearest visual line wins; inside it the nearest run's shaped advance
    // picks an editing-cluster boundary. An atomic run snaps to its start or
    // end around its midpoint.
    u32 selectionHit(TextBackend& backend, SelectionRun const* runs, size_t count, Point point) noexcept;

    // Appends the selected slice of the flattened text to `out`.
    void selectionAppend(SelectionRun const* runs, size_t count, u32 begin, u32 end, stl::Buffer& out) noexcept;

    // The word around a cluster boundary in flat text: a run of
    // letters/digits/underscore clusters (all non-ASCII clusters count as word
    // characters), or the single punctuation/space cluster at `offset`.
    void selectionWordAtOffset(stl::StringView text, u32 offset, u32& begin, u32& end) noexcept;

    // The word under `point` (content-local): an atomic formula run selected
    // whole, otherwise a run of letters/digits/underscore clusters around the
    // clicked cluster (all non-ASCII clusters count as word characters), or the
    // single clicked punctuation/space cluster.
    void selectionWordAt(TextBackend& backend, SelectionRun const* runs, size_t count, Point point, u32& begin, u32& end) noexcept;

    // The paragraph under `point`: every run in the block containing the
    // nearest visual line. Blocks are delimited by runs whose breakAfter is
    // Newline, so soft-wrapped visual lines stay in one paragraph while the
    // paragraph's trailing separator is not included.
    void selectionParagraphAt(SelectionRun const* runs, size_t count, Point point, u32& begin, u32& end) noexcept;

    // Paints the translucent highlight behind the glyphs; `origin` is the
    // content top-left in the caller's paint coordinates.
    void selectionPaint(DrawList& out, TextBackend& backend, SelectionRun const* runs, size_t count, u32 begin, u32 end, Point origin, Color color) noexcept;
}
