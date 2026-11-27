#pragma once

#include <mol/host/host.h>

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
        explicit SDL3Host(HostConfig const& config = {});
        ~SDL3Host() override;

        // True when this translation unit was compiled with SDL3 headers.
        static constexpr bool hasSDL3() noexcept {
            return sdl3Compiled;
        }

        // True when SDL3 is compiled in and a window exists.
        bool available() const noexcept;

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
        bool enableGl() noexcept;
        gl::GlSurface* glSurface() noexcept;
        bool glReady() const noexcept;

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

    private:
        struct Impl;

        Impl* impl_ = nullptr;
    };
}
