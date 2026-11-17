#include <mol/host/embed.h>
#include <mol/time/clock.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

#include <cstring>

using namespace stl;

namespace {
    struct Surface {
        stl::Buffer pixels;
        cx::Canvas canvas{};

        void init(i32 width, i32 height) {
            const i32 stride = width * 4 + 8;

            pixels.grow(static_cast<size_t>(stride) * static_cast<size_t>(height));
            std::memset(pixels.mutData(), 0xAA, static_cast<size_t>(stride) * static_cast<size_t>(height));
            canvas = cx::Canvas{width, height, stride, static_cast<u8*>(pixels.mutData())};
        }
    };
}

STD_TEST_SUITE(HostEmbed) {
    STD_TEST(QueueIsFifoAndReportsOverflow) {
        cx::EmbedHost host;

        for (u32 i = 0; i < cx::EmbedHost::maxQueuedEvents; ++i) {
            cx::Event event{};
            event.type = cx::EventType::KeyDown;
            event.key = static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(i % 26u));
            STD_INSIST(host.pushEvent(event));
        }

        cx::Event extra{};
        extra.type = cx::EventType::Quit;
        STD_INSIST(!host.pushEvent(extra));
        STD_INSIST(host.droppedEvents() == 1);

        cx::Event first{};
        STD_INSIST(host.poll(first));
        STD_INSIST(first.type == cx::EventType::KeyDown);
        STD_INSIST(first.key == cx::Key::A);
    }

    STD_TEST(EmptyPollLeavesTheEventUntouched) {
        cx::EmbedHost host;
        cx::Event event{};
        event.type = cx::EventType::Quit;

        STD_INSIST(!host.poll(event));
        STD_INSIST(event.type == cx::EventType::Quit);
    }

    STD_TEST(WaitBlocksUntilTheDeadlineThenReturnsFalse) {
        cx::EmbedHost host;
        const u64 start = cx::nowUs();
        const u64 deadline = start + 20000u;

        STD_INSIST(!host.wait(cx::noWaitUs));
        STD_INSIST(!host.wait(deadline));

        const u64 elapsed = cx::nowUs() - start;
        STD_INSIST(elapsed >= 15000u);
    }

    STD_TEST(WaitReturnsImmediatelyWhenAnEventIsQueued) {
        cx::EmbedHost host;
        cx::Event quit{};
        quit.type = cx::EventType::Quit;
        STD_INSIST(host.pushEvent(quit));

        const u64 start = cx::nowUs();
        STD_INSIST(host.wait(cx::nowUs() + 5000000u));
        STD_INSIST(cx::nowUs() - start < 50000u);

        cx::Event polled{};
        STD_INSIST(host.poll(polled));
        STD_INSIST(polled.type == cx::EventType::Quit);
    }

    STD_TEST(FullPresentCopiesTheWholeCanvas) {
        Surface surface;
        surface.init(8, 4);
        cx::EmbedHost host;
        host.setCanvas(surface.canvas);

        stl::Buffer source;
        source.grow(static_cast<size_t>(8) * 4u * 4u);
        std::memset(source.mutData(), 0x11, static_cast<size_t>(8) * 4u * 4u);
        const cx::Canvas frame{8, 4, 8 * 4, static_cast<u8*>(source.mutData())};

        host.present(frame);

        STD_INSIST(host.presentedFrames() == 1);
        STD_INSIST(host.presentedPixels() == 8u * 4u);

        const u8* first = static_cast<const u8*>(surface.pixels.data());
        STD_INSIST(first[0] == 0x11);
        STD_INSIST(host.lastDamage().count() == 1u);
    }

    STD_TEST(DamagePresentCopiesOnlyDamagedPixels) {
        Surface surface;
        surface.init(8, 4);
        cx::EmbedHost host;
        host.setCanvas(surface.canvas);

        stl::Buffer source;
        source.grow(static_cast<size_t>(8) * 4u * 4u);
        std::memset(source.mutData(), 0x11, static_cast<size_t>(8) * 4u * 4u);
        const cx::Canvas frame{8, 4, 8 * 4, static_cast<u8*>(source.mutData())};

        cx::Damage damage{};
        damage.add(cx::Rect{3.0f, 1.0f, 2.0f, 2.0f});
        host.present(frame, damage);

        STD_INSIST(host.presentedPixels() == 4u);

        for (i32 y = 0; y < 4; ++y) {
            for (i32 x = 0; x < 8; ++x) {
                const u8 value = surface.canvas.row(y)[x * 4];
                const bool inside = x >= 3 && x < 5 && y >= 1 && y < 3;
                STD_INSIST(value == (inside ? 0x11 : 0xAA));
            }
        }

        // Stride padding is never touched by a present.
        const u8* row = surface.canvas.row(0) + 8 * 4;
        STD_INSIST(row[0] == 0xAA && row[1] == 0xAA);
    }

    STD_TEST(ResizeAndDpiAreReported) {
        cx::HostConfig config{};
        config.size = cx::Size{320.0f, 200.0f};
        config.dpiScale = 1.5f;
        cx::EmbedHost host(config);

        STD_INSIST(host.size().w == 320.0f && host.size().h == 200.0f);
        STD_INSIST(host.dpiScale() == 1.5f);

        host.setSize(cx::Size{640.0f, 480.0f});
        host.setDpiScale(2.0f);
        STD_INSIST(host.size().w == 640.0f);
        STD_INSIST(host.dpiScale() == 2.0f);
    }
}
