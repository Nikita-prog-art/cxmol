#pragma once

#include <mol/gl/gl_api.h>
#include <mol/paint/geom.h>

#include <std/sys/types.h>

namespace cx::gl {
    // What a host lends the renderer: a current-able GL context and the target
    // it draws into. Offscreen surfaces (tests, cross-checks) use their own FBO;
    // a window host returns 0 for the default framebuffer and presents by
    // swapping.
    class GlSurface {
    public:
        GlSurface() noexcept = default;
        GlSurface(const GlSurface&) = delete;
        GlSurface& operator=(const GlSurface&) = delete;
        virtual ~GlSurface() noexcept;

        virtual bool makeCurrent() = 0;
        virtual GetProcAddress getProcAddress() = 0;
        virtual i32 width() const = 0;
        virtual i32 height() const = 0;

        // Framebuffer object the renderer binds before drawing (0 = default).
        virtual u32 framebuffer() const = 0;

        // Presents the given region; offscreen surfaces do nothing (the test
        // reads the FBO). Damage is in top-left window coordinates.
        virtual void present(cx::Rect damage) = 0;

        // Windowed surfaces swap buffers; offscreen ones are no-ops.
        virtual void swap() = 0;
    };
}
