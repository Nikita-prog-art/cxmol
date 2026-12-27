#pragma once

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <std/lib/buffer.h>
#include <std/sys/types.h>

namespace cx {
    class Host;
    class TextBackend;

    // Presents logical-coordinate DrawLists through the CPU rasterizer at the
    // host's physical pixel density.
    //
    // A HiDPI window has a logical size (Host::size()) and physical pixels
    // (Host::pixelSize()). Presenting a logical-size canvas makes the window
    // backend stretch it (Win32 uses nearest-neighbour StretchBlt), which turns
    // text and strokes into blocks. CpuPresenter removes that decision from the
    // app: it chooses the pixel/logical ratio (falling back to Host::dpiScale()),
    // scales display-list geometry, asks the TextBackend for masks at the
    // physical em, rasterizes into a canvas exactly pixelSize(), and presents it
    // 1:1. The 100% path is the direct rasterize + present, with no wrapper.
    //
    // One presenter owns one reusable physical frame and one scaled-DrawList
    // scratch; keep it on the stack (or in an arena) for the lifetime of a
    // window. The presented canvas is valid until the next present().
    // Optional hook called after rasterization and before Host::present().
    // The list is the effective display list whose geometry matches the
    // canvas pixels (density-scaled when the presenter is scaling). The
    // rasterizer leaves Image commands opaque, so an application can resolve
    // them (or paint other pixel-level overlays) here.
    using ImagePainter = void (*)(void* context, Canvas& canvas, DrawList const& list);

    class CpuPresenter {
    public:
        CpuPresenter() = default;
        CpuPresenter(const CpuPresenter&) = delete;
        CpuPresenter& operator=(const CpuPresenter&) = delete;

        // Paints `list` for `host` and presents the result. `list` and `backend`
        // stay in logical coordinates and logical style sizes; the presenter
        // does not mutate either. The target is pixelSize(); if that is empty or
        // still equals size() while dpiScale() > 1, logical * dpiScale is used
        // (this also covers embedded adapters that do not override pixelSize).
        // If `imagePainter` is non-null it runs on the physical canvas/list just
        // before the frame is handed to the host.
        void present(Host& host, DrawList const& list, TextBackend& backend,
                     ImagePainter imagePainter = nullptr, void* imageContext = nullptr);

        // Canvas last passed to Host::present(); empty before the first present
        // and after a presenter resize to zero. Borrowed: valid until the next
        // present().
        Canvas const& canvas() const noexcept {
            return canvas_;
        }

    private:
        stl::Buffer pixels_;
        Canvas canvas_{0, 0, 0, nullptr};
        i32 width_ = 0;
        i32 height_ = 0;
        DrawList scratch_;

        void resizeCanvas(Size size);
    };
}
