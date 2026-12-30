#include <mol/raster/raster.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>

// Large opaque fills use non-temporal stores when the target supports them
// (x86-64 always has SSE2). The canvas background and a full-width list panel
// are several megabytes per frame; a normal store has to read every cache line
// for ownership before overwriting it, which roughly doubles the memory traffic.
// Non-temporal stores skip that read. Only large spans qualify: below a few
// hundred bytes the streaming setup costs more than it saves. The result bytes
// are identical, and rasterize() fences before returning so every later read
// (the next command, a test, present()) sees the data.
#if defined(__SSE2__)
    #include <emmintrin.h>
    #define CX_RASTER_NONTEMPORAL 1
#else
    #define CX_RASTER_NONTEMPORAL 0
#endif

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

        // Defined below; clipScissors() needs it.
        Rect effectiveClip(const DrawCommand& command, Rect canvasRect);

        // Intersection of two pixel scissors; an empty result is reported by
        // x0 >= x1 (or y0 >= y1), as elsewhere in this file.
        PixelRect intersectPixel(PixelRect a, PixelRect b) noexcept {
            const i32 x0 = a.x0 > b.x0 ? a.x0 : b.x0;
            const i32 y0 = a.y0 > b.y0 ? a.y0 : b.y0;
            const i32 x1 = a.x1 < b.x1 ? a.x1 : b.x1;
            const i32 y1 = a.y1 < b.y1 ? a.y1 : b.y1;

            if (x0 >= x1 || y0 >= y1) {
                return PixelRect{0, 0, 0, 0};
            }

            return PixelRect{x0, y0, x1, y1};
        }

        // Pixel scissors a command may write: its effective clip intersected
        // with every damage pixel rect (the clip alone when `damage` is null).
        // Damage rects are disjoint after pixelDamage(), so one pixel belongs to
        // at most one returned scissor and is blended exactly once.
        u32 clipScissors(const DrawCommand& command, Rect canvasRect, i32 width, i32 height, Damage const* damage, PixelRect* out) noexcept {
            const PixelRect clip = pixelScissor(effectiveClip(command, canvasRect), width, height);

            if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) {
                return 0;
            }

            if (damage == nullptr) {
                out[0] = clip;
                return 1;
            }

            Rect rects[Damage::maxRects];
            const u32 count = pixelDamage(*damage, width, height, rects);
            u32 written = 0;

            for (u32 i = 0; i < count; ++i) {
                const PixelRect damaged{
                    static_cast<i32>(rects[i].x),
                    static_cast<i32>(rects[i].y),
                    static_cast<i32>(rects[i].right()),
                    static_cast<i32>(rects[i].bottom()),
                };
                const PixelRect scissor = intersectPixel(clip, damaged);

                if (scissor.x0 < scissor.x1 && scissor.y0 < scissor.y1) {
                    out[written] = scissor;
                    ++written;
                }
            }

            return written;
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

            if (destAlpha == 255) {
                // Opaque destination fast path (the common case: a page
                // background was painted first). The general formula below
                // yields outAlpha == 255 here, so the denominator is the
                // constant 255*255 and the three divisions become
                // multiplications; the arithmetic and its rounding are
                // unchanged, so the output bytes are identical.
                constexpr u32 denominator = 255u * 255u;
                constexpr u32 half = denominator / 2;
                const u32 sourceWeight = sourceAlpha * 255u;
                const u32 destWeight = keep * 255u;

                pixel[0] = static_cast<u8>((static_cast<u32>(color.r) * sourceWeight + static_cast<u32>(pixel[0]) * destWeight + half) / denominator);
                pixel[1] = static_cast<u8>((static_cast<u32>(color.g) * sourceWeight + static_cast<u32>(pixel[1]) * destWeight + half) / denominator);
                pixel[2] = static_cast<u8>((static_cast<u32>(color.b) * sourceWeight + static_cast<u32>(pixel[2]) * destWeight + half) / denominator);
                pixel[3] = static_cast<u8>(255);
                return;
            }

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

        // Per-channel source-over for a ClearType-style RGB coverage mask. The
        // opaque-canvas/opaque-text path keeps the same integer rounding as
        // blendPixel(); other alpha combinations fall back to the grayscale
        // average so transparent overlays stay correct.
        void blendPixelSubpixel(u8* pixel, Color color, u32 red, u32 green, u32 blue) {
            if (color.a == 255 && pixel[3] == 255) {
                constexpr u32 denominator = 255u * 255u;
                constexpr u32 half = denominator / 2;
                const auto channel = [&](u8 destination, u8 source, u32 coverage) noexcept -> u8 {
                    if (coverage == 0) {
                        return destination;
                    }
                    if (coverage >= 255) {
                        return source;
                    }
                    const u32 sourceWeight = coverage * 255u;
                    const u32 destWeight = (255u - coverage) * 255u;
                    return static_cast<u8>((static_cast<u32>(source) * sourceWeight + static_cast<u32>(destination) * destWeight + half) / denominator);
                };
                pixel[0] = channel(pixel[0], color.r, red);
                pixel[1] = channel(pixel[1], color.g, green);
                pixel[2] = channel(pixel[2], color.b, blue);
                pixel[3] = static_cast<u8>(255);
                return;
            }
            blendPixel(pixel, color, (red + green + blue + 1u) / 3u);
        }

        // Source-over for a premultiplied RGBA8 source (a color glyph run: the
        // palette/bitmap bytes, or a monochrome mask already tinted and
        // premultiplied). The canvas stores straight RGBA, so the general case
        // multiplies the destination back to premultiplied and divides the
        // result out again; an opaque destination (the page background painted
        // first) skips both.
        void blendPremultiplied(u8* pixel, const u8* source) {
            const u32 sourceAlpha = source[3];

            if (sourceAlpha == 0) {
                return;
            }
            if (sourceAlpha == 255) {
                pixel[0] = source[0];
                pixel[1] = source[1];
                pixel[2] = source[2];
                pixel[3] = 255;

                return;
            }

            const u32 keep = 255u - sourceAlpha;
            const u32 destAlpha = pixel[3];

            if (destAlpha == 255) {
                pixel[0] = static_cast<u8>(source[0] + (static_cast<u32>(pixel[0]) * keep + 127u) / 255u);
                pixel[1] = static_cast<u8>(source[1] + (static_cast<u32>(pixel[1]) * keep + 127u) / 255u);
                pixel[2] = static_cast<u8>(source[2] + (static_cast<u32>(pixel[2]) * keep + 127u) / 255u);
                pixel[3] = 255;

                return;
            }

            const u32 destR = (static_cast<u32>(pixel[0]) * destAlpha + 127u) / 255u;
            const u32 destG = (static_cast<u32>(pixel[1]) * destAlpha + 127u) / 255u;
            const u32 destB = (static_cast<u32>(pixel[2]) * destAlpha + 127u) / 255u;
            const u32 outAlpha = sourceAlpha + (destAlpha * keep + 127u) / 255u;

            if (outAlpha == 0) {
                pixel[0] = 0;
                pixel[1] = 0;
                pixel[2] = 0;
                pixel[3] = 0;

                return;
            }

            const u32 scaledR = source[0] + (destR * keep + 127u) / 255u;
            const u32 scaledG = source[1] + (destG * keep + 127u) / 255u;
            const u32 scaledB = source[2] + (destB * keep + 127u) / 255u;

            pixel[0] = static_cast<u8>((scaledR * 255u + outAlpha / 2u) / outAlpha);
            pixel[1] = static_cast<u8>((scaledG * 255u + outAlpha / 2u) / outAlpha);
            pixel[2] = static_cast<u8>((scaledB * 255u + outAlpha / 2u) / outAlpha);
            pixel[3] = static_cast<u8>(outAlpha);
        }

        // ---- opaque-span fast path ----------------------------------------
        //
        // A fully covered pixel is a straight 4-byte store: the general path
        // blends, but blendPixel() with coverage 255 and alpha 255 already
        // writes the source bytes unchanged, so this is the exact same result
        // with none of the per-pixel arithmetic. Full rows are filled in
        // 64-byte (16 pixel) chunks, which the compiler turns into wide vector
        // stores; the tail falls back to 16- and 4-byte copies. The 16-byte
        // pattern is built byte by byte, so the code is endian-independent.
        void fillOpaqueSpan(u8* row, i32 begin, i32 end, Color color) {
            if (begin >= end) {
                return;
            }

            const u8 repeated[16] = {
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
            };
            u8* dest = row + static_cast<size_t>(begin) * 4;
            size_t pixels = static_cast<size_t>(end - begin);

            while (pixels >= 16) {
                __builtin_memcpy(dest, repeated, 16);
                __builtin_memcpy(dest + 16, repeated, 16);
                __builtin_memcpy(dest + 32, repeated, 16);
                __builtin_memcpy(dest + 48, repeated, 16);
                dest += 64;
                pixels -= 16;
            }

            while (pixels >= 4) {
                __builtin_memcpy(dest, repeated, 16);
                dest += 16;
                pixels -= 4;
            }

            while (pixels > 0) {
                __builtin_memcpy(dest, repeated, 4);
                dest += 4;
                --pixels;
            }
        }

        // Smallest span (in pixels) that is worth a non-temporal store: below
        // this a normal store wins.
        constexpr i32 nontemporalMinPixels = 128;

        // Fills one row span with non-temporal stores. The head pads to a
        // 16-byte boundary with ordinary stores (the address must be aligned
        // for the streaming instruction), the bulk streams 64 bytes at a time
        // and the tail falls back to ordinary stores.
        void fillOpaqueSpanNontemporal(u8* row, i32 begin, i32 end, Color color) {
#if CX_RASTER_NONTEMPORAL
            if (begin >= end) {
                return;
            }

            const u8 repeated[16] = {
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
                color.r,
                color.g,
                color.b,
                color.a,
            };
            const __m128i value = _mm_loadu_si128(reinterpret_cast<const __m128i*>(repeated));
            u8* dest = row + static_cast<size_t>(begin) * 4;
            size_t pixels = static_cast<size_t>(end - begin);

            while (pixels > 0 && (reinterpret_cast<size_t>(dest) & 15u) != 0u) {
                __builtin_memcpy(dest, repeated, 4);
                dest += 4;
                --pixels;
            }

            while (pixels >= 16) {
                _mm_stream_si128(reinterpret_cast<__m128i*>(dest), value);
                _mm_stream_si128(reinterpret_cast<__m128i*>(dest + 16), value);
                _mm_stream_si128(reinterpret_cast<__m128i*>(dest + 32), value);
                _mm_stream_si128(reinterpret_cast<__m128i*>(dest + 48), value);
                dest += 64;
                pixels -= 16;
            }

            while (pixels >= 4) {
                __builtin_memcpy(dest, repeated, 16);
                dest += 16;
                pixels -= 4;
            }

            while (pixels > 0) {
                __builtin_memcpy(dest, repeated, 4);
                dest += 4;
                --pixels;
            }
#else
            fillOpaqueSpan(row, begin, end, color);
#endif
        }

        // Makes streamed stores visible to every later read on this core (the
        // next draw command, a test reading the canvas, present()).
        void flushNontemporalStores() {
#if CX_RASTER_NONTEMPORAL
            _mm_sfence();
#endif
        }

        // A span where every pixel is fully covered. Opaque colors take the
        // direct store path; anything else still needs the alpha blend, with
        // coverage fixed at 255.
        void fillFullSpan(u8* row, i32 begin, i32 end, Color color, bool opaque) {
            if (begin >= end) {
                return;
            }
            if (opaque) {
                fillOpaqueSpan(row, begin, end, color);
                return;
            }

            u8* dest = row + static_cast<size_t>(begin) * 4;

            for (i32 px = begin; px < end; ++px, dest += 4) {
                blendPixel(dest, color, 255);
            }
        }

        // Pixels whose column is only partially covered (a fractional right or
        // left edge). `verticalCoverage` is the row's exact y overlap: 1 for a
        // whole row, a fraction on the first/last row.
        void fillPartialColumns(u8* row, i32 begin, i32 end, f32 x0, f32 x1, Color color, f32 verticalCoverage) {
            for (i32 px = begin; px < end; ++px) {
                const f32 columnLeft = static_cast<f32>(px);
                const f32 columnRight = columnLeft + 1.0f;
                const f32 overlapX = minValue(x1, columnRight) - maxValue(x0, columnLeft);

                if (overlapX <= 0.0f) {
                    continue;
                }

                const u32 coverage = static_cast<u32>(overlapX * verticalCoverage * 255.0f + 0.5f);

                if (coverage != 0) {
                    blendPixel(row + static_cast<size_t>(px) * 4, color, coverage);
                }
            }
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

            // Pixels wholly inside the rectangle on both axes: straight fill.
            // Everything else keeps the exact per-pixel area coverage of the
            // M0 path, so edge pixels still rasterize byte for byte as before.
            const i32 ix0 = maxValue(px0, ceilToI32(x0));
            const i32 ix1 = minValue(px1, floorToI32(x1));
            const i32 iy0 = maxValue(py0, ceilToI32(y0));
            const i32 iy1 = minValue(py1, floorToI32(y1));
            const bool opaque = color.a == 255;
            const bool hasInterior = ix0 < ix1 && iy0 < iy1;
            const bool streaming = opaque && hasInterior && ix1 - ix0 >= nontemporalMinPixels;

            for (i32 py = py0; py < py1; ++py) {
                const f32 rowTop = static_cast<f32>(py);
                const f32 rowBottom = rowTop + 1.0f;
                const f32 overlapY = minValue(y1, rowBottom) - maxValue(y0, rowTop);

                if (overlapY <= 0.0f) {
                    continue;
                }

                u8* row = canvas.row(py);

                if (hasInterior && py >= iy0 && py < iy1) {
                    fillPartialColumns(row, px0, ix0, x0, x1, color, 1.0f);

                    if (streaming) {
                        fillOpaqueSpanNontemporal(row, ix0, ix1, color);
                    } else {
                        fillFullSpan(row, ix0, ix1, color, opaque);
                    }

                    fillPartialColumns(row, ix1, px1, x0, x1, color, 1.0f);
                } else {
                    fillPartialColumns(row, px0, px1, x0, x1, color, overlapY);
                }
            }

            if (streaming) {
                flushNontemporalStores();
            }
        }

        bool insideRound(f32 px, f32 py, f32 x0, f32 y0, f32 x1, f32 y1, f32 radius) {
            const f32 cx = clampValue(px, x0 + radius, x1 - radius);
            const f32 cy = clampValue(py, y0 + radius, y1 - radius);
            const f32 dx = px - cx;
            const f32 dy = py - cy;

            return dx * dx + dy * dy <= radius * radius;
        }

        // One row span of a rounded rectangle, sampled on the 8x8 grid. Only
        // pixels the shape may partially cover are passed here.
        //
        // A pixel that lies entirely outside the rounded shape's inner
        // rectangle (both axes) sees one corner centre only, so its coverage is
        // decided exactly by the box-to-circle distance test below: wholly
        // inside or wholly outside pixels skip the 64 samples, and only the
        // band that crosses the arc is sampled. The resulting coverage values
        // are the same as sampling every pixel.
        void sampleRoundSpan(u8* row, i32 begin, i32 end, i32 py, f32 x0, f32 y0, f32 x1, f32 y1, f32 corner, Color color, bool opaque) {
            const f32 innerX0 = x0 + corner;
            const f32 innerY0 = y0 + corner;
            const f32 innerX1 = x1 - corner;
            const f32 innerY1 = y1 - corner;
            const f32 radiusSquared = corner * corner;

            for (i32 px = begin; px < end; ++px) {
                const f32 px0 = static_cast<f32>(px);
                const f32 px1 = px0 + 1.0f;
                const f32 py0 = static_cast<f32>(py);
                const f32 py1 = py0 + 1.0f;

                // Only a pixel strictly outside the inner rectangle on both axes
                // has a single corner centre for all of its samples.
                if ((px1 <= innerX0 || px0 >= innerX1) && (py1 <= innerY0 || py0 >= innerY1)) {
                    const f32 cx = clampValue((px0 + px1) * 0.5f, innerX0, innerX1);
                    const f32 cy = clampValue((py0 + py1) * 0.5f, innerY0, innerY1);
                    const f32 nearX = cx - clampValue(cx, px0, px1);
                    const f32 nearY = cy - clampValue(cy, py0, py1);
                    const f32 farX = maxValue(cx - px0, px1 - cx);
                    const f32 farY = maxValue(cy - py0, py1 - cy);
                    const f32 farSquared = farX * farX + farY * farY;

                    if (farSquared <= radiusSquared) {
                        fillFullSpan(row, px, px + 1, color, opaque);
                        continue;
                    }

                    const f32 nearSquared = nearX * nearX + nearY * nearY;

                    if (nearSquared > radiusSquared) {
                        continue;
                    }
                }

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

            // The rounded shape is a rectangle with a corner square per corner:
            // every pixel outside the four corner squares is fully covered, so
            // only the corners need the 8x8 sample grid. A pixel column right of
            // the left corner square is inside the shape at every y (and vice
            // versa for rows below the top corners), which is why a row can be
            // split into [sample][straight fill][sample].
            const i32 ix0 = maxValue(px0, ceilToI32(x0));
            const i32 ix1 = minValue(px1, floorToI32(x1));
            const i32 iy0 = maxValue(py0, ceilToI32(y0));
            const i32 iy1 = minValue(py1, floorToI32(y1));
            // A capsule (width == 2 * corner) makes the two straight-edge
            // bounds collapse; rounding can even cross them by one ULP. Keep
            // the straight span empty rather than negative: an inverted span
            // would sample the same pixels on both sides and blend twice.
            const auto clampSpan = [](i32& begin, i32& end, i32 low, i32 high) {
                begin = begin < low ? low : (begin > high ? high : begin);
                end = end < low ? low : (end > high ? high : end);

                if (end < begin) {
                    end = begin;
                }
            };
            i32 bx0 = maxValue(ix0, ceilToI32(x0 + corner));
            i32 bx1 = minValue(ix1, floorToI32(x1 - corner));
            i32 by0 = maxValue(iy0, ceilToI32(y0 + corner));
            i32 by1 = minValue(iy1, floorToI32(y1 - corner));

            clampSpan(bx0, bx1, ix0, ix1);
            clampSpan(by0, by1, iy0, iy1);
            const bool opaque = color.a == 255;
            const bool hasInterior = ix0 < ix1 && iy0 < iy1;

            for (i32 py = py0; py < py1; ++py) {
                u8* row = canvas.row(py);

                if (!hasInterior || py < iy0 || py >= iy1) {
                    sampleRoundSpan(row, px0, px1, py, x0, y0, x1, y1, corner, color, opaque);
                    continue;
                }

                const bool wide = py >= by0 && py < by1;
                const i32 straight0 = wide ? ix0 : bx0;
                const i32 straight1 = wide ? ix1 : bx1;

                sampleRoundSpan(row, px0, straight0, py, x0, y0, x1, y1, corner, color, opaque);
                fillFullSpan(row, straight0, straight1, color, opaque);
                sampleRoundSpan(row, straight1, px1, py, x0, y0, x1, y1, corner, color, opaque);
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
            stl::Buffer subpixel;      // RGB subpixel coverage (ClearType-style runs)
            stl::Buffer rgba;          // premultiplied color coverage (color glyph runs)
            stl::Vector<Glyph> glyphs; // shaped glyphs, reused the same way
            u8 maskGamma[256][256];    // Skia-style coverage -> gamma-corrected alpha table
            bool maskGammaReady = false;
        };

        // Skia's SkMaskGamma pre-blend: a gamma-incorrect sRGB alpha blend
        // makes light text on a dark background look thinner than the same
        // text in Chromium-based editors. The table maps a linear coverage
        // byte through a source-channel-specific sRGB/contrast correction;
        // built once because contrast (0.5) and the sRGB transfer are fixed.
        void buildMaskGamma(TextScratch& scratch) noexcept {
            constexpr f32 contrast = 0.5f;
            constexpr f32 linearCutoff = 0.04045f;
            constexpr f32 gammaCutoff = 0.0031308f;

            const auto toLinear = [](f32 value) noexcept -> f32 {
                return value <= linearCutoff
                    ? value / 12.92f
                    : __builtin_powf((value + 0.055f) / 1.055f, 2.4f);
            };
            const auto fromLinear = [](f32 value) noexcept -> f32 {
                return value <= gammaCutoff
                    ? value * 12.92f
                    : 1.055f * __builtin_powf(value, 1.0f / 2.4f) - 0.055f;
            };

            for (u32 srcI = 0u; srcI < 256u; ++srcI) {
                const f32 src = static_cast<f32>(srcI) / 255.0f;
                const f32 linSrc = toLinear(src);
                const f32 dst = 1.0f - src;
                const f32 linDst = toLinear(dst);
                const f32 adjustedContrast = contrast * linDst;
                const bool nearNeutral = src - dst < (1.0f / 256.0f) && dst - src < (1.0f / 256.0f);

                for (u32 i = 0u; i < 256u; ++i) {
                    const f32 raw = static_cast<f32>(i) / 255.0f;
                    const f32 srca = raw + (1.0f - raw) * adjustedContrast * raw;
                    f32 result = srca;

                    if (!nearNeutral) {
                        const f32 dsta = 1.0f - srca;
                        const f32 linOut = linSrc * srca + dsta * linDst;
                        const f32 out = fromLinear(linOut);
                        result = (out - dst) / (src - dst);
                    }

                    if (result < 0.0f) {
                        result = 0.0f;
                    } else if (result > 1.0f) {
                        result = 1.0f;
                    }

                    scratch.maskGamma[srcI][i] = static_cast<u8>(static_cast<u32>(result * 255.0f + 0.5f));
                }
            }

            scratch.maskGammaReady = true;
        }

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
        void drawText(Canvas& canvas, const DrawCommand& command, const TextBackend& backend, Rect canvasRect, Damage const* damage) noexcept {
            const TextStyle style = command.style.size > 0.0f ? command.style : defaultTextStyle();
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

            const bool colorRun = shaped.colorGlyphs != 0;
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
            // A run with color glyphs (an emoji from a fallback face) takes the
            // premultiplied RGBA path instead: the backend supplies the palette
            // or bitmap colors, and the blend below is a plain source-over.
            u8* rgba = nullptr;
            u8* subpixel = nullptr;

            if (!colorRun && !style.grayscale && maskBytes <= maxTextMaskBytes / 3u) {
                scratch.subpixel.grow(maskBytes * 3u);
                subpixel = static_cast<u8*>(scratch.subpixel.mutData());

                if (subpixel == nullptr || !backend.rasterizeSubpixel(shaped, Point{0.0f, 0.0f}, subpixel, maskWidth, maskHeight, maskWidth * 3)) {
                    subpixel = nullptr;
                }
            }

            if (colorRun) {
                const size_t rgbaBytes = maskBytes * 4u;

                if (rgbaBytes > maxTextMaskBytes) {
                    return;
                }

                scratch.rgba.grow(rgbaBytes);
                rgba = static_cast<u8*>(scratch.rgba.mutData());

                if (rgba == nullptr) {
                    return;
                }
                if (!backend.rasterizeColor(shaped, Point{0.0f, 0.0f}, command.color, rgba, maskWidth, maskHeight, maskWidth * 4)) {
                    return;
                }
            } else if (subpixel == nullptr && !backend.rasterize(shaped, Point{0.0f, 0.0f}, mask, maskWidth, maskHeight, maskWidth)) {
                return;
            }

            if ((subpixel != nullptr || style.grayscale) && !scratch.maskGammaReady) {
                buildMaskGamma(scratch);
            }

            PixelRect scissors[Damage::maxRects];
            const u32 scissorCount = clipScissors(command, canvasRect, canvas.width, canvas.height, damage, scissors);

            if (scissorCount == 0) {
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

            for (u32 s = 0; s < scissorCount; ++s) {
                const PixelRect& scissor = scissors[s];
                const i64 left = maxValue(static_cast<i64>(scissor.x0), static_cast<i64>(baseX));
                const i64 top = maxValue(static_cast<i64>(scissor.y0), static_cast<i64>(baseY));
                const i64 right = minValue(static_cast<i64>(scissor.x1), static_cast<i64>(baseX) + static_cast<i64>(maskWidth));
                const i64 bottom = minValue(static_cast<i64>(scissor.y1), static_cast<i64>(baseY) + static_cast<i64>(maskHeight));

                if (left >= right || top >= bottom) {
                    continue;
                }

                // The scissor is already clamped to the canvas, so every write
                // below stays inside the pixel area and stride padding is never
                // touched.
                for (i32 y = static_cast<i32>(top); y < static_cast<i32>(bottom); ++y) {
                    const u8* maskRow = subpixel == nullptr ? mask + static_cast<size_t>(y - baseY) * static_cast<size_t>(maskWidth) : nullptr;
                    const u8* subpixelRow = subpixel != nullptr ? subpixel + static_cast<size_t>(y - baseY) * static_cast<size_t>(maskWidth) * 3u : nullptr;
                    u8* row = canvas.row(y);

                    const u8* rgbaRow = colorRun ? rgba + static_cast<size_t>(y - baseY) * static_cast<size_t>(maskWidth) * 4u : nullptr;

                    for (i32 x = static_cast<i32>(left); x < static_cast<i32>(right); ++x) {
                        if (colorRun) {
                            const u8* source = rgbaRow + static_cast<size_t>(x - baseX) * 4u;

                            if (source[3] != 0) {
                                blendPremultiplied(row + static_cast<size_t>(x) * 4, source);
                            }

                            continue;
                        }

                        if (subpixelRow != nullptr) {
                            const u8* cover = subpixelRow + static_cast<size_t>(x - baseX) * 3u;

                            if ((cover[0] | cover[1] | cover[2]) != 0) {
                                blendPixelSubpixel(
                                    row + static_cast<size_t>(x) * 4,
                                    command.color,
                                    scratch.maskGamma[command.color.r][cover[0]],
                                    scratch.maskGamma[command.color.g][cover[1]],
                                    scratch.maskGamma[command.color.b][cover[2]]
                                );
                            }

                            continue;
                        }

                        u32 coverage = maskRow[x - baseX];

                        if (coverage != 0) {
                            // Terminal/grayscale text follows Chromium's A8
                            // mask pre-blend: Skia applies the foreground's
                            // green-channel mask gamma table to coverage, so
                            // light-on-dark stems keep their hinted weight.
                            if (style.grayscale) {
                                coverage = scratch.maskGamma[command.color.g][coverage];
                            }
                            blendPixel(row + static_cast<size_t>(x) * 4, command.color, coverage);
                        }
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

    namespace {
        void rasterizeImpl(DrawList const& list, Canvas& canvas, TextBackend const* backend, Damage const* damage) noexcept {
            if (canvas.empty() || list.empty()) {
                return;
            }

            const Rect canvasRect{
                0.0f,
                0.0f,
                static_cast<f32>(canvas.width),
                static_cast<f32>(canvas.height),
            };
            const i32 width = canvas.width;
            const i32 height = canvas.height;

            for (const DrawCommand& command : list.commands()) {
                switch (command.kind) {
                    case DrawCommandKind::Rect:
                    case DrawCommandKind::Round: {
                        // One fill per damage rect: the damage pixel set is
                        // disjoint, so a pixel is never blended twice and the
                        // per-pixel coverage is the undamaged one.
                        PixelRect scissors[Damage::maxRects];
                        const u32 scissorCount = clipScissors(command, canvasRect, width, height, damage, scissors);

                        for (u32 i = 0; i < scissorCount; ++i) {
                            if (command.kind == DrawCommandKind::Rect) {
                                fillRect(canvas, scissors[i], command.rect, command.color);
                            } else {
                                fillRound(canvas, scissors[i], command.rect, command.radius, command.color);
                            }
                        }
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
                            drawText(canvas, command, *backend, canvasRect, damage);
                        }
                        break;
                    case DrawCommandKind::Image:
                        // No image decoder yet. The dump still records the command.
                        break;
                }
            }
        }
    }

    void rasterize(DrawList const& list, Canvas& canvas, TextBackend const* backend) noexcept {
        rasterizeImpl(list, canvas, backend, nullptr);
    }

    void rasterize(DrawList const& list, Canvas& canvas, Damage const& damage) noexcept {
        rasterizeImpl(list, canvas, nullptr, &damage);
    }

    void rasterize(DrawList const& list, Canvas& canvas, TextBackend const* backend, Damage const& damage) noexcept {
        rasterizeImpl(list, canvas, backend, &damage);
    }
}
