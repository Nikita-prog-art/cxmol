#include <mol/host/cpu_present.h>

#include <mol/host/host.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>

namespace cx {
    namespace {
        // The CPU rasterizer has no transform: it paints canvas pixels. A
        // display list therefore has to be replayed with its geometry at the
        // physical density; text styles stay logical because this wrapper
        // scales the em when the backend shapes and measures.
        struct ScaledTextBackend final: TextBackend {
            TextBackend const* inner = nullptr;
            f32 scale = 1.0f;

            ScaledTextBackend(TextBackend const* source, f32 density)
                : inner(source)
                , scale(density) {
            }

            bool valid() const noexcept override {
                return inner->valid();
            }

            stl::StringView lastErrorStep() const noexcept override {
                return inner->lastErrorStep();
            }

            bool match(stl::StringView family) const noexcept override {
                return inner->match(family);
            }

            ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override {
                style.size *= scale;
                return inner->shape(text, style, glyphs, capacity);
            }

            bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
                return inner->rasterize(shaped, origin, mask, width, height, stride);
            }

            bool rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
                return inner->rasterizeSubpixel(shaped, origin, mask, width, height, stride);
            }

            bool covers(u32 codepoint) const noexcept override {
                return inner->covers(codepoint);
            }

            bool hasColor() const noexcept override {
                return inner->hasColor();
            }

            bool rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept override {
                return inner->rasterizeColor(shaped, origin, textColor, rgba, width, height, stride);
            }

            f32 lineAdvance(stl::StringView text, TextStyle style) const noexcept override {
                style.size *= scale;
                return inner->lineAdvance(text, style);
            }

            TextMetrics metrics(TextStyle style) const noexcept override {
                style.size *= scale;
                return inner->metrics(style);
            }
        };

        f32 effectiveScale(Size logical, Size pixels, f32 dpiHint) noexcept {
            f32 scale = dpiHint > 0.0f ? dpiHint : 1.0f;

            if (logical.w > 0.0f && pixels.w > 0.0f && logical.h > 0.0f && pixels.h > 0.0f) {
                const f32 ratioW = pixels.w / logical.w;
                const f32 ratioH = pixels.h / logical.h;

                if (ratioW > 1.0f || ratioH > 1.0f) {
                    scale = ratioW > ratioH ? ratioW : ratioH;
                }
            }

            return scale > 1.0f ? scale : 1.0f;
        }

        void scaleDrawList(DrawList const& source, f32 scale, DrawList& out) {
            out.clear();

            const auto scaledRect = [scale](Rect value) noexcept {
                return Rect{value.x * scale, value.y * scale, value.w * scale, value.h * scale};
            };
            const auto scaledPoint = [scale](Point value) noexcept {
                return Point{value.x * scale, value.y * scale};
            };

            for (size_t i = 0; i < source.size(); ++i) {
                const DrawCommand& command = source.commands()[i];

                switch (command.kind) {
                    case DrawCommandKind::Rect:
                        out.rect(scaledRect(command.rect), command.color);
                        break;
                    case DrawCommandKind::Round:
                        out.round(scaledRect(command.rect), command.radius * scale, command.color);
                        break;
                    case DrawCommandKind::Text:
                        out.text(scaledPoint(command.point), command.text, command.color, command.style);
                        break;
                    case DrawCommandKind::Clip:
                        out.clip(scaledRect(command.rect));
                        break;
                    case DrawCommandKind::Unclip:
                        out.unclip();
                        break;
                    case DrawCommandKind::Image:
                        out.image(scaledRect(command.rect), command.image);
                        break;
                }
            }
        }
    }

    void CpuPresenter::resizeCanvas(Size size) {
        const i32 width = size.w > 0.0f ? static_cast<i32>(size.w + 0.5f) : 0;
        const i32 height = size.h > 0.0f ? static_cast<i32>(size.h + 0.5f) : 0;

        if (width == width_ && height == height_) {
            return;
        }

        width_ = width;
        height_ = height;
        const i32 stride = width > 0 ? width * 4 : 0;
        const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(height > 0 ? height : 0);

        if (bytes == 0u) {
            pixels_.reset();
            canvas_ = Canvas{0, 0, 0, nullptr};
            return;
        }

        pixels_.zero(bytes);
        canvas_ = Canvas{width, height, stride, static_cast<u8*>(pixels_.mutData())};
    }

    void CpuPresenter::present(Host& host, DrawList const& list, TextBackend& backend,
                               ImagePainter imagePainter, void* imageContext) {
        const Size logical = host.size();
        Size pixels = host.pixelSize();
        const f32 scale = effectiveScale(logical, pixels, host.dpiScale());

        if (!(pixels.w > 0.0f) || !(pixels.h > 0.0f)) {
            pixels = logical;
        }

        // Some embedded adapters report only logical size() and leave the
        // default pixelSize() (which equals size) while dpiScale() is > 1. The
        // physical canvas they present into is size * dpiScale, so derive that
        // shape rather than scaling a logical canvas and clipping it.
        if (scale > 1.0f && logical.w > 0.0f && logical.h > 0.0f && pixels.w == logical.w && pixels.h == logical.h) {
            pixels = Size{logical.w * scale, logical.h * scale};
        }

        if (!(scale > 1.0f)) {
            resizeCanvas(logical);
            rasterize(list, canvas_, &backend);
            if (imagePainter != nullptr) {
                imagePainter(imageContext, canvas_, list);
            }
            host.present(canvas_);
            return;
        }

        if (!(pixels.w > 0.0f) || !(pixels.h > 0.0f)) {
            resizeCanvas(Size{0.0f, 0.0f});
            if (imagePainter != nullptr) {
                imagePainter(imageContext, canvas_, list);
            }
            host.present(canvas_);
            return;
        }

        scaleDrawList(list, scale, scratch_);
        ScaledTextBackend scaled{&backend, scale};
        resizeCanvas(pixels);
        rasterize(scratch_, canvas_, &scaled);
        if (imagePainter != nullptr) {
            imagePainter(imageContext, canvas_, scratch_);
        }
        host.present(canvas_);
    }
}
