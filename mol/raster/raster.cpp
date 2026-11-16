#include <mol/raster/raster.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>

namespace cx {
    namespace {
        // 8x8 coverage samples per pixel: cheap enough to stay allocation-free
        // and fine-grained enough for smooth rounded edges.
        constexpr i32 aaGrid = 8;
        constexpr i32 aaSamples = aaGrid * aaGrid;
        constexpr f32 aaStep = 1.0f / static_cast<f32>(aaGrid);

        struct PixelRect {
            i32 x0;
            i32 y0;
            i32 x1;
            i32 y1;
        };

        f32 clampValue(f32 value, f32 low, f32 high) {
            if (value < low) {
                return low;
            }
            if (value > high) {
                return high;
            }

            return value;
        }

        f32 minValue(f32 a, f32 b) {
            return a < b ? a : b;
        }

        f32 maxValue(f32 a, f32 b) {
            return a > b ? a : b;
        }

        i32 minValue(i32 a, i32 b) {
            return a < b ? a : b;
        }

        i32 maxValue(i32 a, i32 b) {
            return a > b ? a : b;
        }

        i64 minValue(i64 a, i64 b) {
            return a < b ? a : b;
        }

        i64 maxValue(i64 a, i64 b) {
            return a > b ? a : b;
        }

        i32 ceilToI32(f32 value) {
            const i32 truncated = static_cast<i32>(value);

            return static_cast<f32>(truncated) < value ? truncated + 1 : truncated;
        }

        i32 floorToI32(f32 value) {
            const i32 truncated = static_cast<i32>(value);

            return static_cast<f32>(truncated) > value ? truncated - 1 : truncated;
        }

        // Scissor in whole pixels: only pixels that lie completely inside the
        // clip rectangle (and the canvas) are written. Fractional clip edges
        // therefore shrink instead of being antialiased.
        PixelRect pixelScissor(Rect clip, i32 width, i32 height) {
            if (__builtin_isnan(clip.x) || __builtin_isnan(clip.y) || __builtin_isnan(clip.w) || __builtin_isnan(clip.h)) {
                return PixelRect{0, 0, 0, 0};
            }

            const f32 canvasWidth = static_cast<f32>(width);
            const f32 canvasHeight = static_cast<f32>(height);
            const f32 left = clip.x > 0.0f ? clip.x : 0.0f;
            const f32 top = clip.y > 0.0f ? clip.y : 0.0f;
            const f32 right = clip.right() < canvasWidth ? clip.right() : canvasWidth;
            const f32 bottom = clip.bottom() < canvasHeight ? clip.bottom() : canvasHeight;

            if (__builtin_isnan(left) || __builtin_isnan(top) || __builtin_isnan(right) || __builtin_isnan(bottom)) {
                return PixelRect{0, 0, 0, 0};
            }
            if (!(left < right) || !(top < bottom)) {
                return PixelRect{0, 0, 0, 0};
            }

            const i32 x0 = maxValue(0, minValue(width, ceilToI32(left)));
            const i32 y0 = maxValue(0, minValue(height, ceilToI32(top)));
            const i32 x1 = maxValue(0, minValue(width, floorToI32(right)));
            const i32 y1 = maxValue(0, minValue(height, floorToI32(bottom)));

            if (x0 >= x1 || y0 >= y1) {
                return PixelRect{0, 0, 0, 0};
            }

            return PixelRect{x0, y0, x1, y1};
        }

        // A NaN clip must stay empty: cx::intersect resolves NaN by picking the
        // other operand, which would silently turn a broken clip into the whole
        // canvas.
        Rect effectiveClip(const DrawCommand& command, Rect canvasRect) {
            if (!command.clipped) {
                return canvasRect;
            }
            if (__builtin_isnan(command.clip.x) || __builtin_isnan(command.clip.y) || __builtin_isnan(command.clip.w) || __builtin_isnan(command.clip.h)) {
                return Rect{0.0f, 0.0f, 0.0f, 0.0f};
            }

            return intersect(command.clip, canvasRect);
        }

        // Deterministic integer src-over for non-premultiplied RGBA8.
        void blendPixel(u8* pixel, Color color, u32 coverage) {
            u32 sourceAlpha = (static_cast<u32>(color.a) * coverage + 127) / 255;

            if (sourceAlpha == 0) {
                return;
            }
            if (sourceAlpha >= 255) {
                pixel[0] = color.r;
                pixel[1] = color.g;
                pixel[2] = color.b;
                pixel[3] = static_cast<u8>(255);
                return;
            }

            const u32 destAlpha = pixel[3];
            const u32 keep = 255 - sourceAlpha;
            const u32 outAlpha = sourceAlpha + (destAlpha * keep + 127) / 255;
            const u32 sourceWeight = sourceAlpha * 255;
            const u32 destWeight = destAlpha * keep;
            const u32 denominator = outAlpha * 255;
            const u32 half = denominator / 2;

            pixel[0] = static_cast<u8>((static_cast<u32>(color.r) * sourceWeight + static_cast<u32>(pixel[0]) * destWeight + half) / denominator);
            pixel[1] = static_cast<u8>((static_cast<u32>(color.g) * sourceWeight + static_cast<u32>(pixel[1]) * destWeight + half) / denominator);
            pixel[2] = static_cast<u8>((static_cast<u32>(color.b) * sourceWeight + static_cast<u32>(pixel[2]) * destWeight + half) / denominator);
            pixel[3] = static_cast<u8>(outAlpha);
        }

        void fillRect(Canvas& canvas, PixelRect bounds, Rect rect, Color color) {
            if (color.a == 0 || !(rect.w > 0.0f) || !(rect.h > 0.0f)) {
                return;
            }

            const f32 x0 = rect.x;
            const f32 y0 = rect.y;
            const f32 x1 = rect.right();
            const f32 y1 = rect.bottom();

            if (__builtin_isnan(x0) || __builtin_isnan(y0) || __builtin_isnan(x1) || __builtin_isnan(y1)) {
                return;
            }

            const f32 boundX0 = static_cast<f32>(bounds.x0);
            const f32 boundY0 = static_cast<f32>(bounds.y0);
            const f32 boundX1 = static_cast<f32>(bounds.x1);
            const f32 boundY1 = static_cast<f32>(bounds.y1);
            const i32 px0 = maxValue(bounds.x0, floorToI32(clampValue(x0, boundX0, boundX1)));
            const i32 py0 = maxValue(bounds.y0, floorToI32(clampValue(y0, boundY0, boundY1)));
            const i32 px1 = minValue(bounds.x1, ceilToI32(clampValue(x1, boundX0, boundX1)));
            const i32 py1 = minValue(bounds.y1, ceilToI32(clampValue(y1, boundY0, boundY1)));

            for (i32 py = py0; py < py1; ++py) {
                const f32 rowTop = static_cast<f32>(py);
                const f32 rowBottom = rowTop + 1.0f;
                const f32 overlapY = minValue(y1, rowBottom) - maxValue(y0, rowTop);

                if (overlapY <= 0.0f) {
                    continue;
                }

                u8* row = canvas.row(py);

                for (i32 px = px0; px < px1; ++px) {
                    const f32 columnLeft = static_cast<f32>(px);
                    const f32 columnRight = columnLeft + 1.0f;
                    const f32 overlapX = minValue(x1, columnRight) - maxValue(x0, columnLeft);

                    if (overlapX <= 0.0f) {
                        continue;
                    }

                    const u32 coverage = static_cast<u32>(overlapX * overlapY * 255.0f + 0.5f);

                    if (coverage != 0) {
                        blendPixel(row + static_cast<size_t>(px) * 4, color, coverage);
                    }
                }
            }
        }

        bool insideRound(f32 px, f32 py, f32 x0, f32 y0, f32 x1, f32 y1, f32 radius) {
            const f32 cx = clampValue(px, x0 + radius, x1 - radius);
            const f32 cy = clampValue(py, y0 + radius, y1 - radius);
            const f32 dx = px - cx;
            const f32 dy = py - cy;

            return dx * dx + dy * dy <= radius * radius;
        }

        void fillRound(Canvas& canvas, PixelRect bounds, Rect rect, f32 radius, Color color) {
            if (color.a == 0 || !(rect.w > 0.0f) || !(rect.h > 0.0f)) {
                return;
            }

            const f32 x0 = rect.x;
            const f32 y0 = rect.y;
            const f32 x1 = rect.right();
            const f32 y1 = rect.bottom();

            if (__builtin_isnan(x0) || __builtin_isnan(y0) || __builtin_isnan(x1) || __builtin_isnan(y1)) {
                return;
            }
            if (!(x0 < x1) || !(y0 < y1)) {
                return;
            }

            f32 corner = radius;

            if (!(corner > 0.0f)) {
                corner = 0.0f;
            }

            const f32 maxCorner = minValue(rect.w, rect.h) * 0.5f;

            if (corner > maxCorner) {
                corner = maxCorner;
            }

            const f32 boundX0 = static_cast<f32>(bounds.x0);
            const f32 boundY0 = static_cast<f32>(bounds.y0);
            const f32 boundX1 = static_cast<f32>(bounds.x1);
            const f32 boundY1 = static_cast<f32>(bounds.y1);
            const i32 px0 = maxValue(bounds.x0, floorToI32(clampValue(x0, boundX0, boundX1)));
            const i32 py0 = maxValue(bounds.y0, floorToI32(clampValue(y0, boundY0, boundY1)));
            const i32 px1 = minValue(bounds.x1, ceilToI32(clampValue(x1, boundX0, boundX1)));
            const i32 py1 = minValue(bounds.y1, ceilToI32(clampValue(y1, boundY0, boundY1)));

            for (i32 py = py0; py < py1; ++py) {
                u8* row = canvas.row(py);

                for (i32 px = px0; px < px1; ++px) {
                    u32 hits = 0;

                    for (i32 sampleY = 0; sampleY < aaGrid; ++sampleY) {
                        const f32 sy = static_cast<f32>(py) + (static_cast<f32>(sampleY) + 0.5f) * aaStep;

                        for (i32 sampleX = 0; sampleX < aaGrid; ++sampleX) {
                            const f32 sx = static_cast<f32>(px) + (static_cast<f32>(sampleX) + 0.5f) * aaStep;

                            if (insideRound(sx, sy, x0, y0, x1, y1, corner)) {
                                ++hits;
                            }
                        }
                    }

                    if (hits == 0) {
                        continue;
                    }

                    const u32 coverage = (hits * 255 + static_cast<u32>(aaSamples / 2)) / static_cast<u32>(aaSamples);

                    blendPixel(row + static_cast<size_t>(px) * 4, color, coverage);
                }
            }
        }

        // ------------------------------------------------------------------
        // Text: shape a run, rasterize its A8 coverage into the scratch mask
        // and blend the mask through the command color and effective clip.
        // ------------------------------------------------------------------

        // The scratch arena is process-wide and intentionally bounded: UI text
        // runs are small, and a pathological run (a multi-megabyte string or a
        // broken backend) is treated as a degenerate no-op instead of trying to
        // allocate an arbitrarily large mask. Both limits are on capacities; the
        // steady state never reaches them and never reallocates.
        constexpr size_t maxTextMaskBytes = 64u * 1024u * 1024u;
        constexpr size_t maxTextGlyphs = 1024u * 1024u;

        struct TextScratch {
            stl::Buffer mask;          // A8 coverage, reused between commands and calls
            stl::Vector<Glyph> glyphs; // shaped glyphs, reused the same way
        };

        TextScratch& textScratch() noexcept {
            static TextScratch scratch;

            return scratch;
        }

        // Whole-pixel mask extent for a shaped run, or false when the run's
        // metrics are degenerate (non-finite, non-positive, or too large).
        bool maskExtent(const ShapedText& shaped, i32& width, i32& height) noexcept {
            const Size coverage = coverageSize(shaped);

            if (!(__builtin_isfinite(coverage.w) && __builtin_isfinite(coverage.h))) {
                return false;
            }
            if (!(coverage.w >= 1.0f) || !(coverage.h >= 1.0f)) {
                return false;
            }

            // A double product cannot overflow, and both factors are >= 1, so
            // each one fits the i32 cast below once the product is bounded.
            const double bytes = static_cast<double>(coverage.w) * static_cast<double>(coverage.h);

            if (!(bytes <= static_cast<double>(maxTextMaskBytes))) {
                return false;
            }

            width = static_cast<i32>(coverage.w);
            height = static_cast<i32>(coverage.h);

            return width > 0 && height > 0;
        }

        // Draws one text command. The DrawList origin is the baseline-left
        // point. The backend's rasterize() places the run at a mask-local origin
        // (see text.h and StubTextBackend::rasterize, which offsets glyph boxes
        // inside the mask): the rasterizer always asks for the canonical
        // placement (0, 0) in a mask of exactly coverageSize(), then places mask
        // pixel (i, j) at canvas pixel (floor(x), floor(y - ascent)) + (i, j).
        // The baseline therefore sits at command.point.y and the run starts at
        // command.point.x. Fractional origins snap the whole mask to the pixel
        // that contains its top-left corner; there is no subpixel text offset.
        //
        // Every degenerate case returns without writing: null/inert backend,
        // empty string, non-finite or non-positive metrics/geometry, an empty
        // mask extent, a mask extent above the scratch bounds, a backend that
        // refuses to rasterize, or a clip with no whole-pixel overlap.
        void drawText(Canvas& canvas, const DrawCommand& command, const TextBackend& backend, Rect canvasRect) noexcept {
            const TextStyle style = defaultTextStyle();
            TextScratch& scratch = textScratch();

            // Shape once with the existing glyph scratch. Before the first grow
            // the capacity is zero, so pass a null buffer (the measure-only
            // form); the whole-run width, metrics and cluster count are valid
            // either way. In the steady state the run fits and this is the only
            // shaping call.
            Glyph* glyphBuffer = scratch.glyphs.capacity() != 0 ? scratch.glyphs.mutData() : nullptr;
            ShapedText shaped = backend.shape(command.text, style, glyphBuffer, scratch.glyphs.capacity());

            if (!(__builtin_isfinite(shaped.width) && __builtin_isfinite(shaped.ascent) && __builtin_isfinite(shaped.descent))) {
                return;
            }
            if (!(shaped.width > 0.0f) || !(shaped.ascent >= 0.0f) || !(shaped.descent >= 0.0f)) {
                return;
            }
            if (!(__builtin_isfinite(shaped.ascent + shaped.descent)) || !(shaped.ascent + shaped.descent > 0.0f)) {
                return;
            }
            if (shaped.clusters == 0 || shaped.clusters > maxTextGlyphs) {
                return;
            }

            // If the run did not fit the existing scratch, grow to the cluster
            // count (or double the capacity when one cluster holds several
            // glyphs) and re-shape until the whole run fits. The growth stops at
            // the bound.
            while (shaped.truncated) {
                const size_t capacity = scratch.glyphs.capacity();

                if (capacity >= maxTextGlyphs) {
                    return;
                }

                size_t wanted = shaped.clusters > capacity ? shaped.clusters : capacity * 2;

                if (wanted > maxTextGlyphs) {
                    wanted = maxTextGlyphs;
                }

                scratch.glyphs.grow(wanted);
                shaped = backend.shape(command.text, style, scratch.glyphs.mutData(), scratch.glyphs.capacity());
            }

            if (shaped.count > scratch.glyphs.capacity()) {
                return;
            }

            i32 maskWidth = 0;
            i32 maskHeight = 0;

            if (!maskExtent(shaped, maskWidth, maskHeight)) {
                return;
            }

            const Point boxOrigin{command.point.x, command.point.y - shaped.ascent};

            if (!(__builtin_isfinite(boxOrigin.x) && __builtin_isfinite(boxOrigin.y))) {
                return;
            }

            const size_t maskBytes = static_cast<size_t>(maskWidth) * static_cast<size_t>(maskHeight);

            scratch.mask.grow(maskBytes);

            u8* mask = static_cast<u8*>(scratch.mask.mutData());

            if (mask == nullptr) {
                return;
            }

            // The mask is exactly the run's coverageSize() box, so the backend
            // draws at the mask-local origin (0, 0). The backend defines the
            // mask layout (one byte per mask pixel, stride == width here) and
            // fills every pixel, so the previous contents of the reused scratch
            // never leak into the output.
            if (!backend.rasterize(shaped, Point{0.0f, 0.0f}, mask, maskWidth, maskHeight, maskWidth)) {
                return;
            }

            const PixelRect scissor = pixelScissor(effectiveClip(command, canvasRect), canvas.width, canvas.height);

            if (scissor.x0 >= scissor.x1 || scissor.y0 >= scissor.y1) {
                return;
            }

            // Reject runs that cannot overlap the canvas before flooring the
            // origin: this keeps the i32 conversion of the origin in range and
            // makes far-away text free.
            const f32 canvasWidthF = static_cast<f32>(canvas.width);
            const f32 canvasHeightF = static_cast<f32>(canvas.height);

            if (!(boxOrigin.x < canvasWidthF) || !(boxOrigin.x + static_cast<f32>(maskWidth) > 0.0f)) {
                return;
            }
            if (!(boxOrigin.y < canvasHeightF) || !(boxOrigin.y + static_cast<f32>(maskHeight) > 0.0f)) {
                return;
            }

            const i32 baseX = floorToI32(boxOrigin.x);
            const i32 baseY = floorToI32(boxOrigin.y);
            const i64 left = maxValue(static_cast<i64>(scissor.x0), static_cast<i64>(baseX));
            const i64 top = maxValue(static_cast<i64>(scissor.y0), static_cast<i64>(baseY));
            const i64 right = minValue(static_cast<i64>(scissor.x1), static_cast<i64>(baseX) + static_cast<i64>(maskWidth));
            const i64 bottom = minValue(static_cast<i64>(scissor.y1), static_cast<i64>(baseY) + static_cast<i64>(maskHeight));

            if (left >= right || top >= bottom) {
                return;
            }

            // The scissor is already clamped to the canvas, so every write below
            // stays inside the pixel area and stride padding is never touched.
            for (i32 y = static_cast<i32>(top); y < static_cast<i32>(bottom); ++y) {
                const u8* maskRow = mask + static_cast<size_t>(y - baseY) * static_cast<size_t>(maskWidth);
                u8* row = canvas.row(y);

                for (i32 x = static_cast<i32>(left); x < static_cast<i32>(right); ++x) {
                    const u32 coverage = maskRow[x - baseX];

                    if (coverage != 0) {
                        blendPixel(row + static_cast<size_t>(x) * 4, command.color, coverage);
                    }
                }
            }
        }
    }

    TextScratchInfo textScratchInfo() noexcept {
        TextScratch& scratch = textScratch();

        return TextScratchInfo{scratch.mask.capacity(), scratch.glyphs.capacity()};
    }

    void rasterize(DrawList const& list, Canvas& canvas) noexcept {
        rasterize(list, canvas, nullptr);
    }

    void rasterize(DrawList const& list, Canvas& canvas, TextBackend const* backend) noexcept {
        if (canvas.empty() || list.empty()) {
            return;
        }

        const Rect canvasRect{
            0.0f,
            0.0f,
            static_cast<f32>(canvas.width),
            static_cast<f32>(canvas.height),
        };

        for (const DrawCommand& command : list.commands()) {
            switch (command.kind) {
                case DrawCommandKind::Rect: {
                    const PixelRect bounds = pixelScissor(effectiveClip(command, canvasRect), canvas.width, canvas.height);

                    fillRect(canvas, bounds, command.rect, command.color);
                    break;
                }
                case DrawCommandKind::Round: {
                    const PixelRect bounds = pixelScissor(effectiveClip(command, canvasRect), canvas.width, canvas.height);

                    fillRound(canvas, bounds, command.rect, command.radius, command.color);
                    break;
                }
                case DrawCommandKind::Clip:
                case DrawCommandKind::Unclip:
                    // The effective clip is recorded per drawing command; the
                    // clip stack itself is a build-time construct of DrawList.
                    break;
                case DrawCommandKind::Text:
                    // Without a backend (and for an empty run) text stays
                    // undrawn, exactly as in M0.
                    if (backend != nullptr && !command.text.empty()) {
                        drawText(canvas, command, *backend, canvasRect);
                    }
                    break;
                case DrawCommandKind::Image:
                    // No image decoder yet. The dump still records the command.
                    break;
            }
        }
    }
}
