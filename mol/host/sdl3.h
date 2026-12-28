#pragma once

#include <mol/host/host.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>

namespace cx {
    namespace gl {
        class GlSurface;
    }

#if __has_include(<SDL3/SDL.h>)
    inline constexpr bool sdl3Compiled = true;
#else
    inline constexpr bool sdl3Compiled = false;
#endif

    // SDL3-backed window and event pump. The real backend is compiled only when
    // <SDL3/SDL.h> is visible (build.py forwards the pkg-config flags). Without
    // SDL3 the class still exists and compiles, hasSDL3() is false, the
    // constructor creates nothing, available() reports false, and every method
    // is an inert stub: no window, no exit(), no crash.
    //
    // If SDL3 is present but a window cannot be created (no display, no video
    // driver), the host also degrades to available() == false instead of
    // aborting. Tests never construct SDL3Host, so the suite needs no display.
    class SDL3Host final: public Host {
    public:
        // `pool` owns the backend's state, including the GL surface: dropping it
        // closes the window. The one-argument form lets the host create its own
        // pool, so a test can still keep a host on the stack.
        explicit SDL3Host(HostConfig const& config = {});
        SDL3Host(stl::ObjPool* pool, HostConfig const& config);
        ~SDL3Host() override;

        // True when this translation unit was compiled with SDL3 headers.
        static constexpr bool hasSDL3() noexcept {
            return sdl3Compiled;
        }

        // True when SDL3 is compiled in and a window exists.
        bool available() const noexcept override;

        // Pure SDL3-keycode mapping used by poll(). SDL3 keycodes for printable
        // characters are their ASCII code points (SDLK_SEMICOLON == u8';'), so
        // letters, digits and punctuation map by value; everything else goes
        // through the named-key table. Public and window-free so a suite can
        // gate the punctuation mapping without a display.
        static Key keyFromCode(u32 code) noexcept;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;

        // M3: an interactive GL path on this host's window. enableGl() creates a
        // GLES 3.0 (fallback 3.3 core) context, makes it current and returns a
        // GlSurface whose framebuffer is the window; failures degrade to false
        // and the CPU present path keeps working. The surface is owned by the
        // host and lives until destruction.
        //
        // A real display requires HostConfig::gl: SDL only lets a window created
        // with SDL_WINDOW_OPENGL take a GL context (the offscreen driver accepts
        // any window, which is why the headless gates never saw this).
        bool enableGl() noexcept override;
        gl::GlSurface* glSurface() noexcept override;
        bool glReady() const noexcept override;

        // Shows the window normally. Created visible by default; kept as a
        // symmetry point with Win32Host::show() for interactive apps.
        void show() noexcept override;

        // Client area in physical pixels (SDL_GetWindowSizeInPixels). `size()`
        // stays the logical window size; the two differ on a HiDPI display.
        Size pixelSize() const noexcept override;

        // Current SDL video driver ("wayland", "x11", "offscreen", ...), or an
        // empty view without a window. A live gate asserts this is not
        // "offscreen" so a headless fallback cannot masquerade as a real window.
        stl::StringView videoDriver() const noexcept;

        // SwapBuffers for the host's window GL surface; counted by glSwapCount()
        // so a gate can prove frames were really presented (and an idle window
        // swapped nothing). A no-op without a GL surface.
        u64 glSwapCount() const noexcept;

        // Reads the current GL back buffer (default framebuffer 0) into `rgba`
        // as a top-down RGBA8 image of exactly pixelSize(). glReadPixels returns
        // bottom-up rows, so the rows are flipped in place; the caller owns the
        // storage. Call after draw() and before swap(): the back buffer holds
        // the frame only until the swap. False when GL is not enabled or the
        // extent is empty. A gate helper, not the frame path.
        bool readGlPixels(stl::Buffer& rgba) noexcept;

        // This backend has no partial blit path: forward to the full present.
        void present(Canvas const& canvas, Damage const& damage) override;

        // Applies the requested shape with the SDL cursor API. System cursors
        // are created lazily and cached in the host, so a hover change does not
        // allocate a cursor on every mouse move; a repeated identical request
        // does nothing. cursorApplyCount() counts the requests that reached SDL
        // (the gate: the path really calls the platform), and appliedCursor() is
        // the shape the host pushed. The offscreen video driver refuses to
        // create system cursors, so a headless run proves the call path but not
        // the visual result; a real window shows it.
        void setCursor(Cursor cursor) override;
        Cursor appliedCursor() const noexcept;
        u64 cursorApplyCount() const noexcept;

        // Custom window chrome (HostConfig::chrome == WindowChrome::Custom).
        // SDL3 creates the window borderless and installs a hit-test callback:
        // the caption drags, margins resize, and published interactive
        // rectangles stay client areas. If the video driver refuses hit
        // testing, init() restores native decorations and customChrome() stays
        // false so the app can use its native-title-bar fallback. Window
        // actions go through SDL's minimize/maximize/restore APIs; close pushes
        // a Quit event, matching the normal window-close path.
        bool customChrome() const noexcept override;
        void setChromeRegions(ChromeRegions const& regions) noexcept override;
        void minimizeWindow() noexcept override;
        void toggleMaximizeWindow() noexcept override;
        void closeWindow() noexcept override;
        bool windowMaximized() const noexcept override;
        void setWindowIcon(u32 width, u32 height, u8 const* rgba) noexcept override;
        void setWindowTitle(stl::StringView title) noexcept override;

    private:
        struct Impl;
        struct OwnPool {};

        SDL3Host(OwnPool, HostConfig const& config);
        void init(HostConfig const& config);

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_ = nullptr;
    };
}
