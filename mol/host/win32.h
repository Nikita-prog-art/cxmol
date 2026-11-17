#pragma once

#include <mol/host/host.h>

namespace cx {
#if defined(_WIN32)
    inline constexpr bool win32Compiled = true;
#else
    inline constexpr bool win32Compiled = false;
#endif

#if defined(_WIN32)
    // Native Win32 window and event pump. The implementation is compiled only
    // for the Windows target; the class does not exist elsewhere, so the
    // native build sees one empty translation unit and no windows.h.
    //
    // The window class is registered once per process and is never
    // unregistered; every host reuses it. The window is created on
    // construction, in physical pixels, with WS_OVERLAPPEDWINDOW and without
    // WS_VISIBLE: hosts stay hidden unless the app shows them itself.
    //
    // Sizes: `pixelSize()` is the client rectangle in physical pixels.
    // `size()` is the same rectangle divided by `dpiScale()` (physical pixels
    // per logical pixel), so `size()` is the logical window size the Host
    // interface promises. Events carry logical positions, like size().
    // present() takes a canvas of any extent and scales it to the client
    // rectangle only when the two differ; the common canvas-at-size() case is
    // a plain 1:1 BitBlt.
    //
    // The WGL context is created lazily by ensureGl(); the CPU present path
    // works without it. A legacy context is always created first because some
    // drivers only resolve wglCreateContextAttribsARB while a context is
    // current; the 3.3 core context replaces it when the driver accepts the
    // attributes, otherwise the legacy context stays current and glCore() is
    // false. glProc() is the platform GetProcAddress a GL loader should be
    // given: it tries wglGetProcAddress and falls back to opengl32's exports.
    //
    // IME: WM_IME_* messages are consumed and ignored deterministically (they
    // return 0 and are not forwarded to DefWindowProc). M0 has no text input
    // event, so a composition window would only be a hidden resource with no
    // observable effect. WM_CHAR is ignored for the same reason.
    class Win32Host final: public Host {
    public:
        explicit Win32Host(HostConfig const& config = {});
        ~Win32Host() override;

        Win32Host(Win32Host const&) = delete;
        Win32Host& operator=(Win32Host const&) = delete;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;

        // True when the window exists. A host whose window creation failed is
        // inert: poll/wait return false, present does nothing.
        bool available() const noexcept;

        // Native HWND as void*; the header never includes windows.h. Null when
        // the window could not be created.
        void* windowHandle() const noexcept;

        // Client area in physical pixels.
        Size pixelSize() const noexcept;

        // Set by WM_CLOSE and WM_DESTROY. Each of them also queues one
        // EventType::Quit event, which poll() hands out exactly once.
        bool quitRequested() const noexcept;

        // WM_SIZE and WM_DPICHANGED set this, so the app knows it has to paint
        // again; present() clears it. The flag never starts a frame on its own.
        bool frameNeeded() const noexcept;
        void clearFrameNeeded() noexcept;

        // Creates the WGL context on first use and returns whether a context
        // is current. Idempotent; safe to call when no GL is wanted.
        bool ensureGl() noexcept;

        // True when a GL context exists (core or legacy) and is current.
        bool glAvailable() const noexcept;

        // True when ensureGl() obtained a 3.3 core context; false for the
        // legacy fallback.
        bool glCore() const noexcept;

        // Driver version string (GL_VERSION) of the current context, or an
        // empty view when no context exists. The bytes live in the host and
        // stay valid until destruction.
        stl::StringView glVersion() const noexcept;

        // Resolves a GL/WGL entry point through wglGetProcAddress and, for the
        // GL 1.1 functions wglGetProcAddress does not return, opengl32's
        // export table. Returns null when the name is unknown or no context
        // exists. This is the pointer a GL loader should be given.
        void* glProc(char const* name) noexcept;

        // Makes the host's context current again after another context was
        // used. False when no context exists.
        bool glMakeCurrent() noexcept;

        // SwapBuffers for a double-buffered GL surface; a no-op without a
        // context.
        void glSwapBuffers();

        // Observability for tests and the wave-2 damage work: number of
        // present() calls, an FNV-1a checksum of the retained DIB bytes and
        // one DIB pixel decoded back to RGBA (so it equals the canvas pixel
        // that was presented). The DIB keeps the last non-empty frame.
        u64 presentCount() const noexcept;
        u64 presentedChecksum() const noexcept;
        Color presentedPixel(i32 x, i32 y) const noexcept;

        // How many times this process registered the window class: 0 before
        // the first host, 1 forever after.
        static u32 classRegistrationCount() noexcept;

    private:
        struct Impl;

        Impl* impl_ = nullptr;
    };
#endif
}
