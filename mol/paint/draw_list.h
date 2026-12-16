#pragma once

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

#include <mol/paint/geom.h>
#include <mol/text/text.h>

namespace cx {
    // Opaque identity of a host-owned image (texture, atlas page, ...). Paint
    // and raster never dereference it: M0 raster ignores image commands
    // entirely. `id` is caller-defined, must be stable for a given image and is
    // the only value the display-list dump prints, so a pointer cast into `id`
    // would leak an address into the dump; callers that care about determinism
    // use 0 or a small counter.
    struct ImageHandle {
        u64 id;
    };

    enum class DrawCommandKind : u8 {
        Rect,
        Round,
        Clip,
        Unclip,
        Text,
        Image,
    };

    // One recorded command. Drawing commands carry the effective clip at the
    // time they were recorded, so a rasterizer needs no clip stack and a
    // malformed unclip cannot corrupt earlier commands. Clip/Unclip commands
    // exist for the dump and for ordering only; a rasterizer may ignore them.
    struct DrawCommand {
        DrawCommandKind kind;
        Rect rect;
        Color color;
        Point point;
        f32 radius;
        stl::StringView text;
        TextStyle style; // em size the run was recorded at
        ImageHandle image;
        Rect clip;    // effective clip when the command was recorded
        bool clipped; // false: no clip was active, `clip` is meaningless
    };

    // Ordered list of paint commands. Append-only while painting; `clear()`
    // keeps the capacity so a per-frame list does not reallocate every frame.
    //
    // The list does not own text: `text()` stores the caller's StringView and
    // the caller keeps those bytes alive and unchanged until the list is dumped
    // or rasterized.
    class DrawList {
        stl::Vector<DrawCommand> commands_;
        stl::Vector<Rect> clips_;

        Rect effectiveClip() const noexcept;

    public:
        // Removes every command and pops the whole clip stack.
        void clear() noexcept;

        // Axis-aligned fill. Edges are antialiased by exact area coverage.
        void rect(Rect r, Color color);

        // Rounded rectangle / stadium / circle. `radius` is clamped to
        // [0, min(w, h) / 2], so radius == min(w, h) / 2 is a capsule and
        // radius == w / 2 == h / 2 is a circle. Negative radii act as 0.
        // Edges are antialiased by 8x8 sample coverage.
        void round(Rect r, f32 radius, Color color);

        // Pushes a clip rectangle: all later drawing commands are clipped by
        // the intersection of the whole clip stack. The clip is a pixel-aligned
        // scissor: a pixel is written only if it lies completely inside the
        // clip intersection, so fractional clip edges shrink instead of being
        // antialiased. Clip rectangles are recorded in the dump.
        void clip(Rect r);

        // Pops the innermost clip. Popping an empty stack is a no-op: it
        // records nothing, so a dump never contains an unmatched `unclip`.
        void unclip();

        // Records non-owning text, its color and the em size it was laid out
        // at. A run that does not name a style uses `defaultTextStyle()`, the
        // size the brick widgets paint at.
        void text(Point origin, stl::StringView text, Color color, TextStyle style = defaultTextStyle());

        // Records an image blit. The handle is opaque and the M0 rasterizer
        // ignores image commands; the dump prints its id.
        void image(Rect r, ImageHandle image);

        bool empty() const noexcept;
        size_t size() const noexcept;

        // Command storage capacity in commands. Stable across clear(); a frame
        // that paints the same scene must not grow it, which is what the
        // zero-allocation gate asserts.
        size_t capacity() const noexcept;

        const stl::Vector<DrawCommand>& commands() const noexcept;

        // Appends a deterministic textual dump to a caller-owned sink (a
        // stl::Buffer or any appendable that is one). One line per command plus
        // a `drawlist <count>` header, every line terminated by '\n'.
        //
        // Float fields use exactly two decimal places, rounded half away from
        // zero, with '.' as the separator and no locale involvement. Non-finite
        // and |v| >= 1e15 print as `nan`, `inf` or `-inf`, and -0.0 prints as
        // `0.00`, so a dump never depends on the platform's printf. Text bytes
        // are escaped (`\\`, `\"`, `\n`, `\r`, `\t`, `\xHH` for other
        // non-printable bytes) and no pointer, address, time or locale value is
        // ever printed. The same command sequence therefore produces a
        // byte-identical dump; text is dumped from the caller's live bytes.
        void toText(stl::Buffer& out) const;
    };
}
