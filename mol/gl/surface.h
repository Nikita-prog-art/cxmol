#pragma once

#include <mol/gl/gl_api.h>
#include <mol/paint/geom.h>
#include <mol/render/renderer.h>

#include <std/sys/types.h>

namespace cx::gl {
    // What a host lends the renderer: a current-able GL context and the target
    // it draws into. Offscreen surfaces (tests, cross-checks) use their own FBO;
    // a window host returns 0 for the default framebuffer and presents by
    // swapping.
    //
    // `begin()` is the seam's spelling of `makeCurrent()`; GL itself needs the
    // entry-point loader, which is why the GL-specific accessors stay here.
    class GlSurface: public cx::render::Surface {
    public:
        GlSurface() noexcept = default;
        GlSurface(const GlSurface&) = delete;
        GlSurface& operator=(const GlSurface&) = delete;
        ~GlSurface() noexcept override;

        virtual bool makeCurrent() = 0;
        virtual GetProcAddress getProcAddress() = 0;
        i32 width() const override = 0;
        i32 height() const override = 0;
        void present(cx::Rect damage) override = 0;
        void swap() override = 0;

        bool begin() override {
            return makeCurrent();
        }

        // Framebuffer object the renderer binds before drawing (0 = default).
        virtual u32 framebuffer() const = 0;
    };
}
