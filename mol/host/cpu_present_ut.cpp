#include <mol/host/cpu_present.h>

#include <mol/host/host.h>
#include <mol/text/text.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    struct ScaleTestHost final: cx::Host {
        cx::Size logical{500.0f, 300.0f};
        cx::Size pixels{750.0f, 450.0f};
        cx::f32 scale = 1.5f;
        cx::Size presentedSize{0.0f, 0.0f};
        cx::Canvas presented{0, 0, 0, nullptr};
        u8 firstAlphaAtPresent = 0;

        cx::Size size() const noexcept override {
            return logical;
        }

        cx::f32 dpiScale() const noexcept override {
            return scale;
        }

        cx::Size pixelSize() const noexcept override {
            return pixels;
        }

        bool poll(cx::Event&) override {
            return false;
        }

        bool wait(u64) override {
            return false;
        }

        void present(cx::Canvas const& canvas) override {
            presentedSize = cx::Size{static_cast<cx::f32>(canvas.width), static_cast<cx::f32>(canvas.height)};
            presented = canvas;
            firstAlphaAtPresent = canvas.width > 0 && canvas.height > 0 && canvas.pixels != nullptr ? canvas.pixels[3] : 0;
        }
    };

    struct RecordingTextBackend final: cx::TextBackend {
        mutable cx::f32 lastShapeSize = 0.0f;

        bool match(StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(StringView, cx::TextStyle style, cx::Glyph* = nullptr, size_t = 0u) const noexcept override {
            lastShapeSize = style.size;
            cx::ShapedText shaped{};
            return shaped;
        }

        bool rasterize(const cx::ShapedText&, cx::Point, u8*, i32, i32, i32) const noexcept override {
            return false;
        }

        cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
            return cx::TextMetrics{style.size * 0.5f, style.size, style.size * 0.25f, style.size * 1.3f};
        }
    };

    u8 alphaAt(cx::Canvas const& canvas, i32 x, i32 y) {
        const u8* pixel = canvas.pixels + static_cast<size_t>(y) * static_cast<size_t>(canvas.stride) + static_cast<size_t>(x) * 4u;
        return pixel[3];
    }

    struct ImageHookContext {
        i32 calls = 0;
        cx::Rect imageRect{};
        i32 canvasWidth = 0;
        i32 canvasHeight = 0;
    };

    void paintImageHook(void* context, cx::Canvas& canvas, cx::DrawList const& list) {
        ImageHookContext& hook = *static_cast<ImageHookContext*>(context);
        ++hook.calls;
        hook.canvasWidth = canvas.width;
        hook.canvasHeight = canvas.height;
        for (size_t i = 0; i < list.commands().length(); ++i) {
            const cx::DrawCommand& command = list.commands()[i];
            if (command.kind == cx::DrawCommandKind::Image) {
                hook.imageRect = command.rect;
                break;
            }
        }
        if (canvas.width > 0 && canvas.height > 0 && canvas.pixels != nullptr) {
            canvas.pixels[0] = 0;
            canvas.pixels[1] = 0;
            canvas.pixels[2] = 0;
            canvas.pixels[3] = 255;
        }
    }
}

STD_TEST_SUITE(HostCpuPresenter) {
    STD_TEST(ScalesTheDisplayListAndTextToThePhysicalCanvas) {
        ScaleTestHost host;
        RecordingTextBackend backend;
        cx::CpuPresenter presenter;
        cx::DrawList list;
        list.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, cx::Color{255, 255, 255, 255});

        presenter.present(host, list, backend);
        STD_INSIST(host.presentedSize.w == 750.0f);
        STD_INSIST(host.presentedSize.h == 450.0f);
        STD_INSIST(presenter.canvas().width == 750);
        STD_INSIST(presenter.canvas().height == 450);
        STD_INSIST(alphaAt(host.presented, 120, 120) == 255);
        STD_INSIST(alphaAt(host.presented, 160, 160) == 0);

        cx::DrawList textList;
        textList.text(cx::Point{0.0f, 0.0f}, StringView(u8"x"), cx::Color{255, 255, 255, 255}, cx::TextStyle{13.0f, 400.0f, false, cx::FontFamily::Default});
        presenter.present(host, textList, backend);
        STD_INSIST(backend.lastShapeSize == 19.5f);

        // Adapters that leave pixelSize at its logical default still get a
        // physical target derived from dpiScale().
        host.pixels = host.logical;
        host.scale = 1.5f;
        presenter.present(host, list, backend);
        STD_INSIST(host.presentedSize.w == 750.0f);
        STD_INSIST(host.presentedSize.h == 450.0f);
        STD_INSIST(alphaAt(host.presented, 120, 120) == 255);
        STD_INSIST(alphaAt(host.presented, 160, 160) == 0);

        host.scale = 1.0f;
        presenter.present(host, list, backend);
        STD_INSIST(host.presentedSize.w == 500.0f);
        STD_INSIST(host.presentedSize.h == 300.0f);
        STD_INSIST(alphaAt(host.presented, 120, 120) == 0);
    }

    STD_TEST(RunsImagePainterOnThePhysicalCanvasBeforePresent) {
        ScaleTestHost host;
        RecordingTextBackend backend;
        cx::CpuPresenter presenter;
        cx::DrawList list;
        list.image(cx::Rect{10.0f, 20.0f, 30.0f, 40.0f}, cx::ImageHandle{7});
        ImageHookContext hook;

        presenter.present(host, list, backend, &paintImageHook, &hook);
        STD_INSIST(hook.calls == 1);
        STD_INSIST(hook.canvasWidth == 750 && hook.canvasHeight == 450);
        STD_INSIST(hook.imageRect.x == 15.0f && hook.imageRect.y == 30.0f);
        STD_INSIST(hook.imageRect.w == 45.0f && hook.imageRect.h == 60.0f);
        STD_INSIST(host.firstAlphaAtPresent == 255);
        STD_INSIST(host.presentedSize.w == 750.0f && host.presentedSize.h == 450.0f);

        host.scale = 1.0f;
        host.pixels = host.logical;
        host.firstAlphaAtPresent = 0;
        presenter.present(host, list, backend, &paintImageHook, &hook);
        STD_INSIST(hook.calls == 2);
        STD_INSIST(hook.canvasWidth == 500 && hook.canvasHeight == 300);
        STD_INSIST(hook.imageRect.x == 10.0f && hook.imageRect.y == 20.0f);
        STD_INSIST(hook.imageRect.w == 30.0f && hook.imageRect.h == 40.0f);
        STD_INSIST(host.firstAlphaAtPresent == 255);
        STD_INSIST(host.presentedSize.w == 500.0f && host.presentedSize.h == 300.0f);
    }
}
