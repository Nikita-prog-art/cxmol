#include <mol/host/headless.h>

#include <mol/time/clock.h>
#include <std/mem/obj_pool.h>
#include <std/thr/runable.h>
#include <std/thr/thread.h>
#include <std/tst/ut.h>

using namespace stl;
using namespace cx;

STD_TEST_SUITE(HostHeadless) {
    // A scripted click: move, press, release. The release uses the last mouse
    // position, so the whole gesture has sensible coordinates.
    STD_TEST(ClickProducesExpectedEventOrder) {
        HeadlessHost host(HostConfig{u8"click", cx::Size{320.0f, 200.0f}, 1.5f});
        Event event;

        STD_INSIST(host.size().w == 320.0f);
        STD_INSIST(host.size().h == 200.0f);
        STD_INSIST(host.dpiScale() == 1.5f);
        STD_INSIST(host.presentCount() == 0);
        STD_INSIST(!host.hasPresent());
        STD_INSIST(host.pending() == 0);

        host.injectMouseMove(cx::Point{10.0f, 20.0f});
        host.injectMouseDown(cx::MouseButton::Left, cx::Point{10.0f, 20.0f}, cx::Mods::Shift);
        host.injectMouseUp(cx::MouseButton::Left);
        host.injectWheel(cx::Point{11.0f, 21.0f}, cx::Point{0.0f, 1.0f});
        host.injectKeyDown(cx::Key::Enter, cx::Mods::Ctrl);
        host.injectKeyUp(cx::Key::Enter);
        host.injectResize(cx::Size{400.0f, 300.0f});
        host.injectQuit();

        STD_INSIST(host.pending() == 8);
        STD_INSIST(host.mousePos().x == 11.0f);
        STD_INSIST(host.mousePos().y == 21.0f);
        STD_INSIST(host.size().w == 400.0f);
        STD_INSIST(host.size().h == 300.0f);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseMove);
        STD_INSIST(event.isMouse());
        STD_INSIST(event.pos.x == 10.0f);
        STD_INSIST(event.pos.y == 20.0f);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseDown);
        STD_INSIST(event.button == cx::MouseButton::Left);
        STD_INSIST(event.pos.x == 10.0f);
        STD_INSIST(event.pos.y == 20.0f);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Shift));

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseUp);
        STD_INSIST(event.button == cx::MouseButton::Left);
        STD_INSIST(event.pos.x == 10.0f);
        STD_INSIST(event.pos.y == 20.0f);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::Wheel);
        STD_INSIST(event.wheel.x == 0.0f);
        STD_INSIST(event.wheel.y == 1.0f);
        STD_INSIST(event.pos.x == 11.0f);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::Enter);
        STD_INSIST(event.isKey());
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Ctrl));

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyUp);
        STD_INSIST(event.key == cx::Key::Enter);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::Resize);
        STD_INSIST(event.size.w == 400.0f);
        STD_INSIST(event.size.h == 300.0f);

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::Quit);

        STD_INSIST(!host.poll(event));
        STD_INSIST(host.pending() == 0);
    }

    // A failed poll must not clobber the caller's scratch event.
    STD_TEST(FailedPollLeavesEventUntouched) {
        HeadlessHost host;
        Event event;

        event.type = cx::EventType::Quit;
        event.key = cx::Key::Escape;

        STD_INSIST(!host.poll(event));
        STD_INSIST(event.type == cx::EventType::Quit);
        STD_INSIST(event.key == cx::Key::Escape);
    }

    STD_TEST(ClearEventsDropsTheQueue) {
        HeadlessHost host;

        host.injectQuit();
        host.injectQuit();
        STD_INSIST(host.pending() == 2);

        host.clearEvents();
        STD_INSIST(host.pending() == 0);

        Event event;

        STD_INSIST(!host.poll(event));
    }

    // Presents are counted per call and the pixels are copied, including a
    // canvas whose stride has row padding.
    STD_TEST(PresentCountsAndCopiesPixels) {
        HeadlessHost host;
        u8 pixels[16 * 2] = {};

        for (size_t i = 0; i < sizeof(pixels); ++i) {
            pixels[i] = static_cast<u8>(i + 1);
        }

        cx::Canvas canvas{3, 2, 16, pixels};
        cx::Canvas other{3, 2, 16, pixels};

        STD_INSIST(host.presentCount() == 0);
        STD_INSIST(!host.hasPresent());

        host.present(canvas);
        STD_INSIST(host.presentCount() == 1);
        STD_INSIST(host.hasPresent());
        STD_INSIST(host.presentedSize().w == 3.0f);
        STD_INSIST(host.presentedSize().h == 2.0f);

        cx::Canvas copy = host.presentedCanvas();

        STD_INSIST(copy.width == 3);
        STD_INSIST(copy.height == 2);
        STD_INSIST(copy.stride == 12); // tight copy, padding dropped
        STD_INSIST(host.presentedPixel(0, 0) == cx::rgba(1, 2, 3, 4));
        STD_INSIST(host.presentedPixel(1, 0) == cx::rgba(5, 6, 7, 8));
        STD_INSIST(host.presentedPixel(2, 0) == cx::rgba(9, 10, 11, 12));
        STD_INSIST(host.presentedPixel(0, 1) == cx::rgba(17, 18, 19, 20));
        STD_INSIST(host.presentedPixel(3, 0) == cx::rgba(0, 0, 0, 0));

        host.present(other);
        host.present(cx::Canvas{0, 0, 0, nullptr});
        STD_INSIST(host.presentCount() == 3);
        // An empty canvas still counts as a present but keeps the last image.
        STD_INSIST(host.presentedSize().w == 3.0f);
        STD_INSIST(host.presentedPixel(2, 0) == cx::rgba(9, 10, 11, 12));
    }

    STD_TEST(NoWaitIsImmediateAndKeepsTheEvent) {
        HeadlessHost host;
        u64 start = cx::nowUs();

        STD_INSIST(!host.wait(cx::noWaitUs));
        STD_INSIST(cx::nowUs() - start < 50000);

        host.injectQuit();
        STD_INSIST(host.wait(cx::noWaitUs));
        STD_INSIST(host.pending() == 1);

        Event event;

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::Quit);
        STD_INSIST(!host.wait(cx::noWaitUs));
    }

    STD_TEST(PastDeadlineReturnsFalseWithoutSleeping) {
        HeadlessHost host;
        u64 now = cx::nowUs();
        u64 past = now > 1 ? now - 1 : cx::noWaitUs;
        u64 start = cx::nowUs();

        STD_INSIST(!host.wait(past));
        STD_INSIST(cx::nowUs() - start < 50000);

        // Readiness wins over an expired deadline: an event that is already
        // queued is still reported.
        host.injectKeyDown(cx::Key::A);
        STD_INSIST(host.wait(past));
    }

    STD_TEST(ForeverReturnsImmediatelyWhenAnEventIsQueued) {
        HeadlessHost host;

        host.injectKeyDown(cx::Key::A, cx::Mods::Alt);

        u64 start = cx::nowUs();

        STD_INSIST(host.wait(cx::foreverUs));
        STD_INSIST(cx::nowUs() - start < 50000);

        Event event;

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Alt));
    }

    // wait(foreverUs) blocks (without spinning) and wakes on an event injected
    // from another thread; this is the documented test-only threading case.
    STD_TEST(ForeverWakesOnAnInjectedEvent) {
        auto pool = ObjPool::fromMemory();
        HeadlessHost host;

        auto runnable = makeRunable([&host] {
            u64 until = cx::nowUs() + 5000;

            while (cx::nowUs() < until) {
            }

            host.injectQuit();
        });

        auto* thread = Thread::create(pool.mutPtr(), runnable);
        u64 start = cx::nowUs();

        STD_INSIST(host.wait(cx::foreverUs));

        u64 elapsed = cx::nowUs() - start;

        thread->join();

        // No lower bound: the injector may have won the race before wait()
        // started. The upper bound proves the wait did not spin for the whole
        // timeout budget.
        STD_INSIST(elapsed < 2000000);

        Event event;

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::Quit);
    }

    // A finite deadline with no event sleeps until the deadline (at most a
    // millisecond of overshoot) instead of spinning.
    STD_TEST(FiniteDeadlineHonoursTheClock) {
        HeadlessHost host;
        u64 start = cx::nowUs();

        STD_INSIST(!host.wait(start + 2000));

        u64 elapsed = cx::nowUs() - start;

        STD_INSIST(elapsed >= 500);
        STD_INSIST(elapsed < 500000);
    }

    STD_TEST(EventAndKeyNamesAreStable) {
        STD_INSIST(cx::eventTypeName(cx::EventType::MouseDown) == StringView(u8"mouseDown"));
        STD_INSIST(cx::eventTypeName(cx::EventType::Quit) == StringView(u8"quit"));
        STD_INSIST(cx::keyName(cx::Key::A) == StringView(u8"a"));
        STD_INSIST(cx::keyName(cx::Key::Z) == StringView(u8"z"));
        STD_INSIST(cx::keyName(cx::Key::Digit0) == StringView(u8"0"));
        STD_INSIST(cx::keyName(cx::Key::Digit9) == StringView(u8"9"));
        STD_INSIST(cx::keyName(cx::Key::Escape) == StringView(u8"escape"));
        STD_INSIST(cx::keyName(cx::Key::PageDown) == StringView(u8"pageDown"));
        STD_INSIST(cx::keyName(cx::Key::F12) == StringView(u8"f12"));
        STD_INSIST(cx::keyName(cx::Key::AltRight) == StringView(u8"altRight"));
    }
}
