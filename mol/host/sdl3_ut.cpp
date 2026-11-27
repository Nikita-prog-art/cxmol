#include <mol/host/sdl3.h>

#include <mol/time/clock.h>

#include <std/tst/ut.h>

#include <stdio.h>

using namespace stl;
using namespace cx;

static_assert(cx::sdl3Compiled == cx::SDL3Host::hasSDL3());

STD_TEST_SUITE(HostSDL3) {
    // The compile-time answer must match the header probe, independently of
    // whether a video driver exists at run time. This suite never constructs
    // the backend; HostCursor constructs it once with the offscreen driver to
    // gate the cursor path, and needs no display either.
    STD_TEST(CompiledFlagMatchesHeaderPresence) {
#if __has_include(<SDL3/SDL.h>)
        STD_INSIST(cx::SDL3Host::hasSDL3());
#else
        STD_INSIST(!cx::SDL3Host::hasSDL3());
#endif
        STD_INSIST(cx::sdl3Compiled == cx::SDL3Host::hasSDL3());
    }

    // SDL3 keycodes for printable characters are their ASCII code points, so
    // letters, digits and punctuation all reach the same shared table. The
    // mapping is pure and window-free: no display and no SDL_Init.
    STD_TEST(PrintableKeycodesMapThroughTheAsciiTable) {
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'a')) == cx::Key::A);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'z')) == cx::Key::Z);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'7')) == cx::Key::Digit7);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8' ')) == cx::Key::Space);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8';')) == cx::Key::Semicolon);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8',')) == cx::Key::Comma);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'.')) == cx::Key::Period);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'/')) == cx::Key::Slash);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'-')) == cx::Key::Minus);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'=')) == cx::Key::Equal);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'`')) == cx::Key::Grave);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'[')) == cx::Key::LeftBracket);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'\\')) == cx::Key::Backslash);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8']')) == cx::Key::RightBracket);
        STD_INSIST(cx::SDL3Host::keyFromCode(static_cast<u32>(u8'\'')) == cx::Key::Apostrophe);
        // Non-printable keycodes are mapped next to the SDL event switch; the
        // shared table answers Unknown for them.
        STD_INSIST(cx::SDL3Host::keyFromCode(0x1Bu) == cx::Key::Unknown);
    }

    // Without SDL3 the class still exists, creates no window and degrades to an
    // inert host; this branch is compiled out of an SDL3 build.
    STD_TEST(UnavailableBackendIsInert) {
        if constexpr (!cx::sdl3Compiled) {
            cx::SDL3Host host(cx::HostConfig{u8"inert", cx::Size{64.0f, 48.0f}, 2.0f});
            cx::Event event;

            STD_INSIST(!host.available());
            STD_INSIST(host.size().w == 64.0f);
            STD_INSIST(host.size().h == 48.0f);
            STD_INSIST(host.dpiScale() == 2.0f);
            STD_INSIST(!host.poll(event));
            STD_INSIST(!host.wait(cx::noWaitUs));

            // The live-gate accessors stay inert with no SDL3: no window, no
            // GL surface, no pixels and no driver name.
            stl::Buffer rgba;

            STD_INSIST(host.pixelSize().w == 0.0f && host.pixelSize().h == 0.0f);
            STD_INSIST(host.videoDriver().empty());
            STD_INSIST(host.glSwapCount() == 0ull);
            STD_INSIST(!host.readGlPixels(rgba));

            u8 pixels[4] = {1, 2, 3, 4};
            cx::Canvas canvas{1, 1, 4, pixels};

            host.present(canvas);
        }
    }

#if defined(_WIN32)
    // B3 rule: on Windows the UIA provider belongs to Win32Host, not to this
    // backend. SDL3 is not part of the Windows target (build.py consults
    // pkg-config only for the native build, the mingw-clang 23 sysroot has no
    // <SDL3/SDL.h> and dev/win.sh links none), so this host must stay the inert
    // stub instead of pretending to own a window or an accessibility provider.
    //
    // If SDL3 ever reaches the Windows build, this test and dev/win.sh's future
    // line fail until the provider path exists. It cannot be
    // SDL_SetWindowsMessageHook: that hook runs before TranslateMessage() in
    // SDL's pump and never sees a *sent* WM_GETOBJECT (UIA sends it straight to
    // the wndproc). The window procedure has to be subclassed and the provider
    // returned from there (docs/ARCH.md §10).
    //
    // The line is the gate's positive evidence: dev/win.sh requires it, so a
    // Windows build that silently gains (or loses) SDL3 cannot pass unnoticed.
    STD_TEST(WindowsBuildHasNoSdl3Window) {
        STD_INSIST(!cx::SDL3Host::hasSDL3());

        cx::SDL3Host host(cx::HostConfig{u8"sdl3-windows", cx::Size{64.0f, 48.0f}, 1.0f});

        STD_INSIST(!host.available());
        printf("sdl3: windows compiled=0 uia=win32-only\n");
    }
#endif
}
