#pragma once

#include <mol/host/host.h>

#include <std/lib/buffer.h>

namespace cx {
#if defined(_WIN32)
    inline constexpr bool win32Compiled = true;

    class View;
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
        // `pool` owns the backend's state; the one-argument form makes its own,
        // so a test can still keep a host on the stack.
        Win32Host(stl::ObjPool* pool, HostConfig const& config);
        ~Win32Host() override;

        Win32Host(Win32Host const&) = delete;
        Win32Host& operator=(Win32Host const&) = delete;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;

        // Interactive GL (Host::enableGl/glSurface/glReady): a windowed WGL
        // surface on this host's HWND, rendering into the default framebuffer
        // (0) and presenting with SwapBuffers. enableGl() creates the WGL
        // context on first use and returns false when the driver/host cannot
        // provide one; the CPU present path keeps working in that case. The
        // surface lives in the host and stays valid until destruction. Once GL
        // is enabled WM_PAINT no longer blits the retained CPU DIB (that would
        // paint a stale frame over the GL window).
        bool enableGl() noexcept override;
        gl::GlSurface* glSurface() noexcept override;
        bool glReady() const noexcept override;

        // Applies the requested cursor shape with SetCursor and remembers it;
        // the same shape is re-applied from WM_SETCURSOR, because Windows
        // resets the cursor on every mouse move. A repeated identical request
        // makes no system call. cursorApplyCount() counts SetCursor calls, so
        // the gate can prove both paths (direct and WM_SETCURSOR) reach the
        // window.
        void setCursor(Cursor cursor) override;
        Cursor appliedCursor() const noexcept;
        u64 cursorApplyCount() const noexcept;

        // True when the window exists. A host whose window creation failed is
        // inert: poll/wait return false, present does nothing.
        bool available() const noexcept override;

        // Native HWND as void*; the header never includes windows.h. Null when
        // the window could not be created.
        void* windowHandle() const noexcept;

        // Sets the window/taskbar icon from a top-down RGBA8 image.
        void setWindowIcon(u32 width, u32 height, u8 const* rgba) noexcept override;
        void setWindowTitle(stl::StringView title) noexcept override;

        // Client area in physical pixels.
        Size pixelSize() const noexcept override;

        // Damage-limited present: copies only the pixel rectangles covered by
        // `damage` into the retained DIB and BitBlts exactly those rectangles,
        // so an unchanged frame costs no pixels. Falls back to the full present
        // when the canvas is not the client's pixel size (the stretch path).
        void present(Canvas const& canvas, Damage const& damage) override;

        // Custom window chrome (HostConfig::chrome == WindowChrome::Custom):
        // the window still has WS_OVERLAPPEDWINDOW for native resize/snap and
        // taskbar behaviour, but WM_NCCALCSIZE removes the system caption and
        // border from the client area. Hit testing uses the published regions:
        // margins resize, the caption drags (and double-clicks to maximize), and
        // interactive rectangles reach the app as ordinary client input.
        bool customChrome() const noexcept override;
        void setChromeRegions(ChromeRegions const& regions) noexcept override;
        void minimizeWindow() noexcept override;
        void toggleMaximizeWindow() noexcept override;
        void closeWindow() noexcept override;
        bool windowMaximized() const noexcept override;

        // Shows the window normally (SW_SHOWNORMAL) for the interactive path.
        // The host itself never shows the window on construction, so apps own
        // visibility; a destroyed/absent window makes this a no-op.
        void show() noexcept override;

        // Shows the window without activating it (SW_SHOWNOACTIVATE): visible
        // to the compositor and to GDI screenshots, but no focus steal. Only the
        // CPU (GDI) `todo --win32-shot` needs it: the GL shot reads the back
        // buffer of a hidden window and the idle gate keeps it hidden too
        // (hidden is what makes a capture deterministic, B17).
        void showNoActivate() noexcept;

        // A GDI readback of the client area. `rgba` receives a top-down RGBA8
        // copy and `canvas` views it; the extent is always pixelSize() (the
        // physical client rectangle), scaling a smaller presented canvas the
        // same way present() does. `varied` is false when every captured pixel
        // is identical (a lost or blank surface). `fromWindow` reports which DC
        // was read; preferWindow=false reads the retained DIB, which is the
        // reliable source while the window is hidden. A gate/test helper: the
        // caller owns the storage, so no frame-path allocation.
        struct Capture {
            Canvas canvas{};
            bool varied = false;
            bool fromWindow = false;
        };
        Capture captureClientArea(stl::Buffer& rgba, bool preferWindow = false) noexcept;

        // Writes `canvas` as a self-contained 24-bit bottom-up BI_RGB BMP to
        // the UTF-8 Windows path `utf8Path` (CreateFileW, so a `C:\...` path).
        // Alpha is dropped. False on any I/O failure; a partial file is
        // removed. A gate helper, not part of the frame path.
        static bool writeBmp(stl::StringView utf8Path, Canvas const& canvas) noexcept;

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
        // context. Counted by glSwapCount() so a test can prove an idle window
        // swaps nothing.
        void glSwapBuffers();
        u64 glSwapCount() const noexcept;

        // Reads the current GL back buffer (default framebuffer 0) of the
        // windowed GL surface into `rgba` as a top-down RGBA8 image of exactly
        // pixelSize(). glReadPixels returns bottom-up rows, so the rows are
        // flipped in place; the caller owns the storage. False when GL is not
        // enabled, no context is current or the extent is empty. Capture helper
        // for `todo --win32-shot --gl`: a windowed GL surface is not reliably
        // GDI-readable, so the frame comes from the back buffer.
        bool readGlPixels(stl::Buffer& rgba) noexcept;

        // Observability for tests and the wave-2 damage work: number of
        // present() calls, an FNV-1a checksum of the retained DIB bytes and
        // one DIB pixel decoded back to RGBA (so it equals the canvas pixel
        // that was presented). The DIB keeps the last non-empty frame.
        u64 presentCount() const noexcept;
        u64 presentedChecksum() const noexcept;
        Color presentedPixel(i32 x, i32 y) const noexcept;

        // ---- UI Automation ------------------------------------------------
        //
        // Exposes the arranged view tree to UI Automation (mol/host/win32_uia).
        // enableUia() creates the provider and publishes the first snapshot;
        // publishUia() must run on the app thread after a tree change (never from
        // paint). WM_GETOBJECT/UiaRootObjectId is answered by the provider, so
        // Narrator/Inspect see Accessible-free, Name/ControlType/Bounding-
        // Rectangle/InvokePattern/ValuePattern data. Invoke() only queues: the app
        // drains it with takeUiaAction() and performs its own click.
        //
        // False when the build has no uiautomation headers or no window.
        bool enableUia(View const& root) noexcept;
        void publishUia(View const& root) noexcept;
        bool uiaEnabled() const noexcept;

        // One queued accessible activation (IInvokeProvider::Invoke). The caller
        // validates the pointer against its live tree before acting.
        bool takeUiaAction(View const*& target) noexcept;

        // One queued SetFocus target (IRawElementProviderFragment::SetFocus).
        bool takeUiaFocus(View const*& target) noexcept;

        // One queued IValueProvider::SetValue write. `text` receives the UTF-8
        // copy; the caller applies it through View::a11ySetValue() on its loop.
        bool takeUiaEdit(View const*& target, stl::Buffer& text) noexcept;

        // Opaque provider pointer for direct-provider tests and diagnostics.
        void* uiaProvider() const noexcept;

        // One queued ITextRangeProvider::Select()/AddToSelection()/
        // RemoveFromSelection() write, as UTF-8 byte offsets into the value.
        // The caller applies it through View::a11ySetSelection() on its loop.
        bool takeUiaSelection(View const*& target, u32& start, u32& end) noexcept;

        // How many times this process registered the window class: 0 before
        // the first host, 1 forever after.
        static u32 classRegistrationCount() noexcept;

        // Pure virtual-key mapping used by the WndProc. Public and window-free
        // so a suite can gate the letter/digit/punctuation table (VK_OEM_* keys
        // included) without creating a window.
        static Key keyFromVirtualKey(u32 vk) noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        Win32Host(OwnPool, HostConfig const& config);
        void init(HostConfig const& config);

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_ = nullptr;
    };
#endif
}
