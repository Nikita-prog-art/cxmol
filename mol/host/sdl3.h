#pragma once

#include <mol/host/host.h>

namespace cx {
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

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;

        // This backend has no partial blit path: forward to the full present.
        void present(Canvas const& canvas, Damage const& damage) override;

    private:
        struct Impl;

        Impl* impl_ = nullptr;
    };
}
