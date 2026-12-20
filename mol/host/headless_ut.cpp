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

    // A host that is blocked must give its owner a chance to run work that is not
    // an event: this is what keeps an idle window from stalling a fiber executor.
    STD_TEST(WaitRunsTheHookAndComesBackWhenItDidWork) {
        cx::HeadlessHost host;
        struct Counter {
            u32 calls;
            bool work;
        } counter{0, true};

        host.setWaitHook(cx::Host::WaitHook{
            [](void *context) -> bool {
                auto *state = static_cast<Counter *>(context);

                ++state->calls;

                return state->work;
            },
            &counter,
        });

        const u64 started = cx::nowUs();
        const bool ready = host.wait(started + 2000000ull);

        STD_INSIST(ready);
        STD_INSIST(counter.calls > 0u);
        STD_INSIST(cx::nowUs() - started < 2000000ull);
    }

    STD_TEST(WaitWithoutWorkHonoursTheDeadline) {
        cx::HeadlessHost host;
        u32 calls = 0;

        host.setWaitHook(cx::Host::WaitHook{
            [](void *context) -> bool {
                ++*static_cast<u32 *>(context);

                return false;
            },
            &calls,
        });

        const u64 started = cx::nowUs();

        STD_INSIST(!host.wait(started + 20000ull));
        STD_INSIST(calls > 0u);
        STD_INSIST(cx::nowUs() >= started + 20000ull);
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

    // Damage-limited present copies exactly the damaged pixels and counts them;
    // every stored pixel outside the damage keeps the value from the previous
    // frame, and the source canvas's stride padding is never read.
    STD_TEST(DamageLimitedPresentCopiesExactlyDamagedPixels) {
        constexpr i32 width = 20;
        constexpr i32 height = 20;
        constexpr i32 stride = width * 4 + 8;

        stl::Buffer pixels;

        pixels.zero(static_cast<size_t>(stride) * height);

        cx::Canvas canvas{width, height, stride, static_cast<u8*>(pixels.mutData())};

        const auto store = [&canvas](i32 x, i32 y, cx::Color color) {
            u8* pixel = canvas.row(y) + static_cast<size_t>(x) * 4;

            pixel[0] = color.r;
            pixel[1] = color.g;
            pixel[2] = color.b;
            pixel[3] = color.a;
        };
        const auto oldAt = [](i32 x, i32 y) {
            return cx::rgba(static_cast<u8>(x), static_cast<u8>(y), static_cast<u8>(7), static_cast<u8>(255));
        };
        const auto newAt = [](i32 x, i32 y) {
            return cx::rgba(static_cast<u8>(200 - x), static_cast<u8>(100 - y), static_cast<u8>(11), static_cast<u8>(255));
        };

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                store(x, y, oldAt(x, y));
            }
        }

        HeadlessHost host;

        // First frame: a full present establishes the stored image.
        host.present(canvas);
        STD_INSIST(host.presentCount() == 1);
        STD_INSIST(host.presentedRects() == 1);
        STD_INSIST(host.presentedPixels() == static_cast<u64>(width) * static_cast<u64>(height));

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                store(x, y, newAt(x, y));
            }
        }

        // One 10x10 damage rect: exactly 1 rect / 100 pixels, nothing else.
        cx::Damage damage;

        damage.add(cx::Rect{5.0f, 5.0f, 10.0f, 10.0f});
        host.present(canvas, damage);

        STD_INSIST(host.presentCount() == 2);
        STD_INSIST(host.presentedRects() == 2);
        STD_INSIST(host.presentedPixels() == 500);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const bool damaged = x >= 5 && x < 15 && y >= 5 && y < 15;

                STD_INSIST(host.presentedPixel(x, y) == (damaged ? newAt(x, y) : oldAt(x, y)));
            }
        }

        // Two disjoint rects: 2 rects and 2*2 + 3*3 = 13 pixels.
        damage.clear();
        damage.add(cx::Rect{0.0f, 0.0f, 2.0f, 2.0f});
        damage.add(cx::Rect{10.0f, 10.0f, 3.0f, 3.0f});
        host.present(canvas, damage);

        STD_INSIST(host.presentedRects() == 4);
        STD_INSIST(host.presentedPixels() == 513);

        // Partly outside the canvas: clipped to the 2x2 corner, not counted as
        // a 10x10 copy.
        damage.clear();
        damage.add(cx::Rect{18.0f, 18.0f, 10.0f, 10.0f});
        host.present(canvas, damage);

        STD_INSIST(host.presentedRects() == 5);
        STD_INSIST(host.presentedPixels() == 517);

        // Empty damage: a present call that copies nothing and changes nothing.
        const cx::Color before = host.presentedPixel(3, 3);

        damage.clear();
        host.present(canvas, damage);

        STD_INSIST(host.presentCount() == 5);
        STD_INSIST(host.presentedRects() == 5);
        STD_INSIST(host.presentedPixels() == 517);
        STD_INSIST(host.presentedPixel(3, 3) == before);
    }

    // The first damage-limited present still allocates the stored image zeroed:
    // untouched pixels are deterministic transparent black, never uninitialized
    // heap bytes.
    STD_TEST(DamageLimitedPresentZeroesTheStoredImageOnTheFirstFrame) {
        constexpr i32 width = 12;
        constexpr i32 height = 12;

        stl::Buffer pixels;

        pixels.zero(static_cast<size_t>(width) * 4 * height);

        cx::Canvas canvas{width, height, width * 4, static_cast<u8*>(pixels.mutData())};
        const cx::Color painted = cx::rgba(10, 20, 30, 255);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                u8* pixel = canvas.row(y) + static_cast<size_t>(x) * 4;

                pixel[0] = painted.r;
                pixel[1] = painted.g;
                pixel[2] = painted.b;
                pixel[3] = painted.a;
            }
        }

        HeadlessHost host;
        cx::Damage damage;

        damage.add(cx::Rect{2.0f, 2.0f, 4.0f, 4.0f});
        host.present(canvas, damage);

        STD_INSIST(host.presentCount() == 1);
        STD_INSIST(host.presentedRects() == 1);
        STD_INSIST(host.presentedPixels() == 16);
        STD_INSIST(host.presentedSize().w == 12.0f);
        STD_INSIST(host.presentedSize().h == 12.0f);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const bool damaged = x >= 2 && x < 6 && y >= 2 && y < 6;

                STD_INSIST(host.presentedPixel(x, y) == (damaged ? painted : cx::rgba(0, 0, 0, 0)));
            }
        }

        // Changing the size reallocates and zeroes again; the old damage does
        // not leak into the new image.
        u8 bigger[16 * 4 * 16] = {};

        for (size_t i = 0; i < sizeof(bigger); ++i) {
            bigger[i] = static_cast<u8>(0x5a);
        }

        cx::Canvas resized{16, 16, 16 * 4, bigger};

        damage.clear();
        damage.add(cx::Rect{0.0f, 0.0f, 1.0f, 1.0f});
        host.present(resized, damage);

        STD_INSIST(host.presentedSize().w == 16.0f);
        STD_INSIST(host.presentedPixel(0, 0) == cx::rgba(0x5a, 0x5a, 0x5a, 0x5a));
        STD_INSIST(host.presentedPixel(1, 1) == cx::rgba(0, 0, 0, 0));
    }

    // Custom chrome is modelled in-memory: the host records the published
    // regions, toggles the maximized state for the app's restore icon, and
    // delivers Quit from the close action exactly like a native close.
    STD_TEST(CustomChromeRegionsAndWindowActions) {
        HostConfig config{u8"chrome", cx::Size{320.0f, 200.0f}, 1.0f};
        config.chrome = WindowChrome::Custom;
        HeadlessHost host(config);

        STD_INSIST(host.customChrome());

        ChromeRegions regions;
        regions.caption = Rect{0.0f, 0.0f, 320.0f, 32.0f};
        regions.addInteractive(Rect{8.0f, 4.0f, 60.0f, 24.0f});
        host.setChromeRegions(regions);

        STD_INSIST(host.chromeRegions().interactiveCount == 1u);
        STD_INSIST(host.chromeRegions().captionAt(Point{200.0f, 16.0f}));
        STD_INSIST(!host.chromeRegions().captionAt(Point{20.0f, 16.0f}));
        STD_INSIST(!host.chromeRegions().captionAt(Point{200.0f, 80.0f}));

        STD_INSIST(!host.windowMaximized());
        host.toggleMaximizeWindow();
        STD_INSIST(host.windowMaximized());
        host.toggleMaximizeWindow();
        STD_INSIST(!host.windowMaximized());

        host.closeWindow();
        Event event;
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::Quit);

        HeadlessHost native(HostConfig{u8"native", cx::Size{320.0f, 200.0f}, 1.0f});
        STD_INSIST(!native.customChrome());
    }

    // M5a guard for the interactive GL path: a host without a GL surface
    // reports "no GL" through the Host interface (the base defaults), so an app
    // that asked for --gl keeps the CPU present path instead of failing. The
    // Win32 windowed surface is strictly additive, and on every platform
    // without a window GL context this is the host the app gets.
    STD_TEST(NoGlSurfaceKeepsTheCpuPath) {
        HeadlessHost host(HostConfig{u8"no gl", cx::Size{320.0f, 200.0f}, 1.0f});
        cx::Host& base = host;

        STD_INSIST(!base.enableGl());
        STD_INSIST(base.glSurface() == nullptr);
        STD_INSIST(!base.glReady());

        u8 pixels[4 * 4 * 4];

        for (size_t i = 0; i < sizeof(pixels); ++i) {
            pixels[i] = static_cast<u8>(i & 0xff);
        }

        base.present(cx::Canvas{4, 4, 16, pixels});

        STD_INSIST(host.presentCount() == 1);
        STD_INSIST(host.presentedPixel(1, 1) == cx::rgba(pixels[20], pixels[21], pixels[22], pixels[23]));
    }
}
