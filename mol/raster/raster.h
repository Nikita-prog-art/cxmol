#pragma once

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>

namespace cx {
    // Paints `list` into `canvas` in command order. The canvas is a view of
    // caller-owned RGBA8 non-premultiplied pixels and keeps its `stride`:
    // padding bytes between rows are never touched.
    //
    // - Rectangles are antialiased by exact pixel area coverage; rounded
    //   rectangles, capsules and circles by an 8x8 sample grid per pixel.
    // - Compositing is deterministic integer src-over on non-premultiplied
    //   bytes: the coverage scales the source alpha, then the source is
    //   composited over the destination.
    // - Clipping uses the effective clip recorded in each command, intersected
    //   with the canvas. A pixel is written only when it lies completely inside
    //   that intersection, so drawing never modifies a pixel outside the clip
    //   and fractional clip edges shrink to whole pixels.
    // - An empty canvas (see Canvas::empty) or an empty list is a no-op.
    // - `text` and `image` commands are no-ops in M0: there is no text backend
    //   or image decoder yet. The display-list dump still records them.
    // - The function performs no allocation at all: there is no per-command
    //   scratch buffer, only the caller's canvas is written. It neither throws
    //   nor catches, and it never writes wall-clock, random or address data.
    void rasterize(DrawList const& list, Canvas& canvas) noexcept;
}
