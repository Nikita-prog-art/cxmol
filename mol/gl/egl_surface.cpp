#include <mol/gl/egl_surface.h>

#include <mol/gl/gl_api.h>

#include <std/sys/types.h>

#if CX_EGL_SURFACE_COMPILED_IN
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstring>

namespace {
    template <typename T>
    T* asPointer(void* value) {
        return static_cast<T*>(value);
    }
}

namespace cx::gl {
    namespace {
        GetProcAddress eglResolver() noexcept {
            return reinterpret_cast<GetProcAddress>(reinterpret_cast<void*>(eglGetProcAddress));
        }
    }

    EglSurface::EglSurface() noexcept = default;

    EglSurface::~EglSurface() noexcept {
        if (context_ != nullptr) {
            eglMakeCurrent(static_cast<EGLDisplay>(display_), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(static_cast<EGLDisplay>(display_), static_cast<EGLContext>(context_));
        }
        if (display_ != nullptr) {
            eglTerminate(static_cast<EGLDisplay>(display_));
        }
    }

    bool EglSurface::init(i32 width, i32 height) noexcept {
        if (width <= 0 || height <= 0) {
            return false;
        }

        auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        if (getPlatformDisplay == nullptr) {
            return false;
        }

        EGLDisplay display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        EGLint major = 0;
        EGLint minor = 0;
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor)) {
            return false;
        }
        if (!eglBindAPI(EGL_OPENGL_ES_API)) {
            eglTerminate(display);
            return false;
        }

        const EGLint configAttrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint configCount = 0;
        if (!eglChooseConfig(display, configAttrs, &config, 1, &configCount) || configCount == 0) {
            eglTerminate(display);
            return false;
        }

        const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
        if (context == EGL_NO_CONTEXT) {
            eglTerminate(display);
            return false;
        }
        if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
            eglDestroyContext(display, context);
            eglTerminate(display);
            return false;
        }

        display_ = display;
        context_ = context;

        if (!ensureLoaded(eglResolver())) {
            return false;
        }

        Api& gl = api();
        gl.GenTextures(1, &texture_);
        gl.BindTexture(Texture2D, texture_);
        gl.TexImage2D(Texture2D, 0, static_cast<GLint>(Rgba8), width, height, 0, Rgba, UnsignedByte, nullptr);
        gl.TexParameteri(Texture2D, TextureMinFilter, static_cast<GLint>(Nearest));
        gl.TexParameteri(Texture2D, TextureMagFilter, static_cast<GLint>(Nearest));
        gl.GenFramebuffers(1, &fbo_);
        gl.BindFramebuffer(Framebuffer, fbo_);
        gl.FramebufferTexture2D(Framebuffer, ColorAttachment0, Texture2D, texture_, 0);
        if (gl.CheckFramebufferStatus(Framebuffer) != FramebufferComplete) {
            return false;
        }

        width_ = width;
        height_ = height;
        version_ = reinterpret_cast<const char*>(gl.GetString(Version));
        renderer_ = reinterpret_cast<const char*>(gl.GetString(Renderer));

        return true;
    }

    bool EglSurface::valid() const noexcept {
        return fbo_ != 0u && context_ != nullptr;
    }

    bool EglSurface::makeCurrent() {
        return context_ != nullptr && eglMakeCurrent(static_cast<EGLDisplay>(display_), EGL_NO_SURFACE, EGL_NO_SURFACE, static_cast<EGLContext>(context_));
    }

    GetProcAddress EglSurface::getProcAddress() {
        return eglResolver();
    }

    i32 EglSurface::width() const {
        return width_;
    }

    i32 EglSurface::height() const {
        return height_;
    }

    u32 EglSurface::framebuffer() const {
        return fbo_;
    }

    void EglSurface::present(cx::Rect) {
    }

    void EglSurface::swap() {
    }

    bool EglSurface::readPixels(u8* rgba8) noexcept {
        if (rgba8 == nullptr || fbo_ == 0u || !makeCurrent()) {
            return false;
        }

        Api& gl = api();
        gl.BindFramebuffer(Framebuffer, fbo_);
        gl.ReadPixels(0, 0, width_, height_, Rgba, UnsignedByte, rgba8);

        return true;
    }

    const char* EglSurface::versionString() const noexcept {
        return version_;
    }

    const char* EglSurface::rendererString() const noexcept {
        return renderer_;
    }
}
#endif
