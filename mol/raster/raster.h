#pragma once

#include <std/sys/types.h>

#include <mol/paint/canvas.h>
#include <mol/paint/damage.h>
#include <mol/paint/draw_list.h>

namespace cx {
    class TextBackend;

    // Capacity snapshot of the reusable text rasterization scratch, for the
    // "no allocation per text command after warm-up" gate. The rasterizer owns
    // one process-wide A8 mask buffer and one glyph buffer, sized to the largest
    // run drawn so far: a run allocates only when it needs more room than any
    // earlier run, and repeating the same scene never changes these values.
    //
    // The values are capacities, not usage: `maskBytes` is the mask buffer size
    // in bytes and `glyphs` the glyph buffer size in glyphs. Tests assert both
    // are unchanged across repeated rasterizations, which is the observable
    // form of "the steady state performs no allocation" (the raster module has
    // no malloc counter).
    struct TextScratchInfo {
        size_t maskBytes;
        size_t glyphs;
    };

    TextScratchInfo textScratchInfo() noexcept;

    // Paints `list` into `canvas` in command order. The canvas is a view of
    // caller-owned RGBA8 non-premultiplied pixels and keeps its `stride`:
    // padding bytes between rows are never touched.
    //
    // - Rectangles are antialiased by exact pixel area coverage; rounded
    //   rectangles, capsules and circles by an 8x8 sample grid per pixel.
    //   Performance only (the output bytes are unchanged): pixels wholly inside
    //   a rectangle are written with straight stores when the color is opaque,
    //   and a rounded rectangle only samples the four corner squares — its
    //   straight edges are filled, because every pixel outside a corner square
    //   is fully covered.
    // - Compositing is deterministic integer src-over on non-premultiplied
    //   bytes: the coverage scales the source alpha, then the source is
    //   composited over the destination. An opaque destination takes the same
    //   integer formula with a constant denominator (outAlpha is 255), so a
    //   frame that starts with an opaque page background blends faster without
    //   any change to the resulting bytes.
    // - Clipping uses the effective clip recorded in each command, intersected
    //   with the canvas. A pixel is written only when it lies completely inside
    //   that intersection, so drawing never modifies a pixel outside the clip
    //   and fractional clip edges shrink to whole pixels.
    // - An empty canvas (see Canvas::empty) or an empty list is a no-op.
    // - `image` commands are no-ops: there is no image decoder yet. The
    //   display-list dump still records them.
    // - `text` commands are drawn only by the three-argument overload with a
    //   non-null backend. The DrawList records the text origin as the
    //   baseline-left point. The rasterizer first asks the backend for an RGB
    //   subpixel mask via rasterizeSubpixel(); if the backend declines (the
    //   default), it asks for an A8 grayscale mask via rasterize(). Either mask
    //   has the run's `coverageSize()` extent and mask-local origin (0, 0); the
    //   rasterizer blends RGB channel coverage per channel (ClearType-style
    //   saturation) or one grayscale coverage byte, then places mask
    //   pixel (i, j) at canvas pixel `(floor(origin.x) + i, floor(origin.y -
    //   shaped.ascent) + j)`: the baseline stays at origin.y and the run starts
    //   at origin.x. The mask coverage scales the command color's alpha exactly
    //   like rectangle coverage, and the command's effective clip still
    //   applies. Fractional origins snap the whole mask to the pixel containing
    //   the line-box top-left; there is no subpixel text positioning. DrawList
    //   does not record a text style, so the rasterizer uses the backend's
    //   default style (`defaultTextStyle()`).
    // - The two-argument overload keeps the M0 behaviour: text commands are
    //   left undrawn.
    // - Degenerate text input (null or inert backend, empty string, non-finite
    //   geometry or metrics, an empty mask box, or a clip with no overlap) is a
    //   no-op and never writes a pixel.
    // - Rectangles, rounded rectangles and images allocate nothing at all. The
    //   text path reuses one process-wide scratch arena (see textScratchInfo):
    //   a run allocates only while it needs a bigger mask or glyph buffer than
    //   a previous run, never per command in the steady state. The scratch makes
    //   text rasterization non-reentrant; it expects the single-threaded render
    //   loop. Neither overload throws nor catches, and neither writes wall-clock,
    //   random or address data.
    void rasterize(DrawList const& list, Canvas& canvas) noexcept;

    // Text-aware overload: `backend` may be null, which behaves exactly like the
    // two-argument form even for text commands.
    void rasterize(DrawList const& list, Canvas& canvas, TextBackend const* backend) noexcept;

    // Damage-limited overload: paints only the pixels covered by `damage` (see
    // pixelDamage(): whole pixels that intersect a damage rect). Every pixel
    // outside that set keeps its previous bytes exactly — the command's own
    // effective clip and the damage set are intersected, and the interior
    // coverage math is unchanged, so inside the damage the result is
    // byte-identical to the undamaged overload.
    //
    // Text commands are left undrawn, like the two-argument overload; use the
    // four-argument form with a backend for text. The text scratch arena is the
    // same one and is shaped once per command, not once per damage rect, so
    // textScratchInfo() behaves exactly as without damage.
    void rasterize(DrawList const& list, Canvas& canvas, Damage const& damage) noexcept;

    // Damage-limited text-aware overload: the three-argument text form plus
    // damage clipping.
    void rasterize(DrawList const& list, Canvas& canvas, TextBackend const* backend, Damage const& damage) noexcept;
}
