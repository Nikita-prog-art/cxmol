#pragma once

#include <mol/gl/surface.h>

#if defined(_WIN32)
namespace cx {
    // Hidden-window WGL surface: a 3.3-core context rendered into an RGBA8 FBO.
    // Used by the Windows cross-check (`todo.exe --compare/--bench4k`) and by
    // the Win32 host's GL path. No WGL/GL headers are required beyond mingw's
    // GL 1.1 ones: the context and every entry point come from wglGetProcAddress.
    class Win32GlSurface final : public gl::GlSurface {
    public:
        Win32GlSurface() noexcept;
        ~Win32GlSurface() noexcept override;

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

    private:
        void* hwnd_ = nullptr;
        void* dc_ = nullptr;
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
