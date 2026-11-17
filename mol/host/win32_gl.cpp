#include <mol/host/win32_gl.h>

#if defined(_WIN32)
#include <mol/gl/gl_api.h>
#include <mol/host/win32.h>

#include <windows.h>
#include <GL/gl.h>

#include <cstdio>
#include <cstring>

namespace {
    using WglCreateContextAttribs = HGLRC(WINAPI*)(HDC, HGLRC, const int*);

    constexpr int wglContextMajorVersion = 0x2091;
    constexpr int wglContextMinorVersion = 0x2092;
    constexpr int wglContextProfileMask = 0x9126;
    constexpr int wglContextCoreProfile = 0x0001;

    LRESULT CALLBACK glWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        return DefWindowProc(window, message, wparam, lparam);
    }

    // wglGetProcAddress only resolves extensions and GL 1.2+ core entry points;
    // the GL 1.1 functions (glClear, glReadPixels, glGetString, ...) must come
    // from the opengl32 exports. The GL API loader asks for all of them here.
    void* wglProc(char const* name) {
        void* entry = reinterpret_cast<void*>(wglGetProcAddress(name));
        if (entry == nullptr) {
            static HMODULE module = LoadLibraryA("opengl32.dll");
            if (module != nullptr) {
                entry = reinterpret_cast<void*>(GetProcAddress(module, name));
            }
        }

        return entry;
    }
}

namespace cx {
    Win32GlSurface::Win32GlSurface() noexcept = default;

    Win32GlSurface::~Win32GlSurface() noexcept {
        if (context_ != nullptr) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(static_cast<HGLRC>(context_));
        }
        if (hwnd_ != nullptr) {
            DestroyWindow(static_cast<HWND>(hwnd_));
        }
    }

    bool Win32GlSurface::init(i32 width, i32 height) noexcept {
        if (width <= 0 || height <= 0) {
            return false;
        }

        static const bool registered = [] {
            WNDCLASSA cls = {};
            cls.lpfnWndProc = glWindowProc;
            cls.hInstance = GetModuleHandleA(nullptr);
            cls.lpszClassName = "cxmol_gl_surface";

            return RegisterClassA(&cls) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }();
        if (!registered) {
            return false;
        }

        HWND window = CreateWindowExA(0, "cxmol_gl_surface", "cxmol", WS_OVERLAPPEDWINDOW, 0, 0, width, height, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
        if (window == nullptr) {
            return false;
        }
        const HDC dc = GetDC(window);
        if (dc == nullptr) {
            DestroyWindow(window);
            return false;
        }

        PIXELFORMATDESCRIPTOR format = {};
        format.nSize = sizeof(format);
        format.nVersion = 1;
        format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        format.iPixelType = PFD_TYPE_RGBA;
        format.cColorBits = 32;
        format.cDepthBits = 24;
        const int pixelFormat = ChoosePixelFormat(dc, &format);
        if (pixelFormat == 0 || !SetPixelFormat(dc, pixelFormat, &format)) {
            ReleaseDC(window, dc);
            DestroyWindow(window);
            return false;
        }

        const HGLRC legacy = wglCreateContext(dc);
        if (legacy == nullptr || !wglMakeCurrent(dc, legacy)) {
            if (legacy != nullptr) {
                wglDeleteContext(legacy);
            }
            ReleaseDC(window, dc);
            DestroyWindow(window);
            return false;
        }

        HGLRC context = legacy;
        auto createAttribs = reinterpret_cast<WglCreateContextAttribs>(reinterpret_cast<void*>(wglGetProcAddress("wglCreateContextAttribsARB")));
        if (createAttribs != nullptr) {
            const int attributes[] = {wglContextMajorVersion, 3, wglContextMinorVersion, 3, wglContextProfileMask, wglContextCoreProfile, 0};
            const HGLRC core = createAttribs(dc, nullptr, attributes);
            if (core != nullptr) {
                wglMakeCurrent(nullptr, nullptr);
                wglDeleteContext(legacy);
                context = core;
                if (!wglMakeCurrent(dc, core)) {
                    wglDeleteContext(core);
                    ReleaseDC(window, dc);
                    DestroyWindow(window);
                    return false;
                }
            }
        }

        hwnd_ = window;
        dc_ = dc;
        context_ = context;

        if (!gl::ensureLoaded(&wglProc)) {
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

    bool Win32GlSurface::valid() const noexcept {
        return context_ != nullptr && fbo_ != 0u;
    }

    bool Win32GlSurface::makeCurrent() {
        return dc_ != nullptr && context_ != nullptr && wglMakeCurrent(static_cast<HDC>(dc_), static_cast<HGLRC>(context_));
    }

    gl::GetProcAddress Win32GlSurface::getProcAddress() {
        return &wglProc;
    }

    i32 Win32GlSurface::width() const {
        return width_;
    }

    i32 Win32GlSurface::height() const {
        return height_;
    }

    u32 Win32GlSurface::framebuffer() const {
        return fbo_;
    }

    void Win32GlSurface::present(cx::Rect) {
    }

    void Win32GlSurface::swap() {
        if (dc_ != nullptr) {
            SwapBuffers(static_cast<HDC>(dc_));
        }
    }

    bool Win32GlSurface::readPixels(u8* rgba8) noexcept {
        if (rgba8 == nullptr || fbo_ == 0u || !makeCurrent()) {
            return false;
        }

        gl::Api& gl = gl::api();
        gl.BindFramebuffer(gl::Framebuffer, fbo_);
        gl.ReadPixels(0, 0, width_, height_, gl::Rgba, gl::UnsignedByte, rgba8);

        return true;
    }

    const char* Win32GlSurface::versionString() const noexcept {
        return version_;
    }

    const char* Win32GlSurface::rendererString() const noexcept {
        return renderer_;
    }

    Win32WindowGlSurface::Win32WindowGlSurface(Win32Host& host) noexcept : host_(&host) {
    }

    bool Win32WindowGlSurface::init() noexcept {
        if (host_ == nullptr || !host_->ensureGl()) {
            return false;
        }

        return width() > 0 && height() > 0;
    }

    bool Win32WindowGlSurface::valid() const noexcept {
        return host_ != nullptr && host_->glAvailable() && width() > 0 && height() > 0;
    }

    bool Win32WindowGlSurface::makeCurrent() {
        return host_ != nullptr && host_->glMakeCurrent();
    }

    gl::GetProcAddress Win32WindowGlSurface::getProcAddress() {
        return &wglProc;
    }

    i32 Win32WindowGlSurface::width() const {
        if (host_ == nullptr) {
            return 0;
        }

        const Size pixels = host_->pixelSize();

        return pixels.w > 0.0f ? static_cast<i32>(pixels.w + 0.5f) : 0;
    }

    i32 Win32WindowGlSurface::height() const {
        if (host_ == nullptr) {
            return 0;
        }

        const Size pixels = host_->pixelSize();

        return pixels.h > 0.0f ? static_cast<i32>(pixels.h + 0.5f) : 0;
    }

    u32 Win32WindowGlSurface::framebuffer() const {
        // The window itself, not a private FBO.
        return 0u;
    }

    void Win32WindowGlSurface::present(cx::Rect) {
        // The GL frame reaches the screen through swap().
    }

    void Win32WindowGlSurface::swap() {
        if (host_ != nullptr) {
            host_->glSwapBuffers();
        }
    }
}
#endif
