#pragma once

// TeX math typesetter for display-list text: a recursive-descent parser over a
// formula string plus one layout pass that emits positioned text and rule
// primitives in a cx::TextStyle-aware way. It is independent of the view tree
// (mol/bricks/markdown.h wraps it in a paragraph view) and allocates through
// stl::Vector only; an unsupported command or shape returns ok=false so the
// caller can show the source text instead.

#include <mol/text/text.h>

#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
namespace tex {
struct Prim {
    enum class Kind : u8 {
        Text,
        Rect,
    };

    Kind kind = Kind::Text;
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
    TextStyle style{};
    stl::StringView text{};
};

struct Result {
    f32 width = 0.0f;
    f32 ascent = 0.0f;
    f32 descent = 0.0f;
    bool ok = false;
    stl::Vector<Prim> prims{};
};

// Typesets `formula` at `baseSize` pixels. `display` selects display style
// (sums and lim-like limits stack under/over their operator) and zeroes inline
// compression; text prims carry baseline origins, rect prims top-left corners.
// `backend` selects the face used for glyph metrics; nullptr keeps the
// process-wide default for standalone callers.
Result layout(stl::StringView formula, f32 baseSize, bool display,
              TextBackend* backend = nullptr) noexcept;
} // namespace tex
} // namespace cx
