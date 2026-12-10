#pragma once

#include <mol/text/text.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // One laid-out line of a multi-line text block: the byte span in the source
    // text (the trailing '\n' of an explicit line break is not included), its
    // top offset from the block origin and the shaped width of the span.
    //
    // The span is empty for a blank line (the text had "\n\n" or a trailing
    // "\n"); a block always has at least one line.
    struct BlockLine {
        u32 begin;
        u32 end;
        f32 y;
        f32 width;
    };

    // Result of a block layout. `count` and `height` cover the whole text; only
    // `stored` lines fit the caller's buffer, and `truncated` says whether the
    // buffer was too small.
    struct BlockLayout {
        size_t count = 0;
        size_t stored = 0;
        f32 height = 0.0f;
        f32 width = 0.0f;
        f32 lineHeight = 0.0f;
        bool truncated = false;
    };

    // Lays out `text` for a `maxWidth`-wide box with the greedy UAX#14 breaks of
    // TextBackend::breakLines, one paragraph per '\n':
    //
    //  - an explicit newline always ends a line, and a trailing newline yields
    //    a final empty line (so "a\n" is two lines and its block is twice the
    //    line height);
    //  - a paragraph wider than `maxWidth` is wrapped; a maxWidth of zero or
    //    less still emits at least one cluster per line, exactly like breakLines;
    //  - `maxWidth` at or above unboundedSize lays each paragraph out on one
    //    line (no wrapping), which is what a measure pass asks for.
    //
    // Every line has the backend's line height; the layout is deterministic and
    // uses no locale. The caller owns the line buffer, so the same function
    // serves a measure pass (lines == nullptr) and the paint path.
    BlockLayout layoutBlock(TextBackend& backend, stl::StringView text, TextStyle style, f32 maxWidth, BlockLine* lines = nullptr, size_t capacity = 0) noexcept;

    // Total height of the same layout: lineCount * the backend's line height.
    f32 blockHeight(TextBackend& backend, stl::StringView text, TextStyle style, f32 maxWidth) noexcept;

    // Index of the line that contains byte `offset`, clamped to the block. A
    // caret in the separator spaces between two wrapped lines belongs to the
    // line before it, which keeps a caret at a wrap point aligned with the end
    // of the visual line it was on.
    size_t blockLineAt(BlockLine const* lines, size_t count, u32 offset) noexcept;

    // Byte offset inside `lines[index]` closest to `x` (a horizontal distance
    // from the line origin), measured with the shaped advances of the backend.
    // Used for caret movement on Up/Down and for hit-to-caret translation. The
    // result is always an editing-cluster boundary inside the line.
    u32 blockOffsetAtX(TextBackend& backend, stl::StringView text, TextStyle style, BlockLine const& line, f32 x) noexcept;
}
