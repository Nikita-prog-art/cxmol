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

    // Event::text is a borrowed view in the host contract, but the queue must own
    // it: a toolkit reuses one scratch buffer for every key, and a commit that
    // arrives before the app loop polls must still read the bytes it was given.
    STD_TEST(QueuedTextIsCopiedPerEvent) {
        cx::EmbedHost host;
        u8 scratch[8] = {};

        for (u32 i = 0; i < 2u; ++i) {
            scratch[0] = static_cast<u8>(u8'a' + i);
            scratch[1] = static_cast<u8>(u8'A' + i);

            cx::Event event{};
            event.type = cx::EventType::CompositionCommit;
            event.text = StringView(scratch, 2);
            STD_INSIST(host.pushEvent(event));

            // The caller's buffer is overwritten immediately, like a toolkit
            // reusing its UTF-8 scratch on the next event.
            scratch[0] = 0;
            scratch[1] = 0;
        }

        cx::Event first{};
        STD_INSIST(host.poll(first));
        STD_INSIST(first.text == StringView(u8"aA"));

        cx::Event second{};
        STD_INSIST(host.poll(second));
        STD_INSIST(second.text == StringView(u8"bB"));
    }

    // The composition helpers are the one place that picks Start vs Update; they
    // must never touch the tree and must not invent events for a quiet IME.
    STD_TEST(CompositionPreeditStartsUpdatesAndCancels) {
        cx::EmbedHost host;
        STD_INSIST(!host.composing());

        host.pushCompositionPreedit(StringView(u8"k"));
        STD_INSIST(host.composing());

        cx::Event event{};
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"k"));

        host.pushCompositionPreedit(StringView(u8"ka"));
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.text == StringView(u8"ka"));

        // An empty preview ends the composition, exactly once: a second one is
        // silent and the composing flag is already clear.
        host.pushCompositionPreedit(StringView{});
        STD_INSIST(!host.composing());
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCancel);
        STD_INSIST(event.text.empty());

        host.pushCompositionPreedit(StringView{});
        STD_INSIST(!host.poll(event));

        // ... and a cancel for a composition that never started is not an event.
        host.pushCompositionCancel();
        STD_INSIST(!host.poll(event));
    }

    STD_TEST(CompositionCommitClearsComposingAndOwnsTheBytes) {
        cx::EmbedHost host;
        u8 scratch[8] = {};

        host.pushCompositionPreedit(StringView(u8"k"));

        // The commit is written over the scratch the preedit used: the queued
        // Start must keep its own copy.
        scratch[0] = 0xe3;
        scratch[1] = 0x81;
        scratch[2] = 0x8b;  // "か"
        host.pushCompositionCommit(StringView(scratch, 3));
        STD_INSIST(!host.composing());
        scratch[0] = 0;

        cx::Event event{};
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"k"));

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(event.text == StringView(u8"か"));

        STD_INSIST(!host.poll(event));
    }

    // The toolkit's preedit cursor is an offset into its own string; the queue
    // truncates a preview that does not fit, so the queued caret has to move
    // with the copied bytes and can never land inside a sequence.
    STD_TEST(CompositionCaretIsClampedToTheCopiedPreview) {
        cx::EmbedHost host;

        // 43 three-byte characters are 129 bytes; maxEventText (128) keeps 42 of
        // them (126 bytes) and the cursor reported at the end clamps to 126.
        u8 longPreedit[129] = {};

        for (u32 i = 0; i < 43u; ++i) {
            longPreedit[i * 3u + 0u] = 0xe3;
            longPreedit[i * 3u + 1u] = 0x81;
            longPreedit[i * 3u + 2u] = 0x82;
        }

        host.pushCompositionPreedit(StringView(longPreedit, sizeof(longPreedit)), 129);

        cx::Event event{};
        STD_INSIST(host.poll(event));
        STD_INSIST(event.text.length() == 126);
        STD_INSIST(event.textCaret == 126);

        // A caret inside a sequence rounds down to the sequence start.
        host.pushCompositionPreedit(StringView(u8"かき"), 4);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.text == StringView(u8"かき"));
        STD_INSIST(event.textCaret == 3);

        // "No cursor reported" survives the queue: the field then uses the end.
        host.pushCompositionPreedit(StringView(u8"k"));
        STD_INSIST(host.poll(event));
        STD_INSIST(event.textCaret == cx::noTextCaret);

        // A commit carries no cursor at all; nothing invents one.
        host.pushCompositionCommit(StringView(u8"か"));
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(event.textCaret == cx::noTextCaret);

        STD_INSIST(!host.poll(event));
    }
}
