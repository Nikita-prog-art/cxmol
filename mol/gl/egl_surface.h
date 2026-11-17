#pragma once

#include <mol/gl/surface.h>

#include <std/sys/types.h>

#if __has_include(<EGL/egl.h>) && __has_include(<EGL/eglext.h>)
#define CX_EGL_SURFACE_COMPILED_IN 1
#else
#define CX_EGL_SURFACE_COMPILED_IN 0
#endif

namespace cx::gl {
#if CX_EGL_SURFACE_COMPILED_IN
    // EGL surfaceless context (GLES 3.x) rendered into an RGBA8 FBO. Tests and
    // the cross-check use it when there is no display; it never opens a window.
    class EglSurface final : public GlSurface {
    public:
        EglSurface() noexcept;
        ~EglSurface() noexcept override;

        bool init(i32 width, i32 height) noexcept;
        bool valid() const noexcept;

        bool makeCurrent() override;
        GetProcAddress getProcAddress() override;
        i32 width() const override;
        i32 height() const override;
        u32 framebuffer() const override;
        void present(cx::Rect damage) override;
        void swap() override;

        // Reads the FBO as RGBA8, bottom-up (GL order); callers flip if needed.
        bool readPixels(u8* rgba8) noexcept;

        const char* versionString() const noexcept;
        const char* rendererString() const noexcept;

    private:
        void* display_ = nullptr;
        void* context_ = nullptr;
        u32 fbo_ = 0;
        u32 texture_ = 0;
        i32 width_ = 0;
        i32 height_ = 0;
        const char* version_ = "";
        const char* renderer_ = "";
    };
#endif
}
