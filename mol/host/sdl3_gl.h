#pragma once

#include <mol/gl/surface.h>

#if __has_include(<SDL3/SDL.h>)
#define CX_SDL_GL_COMPILED_IN 1
#else
#define CX_SDL_GL_COMPILED_IN 0
#endif

namespace cx {
    // Forces the offscreen SDL video driver before the first SDL_InitSubSystem,
    // so headless renderers never touch X11/Wayland/dconf. A no-op when SDL3 is
    // not compiled in.
    void sdl3glPreferOffscreen() noexcept;

#if CX_SDL_GL_COMPILED_IN
    // SDL3 window + GL context rendered into an RGBA8 FBO. The window works
    // headless (offscreen video driver) and with a real display; the FBO
    // readback is what the cross-checks use.
    class Sdl3GlSurface final : public gl::GlSurface {
    public:
        Sdl3GlSurface() noexcept;
        ~Sdl3GlSurface() noexcept override;

        bool init(i32 width, i32 height) noexcept;
        // Uses an existing SDL window (host-owned; not destroyed here) and its
        // default framebuffer instead of a private window + FBO.
        bool initFromWindow(void* window, i32 width, i32 height) noexcept;
        bool valid() const noexcept;

        bool makeCurrent() override;
        gl::GetProcAddress getProcAddress() override;
        i32 width() const override;
        i32 height() const override;
        u32 framebuffer() const override;
        void present(cx::Rect damage) override;
        void swap() override;

        // Bottom-up RGBA8 (GL order) of width_ x height_. For a windowed
        // surface (framebuffer 0) that is the back buffer of the window; read
        // it after draw() and before swap().
        bool readPixels(u8* rgba8) noexcept;
        // Explicit extent, for a HiDPI window whose physical pixel size differs
        // from the logical size the surface was created with (the surface's
        // framebuffer is the window either way).
        bool readPixels(u8* rgba8, i32 width, i32 height) noexcept;

        // Number of swap() calls that reached the window. A live gate uses it
        // as the present counter.
        u64 swapCount() const noexcept;

        const char* versionString() const noexcept;
        const char* rendererString() const noexcept;
        void* windowHandle() const noexcept;

    private:
        void* window_ = nullptr;
        void* context_ = nullptr;
        bool ownsWindow_ = false;
        u32 fbo_ = 0;
        u32 texture_ = 0;
        i32 width_ = 0;
        i32 height_ = 0;
        u64 swaps_ = 0;
        const char* version_ = "";
        const char* renderer_ = "";
    };
#endif
}
