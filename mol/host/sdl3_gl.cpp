#include <mol/host/sdl3_gl.h>

#if !CX_SDL_GL_COMPILED_IN
namespace cx {
    void sdl3glPreferOffscreen() noexcept {
    }
}
#else
#include <mol/gl/gl_api.h>

#include <SDL3/SDL.h>

#include <cstdlib>

namespace {
    // The GL entry points SDL resolves: the platform's GetProcAddress, which is
    // complete for GL 1.1 as well (unlike wglGetProcAddress).
    void* sdlProc(char const* name) {
        return reinterpret_cast<void*>(SDL_GL_GetProcAddress(name));
    }

    bool ensureVideoSubsystem() {
        if (SDL_WasInit(SDL_INIT_VIDEO)) {
            return true;
        }

        const char* display = std::getenv("DISPLAY");
        const char* wayland = std::getenv("WAYLAND_DISPLAY");
        if ((display == nullptr || *display == '\0') && (wayland == nullptr || *wayland == '\0')) {
            // No display: the offscreen driver still creates a window and a GL
            // context, which is exactly what the headless cross-checks need.
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        }

        return SDL_InitSubSystem(SDL_INIT_VIDEO);
    }

    bool setEs30Profile() {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);

        return true;
    }

    bool setCore33Profile() {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);

        return true;
    }
}

namespace cx {
    void sdl3glPreferOffscreen() noexcept {
        if (!SDL_WasInit(SDL_INIT_VIDEO)) {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        }
    }

    Sdl3GlSurface::Sdl3GlSurface() noexcept = default;

    Sdl3GlSurface::~Sdl3GlSurface() noexcept {
        if (context_ != nullptr) {
            SDL_GL_DestroyContext(static_cast<SDL_GLContext>(context_));
        }
        if (ownsWindow_ && window_ != nullptr) {
            SDL_DestroyWindow(static_cast<SDL_Window*>(window_));
        }
    }

    bool Sdl3GlSurface::init(i32 width, i32 height) noexcept {
        if (width <= 0 || height <= 0 || !ensureVideoSubsystem()) {
            return false;
        }

        SDL_Window* window = nullptr;

        // Prefer a GLES 3.0 context (the renderer's shader is #version 300 es);
        // fall back to a desktop 3.3 core context on drivers without GLES.
        setEs30Profile();
        window = SDL_CreateWindow("cxmol gl", width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;

        if (context == nullptr && window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
            setCore33Profile();
            window = SDL_CreateWindow("cxmol gl", width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
            context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
        }
        if (window == nullptr || context == nullptr) {
            if (window != nullptr) {
                SDL_DestroyWindow(window);
            }

            return false;
        }
        if (!SDL_GL_MakeCurrent(window, context)) {
            SDL_GL_DestroyContext(context);
            SDL_DestroyWindow(window);

            return false;
        }

        window_ = window;
        context_ = context;
        ownsWindow_ = true;

        if (!gl::ensureLoaded(&sdlProc)) {
            return false;
        }

        gl::Api& gl = gl::api();
        gl.GenTextures(1, &texture_);
        gl.BindTexture(gl::Texture2D, texture_);
        gl.TexImage2D(gl::Texture2D, 0, static_cast<gl::GLint>(gl::Rgba8), width, height, 0, gl::Rgba, gl::UnsignedByte, nullptr);
        gl.TexParameteri(gl::Texture2D, gl::TextureMinFilter, static_cast<gl::GLint>(gl::Nearest));
        gl.TexParameteri(gl::Texture2D, gl::TextureMagFilter, static_cast<gl::GLint>(gl::Nearest));
        gl.GenFramebuffers(1, &fbo_);
        gl.BindFramebuffer(gl::Framebuffer, fbo_);
        gl.FramebufferTexture2D(gl::Framebuffer, gl::ColorAttachment0, gl::Texture2D, texture_, 0);
        if (gl.CheckFramebufferStatus(gl::Framebuffer) != gl::FramebufferComplete) {
            return false;
        }

        width_ = width;
        height_ = height;
        version_ = reinterpret_cast<const char*>(gl.GetString(gl::Version));
        renderer_ = reinterpret_cast<const char*>(gl.GetString(gl::Renderer));

        return true;
    }

    bool Sdl3GlSurface::initFromWindow(void* window, i32 width, i32 height) noexcept {
        if (window == nullptr || width <= 0 || height <= 0) {
            return false;
        }

        SDL_Window* sdlWindow = static_cast<SDL_Window*>(window);
        setEs30Profile();
        SDL_GLContext context = SDL_GL_CreateContext(sdlWindow);
        if (context == nullptr) {
            setCore33Profile();
            context = SDL_GL_CreateContext(sdlWindow);
        }
        if (context == nullptr) {
            return false;
        }
        if (!SDL_GL_MakeCurrent(sdlWindow, context)) {
            SDL_GL_DestroyContext(context);

            return false;
        }

        window_ = window;
        context_ = context;
        ownsWindow_ = false;

        if (!gl::ensureLoaded(&sdlProc)) {
            return false;
        }

        width_ = width;
        height_ = height;
        version_ = reinterpret_cast<const char*>(gl::api().GetString(gl::Version));
        renderer_ = reinterpret_cast<const char*>(gl::api().GetString(gl::Renderer));

        return true;
    }

    bool Sdl3GlSurface::valid() const noexcept {
        return context_ != nullptr;
    }

    bool Sdl3GlSurface::makeCurrent() {
        return window_ != nullptr && context_ != nullptr && SDL_GL_MakeCurrent(static_cast<SDL_Window*>(window_), static_cast<SDL_GLContext>(context_));
    }

    gl::GetProcAddress Sdl3GlSurface::getProcAddress() {
        return &sdlProc;
    }

    i32 Sdl3GlSurface::width() const {
        return width_;
    }

    i32 Sdl3GlSurface::height() const {
        return height_;
    }

    u32 Sdl3GlSurface::framebuffer() const {
        return fbo_;
    }

    void Sdl3GlSurface::present(cx::Rect) {
    }

    void Sdl3GlSurface::swap() {
        if (window_ != nullptr && context_ != nullptr) {
            SDL_GL_SwapWindow(static_cast<SDL_Window*>(window_));
            ++swaps_;
        }
    }

    bool Sdl3GlSurface::readPixels(u8* rgba8) noexcept {
        return readPixels(rgba8, width_, height_);
    }

    bool Sdl3GlSurface::readPixels(u8* rgba8, i32 width, i32 height) noexcept {
        // fbo_ == 0 is a windowed surface: bind the default framebuffer and
        // read its back buffer (valid after draw(), before swap()).
        if (rgba8 == nullptr || width <= 0 || height <= 0 || !makeCurrent()) {
            return false;
        }

        gl::Api& gl = gl::api();
        gl.BindFramebuffer(gl::Framebuffer, fbo_);
        gl.ReadPixels(0, 0, width, height, gl::Rgba, gl::UnsignedByte, rgba8);

        return true;
    }

    u64 Sdl3GlSurface::swapCount() const noexcept {
        return swaps_;
    }

    const char* Sdl3GlSurface::versionString() const noexcept {
        return version_;
    }

    const char* Sdl3GlSurface::rendererString() const noexcept {
        return renderer_;
    }

    void* Sdl3GlSurface::windowHandle() const noexcept {
        return window_;
    }
}
#endif
