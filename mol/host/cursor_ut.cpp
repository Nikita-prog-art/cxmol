// B8: the host applies the cursor shape the view tree asks for. ViewRoot already
// reports the request of the hover chain; the app loop forwards it to
// Host::setCursor(), and these tests gate the forwarding path for the headless
// host (counter) and the SDL3 host (the shape really reaches the driver).
// Win32Host has the same gate in its own suite (a WM_SETCURSOR counter), which
// runs in dev/win.sh.

#include <mol/host/headless.h>
#include <mol/host/sdl3.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

#include <stdlib.h>

using namespace stl;

namespace {
    // A view with a fixed cursor shape: exactly what Button/String report.
    class CursorView: public cx::View {
    public:
        explicit CursorView(cx::Cursor shape)
            : shape_(shape) {
        }

        cx::Cursor cursor() const override {
            return shape_;
        }

    private:
        cx::Cursor shape_;
    };

    cx::Event mouseMove(cx::Point pos) {
        cx::Event event{};

        event.type = cx::EventType::MouseMove;
        event.pos = pos;

        return event;
    }

    // The SDL3 gate needs a video driver but must not need a display. The
    // offscreen driver exists in every SDL3 build; when a platform refuses to
    // initialise it the test degrades to a no-op instead of failing.
    void useOffscreenVideo() {
#if defined(_WIN32)
        _putenv_s("SDL_VIDEODRIVER", "offscreen");
#else
        setenv("SDL_VIDEODRIVER", "offscreen", 0);
#endif
    }
}

STD_TEST_SUITE(HostCursor) {
    STD_TEST(HeadlessHostAppliesAndCountsChanges) {
        cx::HeadlessHost host(cx::HostConfig{u8"cursor", cx::Size{200.0f, 100.0f}, 1.0f});

        STD_INSIST(host.cursor() == cx::Cursor::Arrow);
        STD_INSIST(host.cursorSetCount() == 0);

        // Arrow is the current shape: the request costs nothing.
        host.setCursor(cx::Cursor::Arrow);
        STD_INSIST(host.cursorSetCount() == 0);

        host.setCursor(cx::Cursor::Text);
        STD_INSIST(host.cursor() == cx::Cursor::Text);
        STD_INSIST(host.cursorSetCount() == 1);

        // The app loop forwards the request after every event; a repeated
        // identical shape must not count as a change.
        host.setCursor(cx::Cursor::Text);
        STD_INSIST(host.cursorSetCount() == 1);

        host.setCursor(cx::Cursor::Hand);
        STD_INSIST(host.cursor() == cx::Cursor::Hand);
        STD_INSIST(host.cursorSetCount() == 2);

        host.setCursor(cx::Cursor::ResizeHorizontal);
        STD_INSIST(host.cursor() == cx::Cursor::ResizeHorizontal);
        STD_INSIST(host.cursorSetCount() == 3);

        host.setCursor(cx::Cursor::ResizeVertical);
        STD_INSIST(host.cursor() == cx::Cursor::ResizeVertical);
        STD_INSIST(host.cursorSetCount() == 4);

        host.setCursor(cx::Cursor::Arrow);
        STD_INSIST(host.cursor() == cx::Cursor::Arrow);
        STD_INSIST(host.cursorSetCount() == 5);
    }

    STD_TEST(HoverChainRequestReachesTheHost) {
        cx::HeadlessHost host(cx::HostConfig{u8"cursor hover", cx::Size{200.0f, 100.0f}, 1.0f});
        cx::ViewRoot root;
        CursorView field(cx::Cursor::Text);

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        // Nothing hovered: the tree asks for the default shape.
        STD_INSIST(root.cursor() == cx::Cursor::Arrow);

        STD_INSIST(root.handle(mouseMove(cx::Point{10.0f, 10.0f})));
        STD_INSIST(root.cursor() == cx::Cursor::Text);
        host.setCursor(root.cursor());
        STD_INSIST(host.cursor() == cx::Cursor::Text);
        STD_INSIST(host.cursorSetCount() == 1);

        // Moving inside the same view keeps the request: no host change (the
        // event itself changes nothing, so handle() returns false).
        root.handle(mouseMove(cx::Point{20.0f, 20.0f}));
        host.setCursor(root.cursor());
        STD_INSIST(host.cursorSetCount() == 1);

        // Pointer leaves the tree: back to Arrow.
        STD_INSIST(root.handle(mouseMove(cx::Point{500.0f, 500.0f})));
        STD_INSIST(root.cursor() == cx::Cursor::Arrow);
        host.setCursor(root.cursor());
        STD_INSIST(host.cursor() == cx::Cursor::Arrow);
        STD_INSIST(host.cursorSetCount() == 2);

        root.setRoot(nullptr);
    }

    // The path really reaches the SDL cursor API: the offscreen driver refuses
    // to *create* a system cursor, so this proves the call path and the
    // request/caching policy, not the visual result (a real window shows it).
    STD_TEST(Sdl3HostPushesTheShapeToTheDriver) {
        if constexpr (!cx::sdl3Compiled) {
            // The stub backend has no window and records nothing to apply.
            return;
        } else {
            useOffscreenVideo();

            cx::SDL3Host host(cx::HostConfig{u8"cursor sdl", cx::Size{320.0f, 200.0f}, 1.0f});

            if (!host.available()) {
                return; // no video driver here: nothing to gate
            }

            STD_INSIST(host.appliedCursor() == cx::Cursor::Arrow);
            STD_INSIST(host.cursorApplyCount() == 0);

            host.setCursor(cx::Cursor::Text);
            STD_INSIST(host.appliedCursor() == cx::Cursor::Text);
            STD_INSIST(host.cursorApplyCount() == 1);

            // The cached system cursor means a repeated shape costs no driver
            // call at all.
            host.setCursor(cx::Cursor::Text);
            STD_INSIST(host.cursorApplyCount() == 1);

            host.setCursor(cx::Cursor::Hand);
            STD_INSIST(host.appliedCursor() == cx::Cursor::Hand);
            STD_INSIST(host.cursorApplyCount() == 2);

            host.setCursor(cx::Cursor::ResizeHorizontal);
            STD_INSIST(host.appliedCursor() == cx::Cursor::ResizeHorizontal);
            STD_INSIST(host.cursorApplyCount() == 3);

            host.setCursor(cx::Cursor::ResizeVertical);
            STD_INSIST(host.appliedCursor() == cx::Cursor::ResizeVertical);
            STD_INSIST(host.cursorApplyCount() == 4);
        }
    }
}
