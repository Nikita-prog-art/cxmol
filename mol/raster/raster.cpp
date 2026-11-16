#include <mol/raster/raster.h>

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
    }

    void rasterize(DrawList const& list, Canvas& canvas) noexcept {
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
                case DrawCommandKind::Image:
                    // M0: no text backend and no image decoder yet. The dump
                    // still records these commands.
                    break;
            }
        }
    }
}
