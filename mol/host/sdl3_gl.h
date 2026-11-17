#pragma once

#include <mol/gl/surface.h>

#if __has_include(<SDL3/SDL.h>)
#define CX_SDL_GL_COMPILED_IN 1
#else
#define CX_SDL_GL_COMPILED_IN 0
#endif

#if CX_SDL_GL_COMPILED_IN
namespace cx {
    // SDL3 window + GL context rendered into an RGBA8 FBO. On this box the
    // window is created with the "offscreen" video driver when no display is
    // set, so the same code path works headless (tests, --compare, --bench4k)
    // and with a real window (interactive). The surface presents by swapping
    // the GL window; the FBO readback is what the cross-checks use.
    // Forces the offscreen SDL video driver before the first SDL_InitSubSystem,
    // so headless renderers never touch X11/Wayland/dconf. No-op otherwise.
    void sdl3glPreferOffscreen() noexcept;

    class Sdl3GlSurface final : public gl::GlSurface {
    public:
        Sdl3GlSurface() noexcept;
        ~Sdl3GlSurface() noexcept override;

        bool init(i32 width, i32 height) noexcept;
        bool valid() const noexcept;

        bool makeCurrent() override;
        gl::GetProcAddress getProcAddress() override;
        i32 width() const override;
        i32 height() const override;
        u32 framebuffer() const override;
        void present(cx::Rect damage) override;
        void swap() override;

        // Bottom-up RGBA8 (GL order).
        bool readPixels(u8* rgba8) noexcept;

        const char* versionString() const noexcept;
        const char* rendererString() const noexcept;
        void* windowHandle() const noexcept;

    private:
        void* window_ = nullptr;
        void* context_ = nullptr;
        u32 fbo_ = 0;
        u32 texture_ = 0;
        i32 width_ = 0;
        i32 height_ = 0;
        const char* version_ = "";
        const char* renderer_ = "";
    };
}
#endif
