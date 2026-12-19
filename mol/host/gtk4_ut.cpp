#include <mol/host/gtk4.h>

#include <mol/bricks/string.h>
#include <mol/host/embed.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

#if CX_HOST_HAS_GTK4
    #include <gtk/gtk.h>

    #include <cairo.h>
#endif

#include <cstring>

using namespace stl;

// The pure mapping runs in every build: it takes GDK's stable integer values, so
// it needs neither GTK headers nor a display.
STD_TEST_SUITE(HostGtk4Map) {
    STD_TEST(KeysymsMapByRangeAndByName) {
        STD_INSIST(cx::gtk4::keyFromKeyval('a') == cx::Key::A);
        STD_INSIST(cx::gtk4::keyFromKeyval('m') == cx::Key::M);
        STD_INSIST(cx::gtk4::keyFromKeyval('z') == cx::Key::Z);
        // Uppercase keysyms come from the shifted range; both spellings work.
        STD_INSIST(cx::gtk4::keyFromKeyval('A') == cx::Key::A);
        STD_INSIST(cx::gtk4::keyFromKeyval('Z') == cx::Key::Z);
        STD_INSIST(cx::gtk4::keyFromKeyval('0') == cx::Key::Digit0);
        STD_INSIST(cx::gtk4::keyFromKeyval('9') == cx::Key::Digit9);

        for (u32 i = 0; i < 12u; ++i) {
            const cx::Key expected = static_cast<cx::Key>(static_cast<u16>(cx::Key::F1) + static_cast<u16>(i));

            STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyF1 + i) == expected);
        }
    }

    STD_TEST(SpecialKeysymsKeepLeftRightVariants) {
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keySpace) == cx::Key::Space);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyEscape) == cx::Key::Escape);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyTab) == cx::Key::Tab);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyBackspace) == cx::Key::Backspace);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyReturn) == cx::Key::Enter);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyKpEnter) == cx::Key::Enter);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyInsert) == cx::Key::Insert);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyDelete) == cx::Key::Delete);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyHome) == cx::Key::Home);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyEnd) == cx::Key::End);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyLeft) == cx::Key::Left);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyRight) == cx::Key::Right);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyUp) == cx::Key::Up);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyDown) == cx::Key::Down);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyPageUp) == cx::Key::PageUp);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyPageDown) == cx::Key::PageDown);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyShiftLeft) == cx::Key::ShiftLeft);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyShiftRight) == cx::Key::ShiftRight);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyControlLeft) == cx::Key::CtrlLeft);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyControlRight) == cx::Key::CtrlRight);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyAltLeft) == cx::Key::AltLeft);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keyAltRight) == cx::Key::AltRight);
        STD_INSIST(cx::gtk4::keyFromKeyval(cx::gtk4::keySuperLeft) == cx::Key::Unknown);
        STD_INSIST(cx::gtk4::keyFromKeyval(0u) == cx::Key::Unknown);
    }

    // Printable GDK keysyms are ASCII code points, so punctuation reaches the
    // same table as letters and digits; a shifted keysym maps back to its
    // physical key.
    STD_TEST(PunctuationKeysymsMapThroughTheAsciiTable) {
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8';')) == cx::Key::Semicolon);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8',')) == cx::Key::Comma);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'.')) == cx::Key::Period);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'/')) == cx::Key::Slash);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'-')) == cx::Key::Minus);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'=')) == cx::Key::Equal);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'`')) == cx::Key::Grave);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'[')) == cx::Key::LeftBracket);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'\\')) == cx::Key::Backslash);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8']')) == cx::Key::RightBracket);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8'\'')) == cx::Key::Apostrophe);
        STD_INSIST(cx::gtk4::keyFromKeyval(static_cast<u32>(u8':')) == cx::Key::Semicolon);
    }

    STD_TEST(ModifierStateBecomesTheCxMask) {
        STD_INSIST(cx::gtk4::modsFromState(0u) == cx::Mods::None);
        STD_INSIST(cx::gtk4::modsFromState(cx::gtk4::shiftMask) == cx::Mods::Shift);
        STD_INSIST(cx::gtk4::modsFromState(cx::gtk4::controlMask) == cx::Mods::Ctrl);
        STD_INSIST(cx::gtk4::modsFromState(cx::gtk4::altMask) == cx::Mods::Alt);
        STD_INSIST(cx::gtk4::modsFromState(cx::gtk4::superMask) == cx::Mods::Super);
        STD_INSIST(cx::gtk4::modsFromState(cx::gtk4::metaMask) == cx::Mods::Super);

        const cx::Mods both = cx::gtk4::modsFromState(cx::gtk4::shiftMask | cx::gtk4::controlMask);
        STD_INSIST(cx::hasMod(both, cx::Mods::Shift));
        STD_INSIST(cx::hasMod(both, cx::Mods::Ctrl));
        STD_INSIST(!cx::hasMod(both, cx::Mods::Alt));
    }

    STD_TEST(ButtonsMapToTheX11Convention) {
        STD_INSIST(cx::gtk4::buttonFromGdkButton(cx::gtk4::buttonLeft) == cx::MouseButton::Left);
        STD_INSIST(cx::gtk4::buttonFromGdkButton(cx::gtk4::buttonMiddle) == cx::MouseButton::Middle);
        STD_INSIST(cx::gtk4::buttonFromGdkButton(cx::gtk4::buttonRight) == cx::MouseButton::Right);
        STD_INSIST(cx::gtk4::buttonFromGdkButton(cx::gtk4::buttonBack) == cx::MouseButton::X1);
        STD_INSIST(cx::gtk4::buttonFromGdkButton(cx::gtk4::buttonForward) == cx::MouseButton::X2);
        // Wheel buttons are not cx buttons.
        STD_INSIST(cx::gtk4::buttonFromGdkButton(4u) == cx::MouseButton::None);
        STD_INSIST(cx::gtk4::buttonFromGdkButton(5u) == cx::MouseButton::None);
    }

    STD_TEST(ScrollDeltasFlipToTheCxNotchConvention) {
        // GTK: positive dy = scroll down. cx: positive y = away from the user.
        const cx::Point down = cx::gtk4::wheelFromDeltas(0.0f, 1.0f);
        STD_INSIST(down.x == 0.0f && down.y == -1.0f);

        const cx::Point up = cx::gtk4::wheelFromDeltas(0.0f, -2.0f);
        STD_INSIST(up.x == 0.0f && up.y == 2.0f);

        // x keeps its sign: positive scrolls right in both vocabularies.
        const cx::Point right = cx::gtk4::wheelFromDeltas(1.0f, 0.0f);
        STD_INSIST(right.x == 1.0f && right.y == 0.0f);
    }

    // GTK's preedit cursor is "in characters" (code points), a third unit next
    // to Qt's UTF-16 index and cx's UTF-8 byte offset. The bridge converts it
    // here, and an astral code point counts once although it is four bytes.
    STD_TEST(PreeditCursorConvertsCharactersToUtf8Bytes) {
        const StringView ascii(u8"abc");
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(ascii, 0) == 0);
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(ascii, 2) == 2);
        // Out of range clamps to the text length.
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(ascii, 99) == 3);

        const StringView cjk(u8"かき");
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(cjk, 1) == 3);
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(cjk, 2) == 6);

        const StringView astral(u8"😀");
        STD_INSIST(cx::gtk4::utf8OffsetFromChars(astral, 1) == 4);

        STD_INSIST(cx::gtk4::utf8OffsetFromChars(StringView{}, 1) == 0);
    }

    STD_TEST(CanvasSizeRoundsLogicalToPhysical) {
        const cx::Size one = cx::gtk4::canvasSize(cx::Size{320.0f, 200.0f}, 1.0f);
        STD_INSIST(one.w == 320.0f && one.h == 200.0f);

        const cx::Size scaled = cx::gtk4::canvasSize(cx::Size{320.0f, 200.0f}, 2.0f);
        STD_INSIST(scaled.w == 640.0f && scaled.h == 400.0f);

        const cx::Size fractional = cx::gtk4::canvasSize(cx::Size{10.4f, 10.6f}, 1.0f);
        STD_INSIST(fractional.w == 10.0f && fractional.h == 11.0f);

        const cx::Size fallback = cx::gtk4::canvasSize(cx::Size{10.0f, 20.0f}, 0.0f);
        STD_INSIST(fallback.w == 10.0f && fallback.h == 20.0f);

        const cx::Size empty = cx::gtk4::canvasSize(cx::Size{-4.0f, 0.0f}, 1.0f);
        STD_INSIST(empty.w == 0.0f && empty.h == 0.0f);
    }
}

#if CX_HOST_HAS_GTK4
namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    class ClickView final: public cx::View {
    public:
        void paint(cx::DrawList& out) const override {
            out.rect(bounds(), cx::rgb(0, 200, 0));
        }

        bool onEvent(cx::Event const& event) override {
            if (event.type == cx::EventType::MouseDown && event.button == cx::MouseButton::Left) {
                ++clicks;

                invalidate();

                return true;
            }

            return false;
        }

        u32 clicks = 0;
    };

    struct Frame {
        stl::Buffer pixels;
        cx::Canvas canvas{0, 0, 0, nullptr};

        void init(i32 width, i32 height) {
            const i32 stride = width * 4;

            pixels.grow(static_cast<size_t>(stride) * static_cast<size_t>(height));
            std::memset(pixels.mutData(), 0, static_cast<size_t>(stride) * static_cast<size_t>(height));
            canvas = cx::Canvas{width, height, stride, static_cast<u8*>(pixels.mutData())};
        }
    };

    // One field in a root, painted once so frame counting starts clean.
    struct FieldScene {
        cx::String field;
        cx::ViewRoot root;
        cx::DrawList list;

        void init(cx::Rect bounds) {
            root.setRoot(&field);
            field.arrange(bounds);
            STD_INSIST(root.paint(list));
        }

        ~FieldScene() {
            root.setRoot(nullptr);
        }

        bool handle(cx::Event const& event) {
            const bool handled = root.handle(event);

            if (handled) {
                STD_INSIST(root.paint(list));
            }

            return handled;
        }
    };
}

STD_TEST_SUITE(HostGtk4) {
    // GTK has no offscreen backend: with a display the surface is live, without
    // one the adapter must be inert. Both branches are asserted, so this test is
    // honest in a bare environment too (docs/ARCH.md section 15 records which ran).
    STD_TEST(AvailableMatchesTheDisplay) {
        STD_INSIST(cx::Gtk4Embed::hasGtk4());

        cx::Gtk4Embed embed;

        if (!embed.available()) {
            STD_INSIST(embed.surface().widget() == nullptr);
            STD_INSIST(embed.surface().canvas().empty());
            STD_INSIST(embed.surface().size().w == 0.0f && embed.surface().size().h == 0.0f);
            STD_INSIST(!embed.surface().paintToCairo(nullptr, 64, 48));

            embed.surface().resize(cx::Size{64.0f, 48.0f});
            embed.surface().pump();
            STD_INSIST(embed.surface().paints() == 0u && embed.surface().queues() == 0u);

            return;
        }

        STD_INSIST(embed.surface().widget() != nullptr);
        STD_INSIST(embed.surface().canvas().width == 640);
        STD_INSIST(embed.surface().canvas().height == 480);
        STD_INSIST(embed.surface().canvas().stride == 640 * 4);
        STD_INSIST(embed.size().w == 640.0f && embed.size().h == 480.0f);

        embed.surface().resize(cx::Size{64.0f, 48.0f});
        STD_INSIST(embed.size().w == 64.0f && embed.size().h == 48.0f);
        STD_INSIST(embed.surface().canvas().width == 64);
        STD_INSIST(embed.surface().canvas().height == 48);
    }

    STD_TEST(DamageLimitedPresentOnlyTouchesDamagedPixels) {
        cx::Gtk4Embed embed;

        if (!embed.available()) {
            return;
        }

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        ClickView root;
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&root);
        root.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));

        Frame frame;
        frame.init(64, 48);
        cx::rasterize(list, frame.canvas);

        cx::Damage taken{};
        viewRoot.takeDamage(taken);
        STD_INSIST(!taken.empty());

        const u64 queuesBefore = surface.queues();
        embed.present(frame.canvas, taken);
        STD_INSIST(embed.embedHost().presentedFrames() == 1u);
        STD_INSIST(surface.queues() == queuesBefore + 1u);

        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                STD_INSIST(surface.canvas().row(y)[x * 4 + 1] == 200u);
            }
        }

        // A blue frame with an 8x8 damage rect changes only those pixels.
        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                u8* pixel = frame.canvas.row(y) + x * 4;

                pixel[0] = 0u;
                pixel[1] = 0u;
                pixel[2] = 255u;
                pixel[3] = 255u;
            }
        }

        cx::Damage small{};
        small.add(cx::Rect{16.0f, 16.0f, 8.0f, 8.0f});
        embed.present(frame.canvas, small);
        STD_INSIST(embed.embedHost().presentedFrames() == 2u);
        STD_INSIST(surface.queues() == queuesBefore + 2u);

        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                const u8* pixel = surface.canvas().row(y) + x * 4;
                const bool inside = x >= 16 && x < 24 && y >= 16 && y < 24;

                if (inside) {
                    STD_INSIST(pixel[2] == 255u && pixel[1] == 0u);
                } else {
                    STD_INSIST(pixel[1] == 200u && pixel[2] == 0u);
                }
            }
        }

        viewRoot.setRoot(nullptr);
    }

    STD_TEST(CairoPaintRendersTheCanvasInPremultipliedBgra) {
        cx::Gtk4Embed embed;

        if (!embed.available()) {
            return;
        }

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        Frame frame;
        frame.init(64, 48);

        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                u8* pixel = frame.canvas.row(y) + x * 4;

                pixel[0] = 0u;
                pixel[1] = 200u;
                pixel[2] = 0u;
                pixel[3] = 255u;
            }
        }

        embed.present(frame.canvas);

        cairo_surface_t* target = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 48);
        cairo_t* cr = cairo_create(target);
        const u64 paintsBefore = surface.paints();

        STD_INSIST(surface.paintToCairo(cr, 64, 48));
        STD_INSIST(surface.paints() == paintsBefore + 1u);

        cairo_destroy(cr);
        cairo_surface_flush(target);

        const u8* data = reinterpret_cast<const u8*>(cairo_image_surface_get_data(target));
        const i32 stride = cairo_image_surface_get_stride(target);

        STD_INSIST(data != nullptr);

        const u8* pixel = data + static_cast<size_t>(24) * static_cast<size_t>(stride) + 32u * 4u;

        // cairo's native ARGB32 on this little-endian host is B,G,R,A.
        STD_INSIST(pixel[0] == 0u);
        STD_INSIST(pixel[1] == 200u);
        STD_INSIST(pixel[2] == 0u);
        STD_INSIST(pixel[3] == 255u);

        cairo_surface_destroy(target);
    }

    STD_TEST(InputEntryPointsFeedTheHostQueueAndARealView) {
        cx::Gtk4Embed embed;

        if (!embed.available()) {
            return;
        }

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        ClickView root;
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&root);
        root.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));

        surface.dispatchPointerMotion(cx::Point{10.0f, 12.0f}, cx::gtk4::shiftMask);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseMove);
        STD_INSIST(event.pos.x == 10.0f && event.pos.y == 12.0f);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Shift));

        surface.dispatchButton(cx::gtk4::buttonLeft, true, cx::Point{20.0f, 24.0f}, cx::gtk4::controlMask);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseDown);
        STD_INSIST(event.button == cx::MouseButton::Left);
        STD_INSIST(event.pos.x == 20.0f && event.pos.y == 24.0f);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Ctrl));

        // The translated event drives the same view tree a real app would have.
        STD_INSIST(viewRoot.handle(event));
        STD_INSIST(root.clicks == 1u);
        STD_INSIST(!viewRoot.damage().empty());

        surface.dispatchButton(cx::gtk4::buttonRight, false, cx::Point{20.0f, 24.0f}, 0u);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseUp);
        STD_INSIST(event.button == cx::MouseButton::Right);

        surface.dispatchScroll(cx::Point{0.0f, -1.0f}, cx::Point{5.0f, 6.0f}, 0u);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::Wheel);
        STD_INSIST(event.pos.x == 5.0f && event.pos.y == 6.0f);
        STD_INSIST(event.wheel.x == 0.0f && event.wheel.y == 1.0f);

        surface.dispatchKey(true, 'a', cx::gtk4::shiftMask);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Shift));
        STD_INSIST(event.text == StringView(u8"a"));

        surface.dispatchKey(false, 'a', 0u);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyUp);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(event.text.empty());

        STD_INSIST(!surface.focused());
        surface.dispatchFocus(true);
        STD_INSIST(surface.focused());
        surface.dispatchFocus(false);
        STD_INSIST(!surface.focused());

        STD_INSIST(!embed.poll(event));

        viewRoot.setRoot(nullptr);
    }

    STD_TEST(IdleProducesNoDrawsOrFrames) {
        cx::Gtk4Embed embed;

        if (!embed.available()) {
            return;
        }

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        Frame frame;
        frame.init(64, 48);
        embed.present(frame.canvas);

        const u64 paints = surface.paints();
        const u64 queues = surface.queues();
        const u64 frames = embed.embedHost().presentedFrames();

        surface.pump();
        surface.pump();

        STD_INSIST(surface.paints() == paints);
        STD_INSIST(surface.queues() == queues);
        STD_INSIST(embed.embedHost().presentedFrames() == frames);
    }

    STD_TEST(ResizeUpdatesTheHostAndCanvas) {
        cx::Gtk4Embed embed;

        if (!embed.available()) {
            return;
        }

        auto& surface = embed.surface();
        surface.resize(cx::Size{128.0f, 96.0f});

        STD_INSIST(embed.size().w == 128.0f && embed.size().h == 96.0f);
        STD_INSIST(surface.canvas().width == 128 && surface.canvas().height == 96);
        STD_INSIST(surface.canvas().stride == 128 * 4);

        Frame frame;
        frame.init(128, 96);
        embed.present(frame.canvas);

        STD_INSIST(embed.embedHost().presentedPixels() == 128u * 96u);
    }
}

// B16: the GTK IME bridge. A real GtkIMContext cannot be created without a
// display (GTK4 has no offscreen backend), so the suite drives the exact entry
// points the "preedit-changed"/"commit" signal handlers call. They are
// platform-free: the surface queues Composition* events for the app loop, and
// the field, the root and the frame counter are the same ones a live embedder
// would use. The GtkIMContext signal glue itself is compile-checked only.
STD_TEST_SUITE(EmbedIme) {
    STD_TEST(GtkPreeditReachesTheFieldAndCommitInsertsInOneFrame) {
        STD_INSIST(cx::Gtk4Embed::hasGtk4());

        cx::Gtk4Embed embed;
        auto& surface = embed.surface();

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        surface.dispatchImePreedit(StringView(u8"k"));

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"k"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composing());
        STD_INSIST(scene.field.composition() == StringView(u8"k"));
        STD_INSIST(scene.field.Value().empty());

        surface.dispatchImePreedit(StringView(u8"か"));

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.text == StringView(u8"か"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composition() == StringView(u8"か"));

        // The caret publish is on the same path; without an IM context (no
        // display) it is a no-op that must not queue anything or crash.
        surface.setImeState(cx::ImeState{scene.field.caretRect(), scene.field.Value(), scene.field.caret()});
        STD_INSIST(!embed.poll(event));

        const u64 frames = scene.root.frame().frames();

        surface.dispatchImeCommit(StringView(u8"か"));

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(event.text == StringView(u8"か"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value() == StringView(u8"か"));

        // One commit is exactly one frame; a clean second paint adds none.
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);
        STD_INSIST(!scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }

    STD_TEST(GtkEmptyPreeditCancelsTheComposition) {
        STD_INSIST(cx::Gtk4Embed::hasGtk4());

        cx::Gtk4Embed embed;
        auto& surface = embed.surface();

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        surface.dispatchImePreedit(StringView(u8"xy"));

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composition() == StringView(u8"xy"));

        const u64 frames = scene.root.frame().frames();

        // GTK reports a cancelled composition as a preedit-changed with an empty
        // preedit; the bridge maps that to CompositionCancel.
        surface.dispatchImePreedit(StringView{});

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCancel);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value().empty());
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);
        STD_INSIST(!scene.root.paint(scene.list));

        // Nothing left to cancel: no event, no frame.
        surface.dispatchImePreedit(StringView{});
        STD_INSIST(!embed.poll(event));
    }

    // B16: the preedit changed handler converts GTK's character cursor to a
    // UTF-8 byte offset and passes it to this exact entry point; the composition
    // caret belongs where the IME says, not at the preview end.
    STD_TEST(GtkPreeditCursorReachesTheField) {
        STD_INSIST(cx::Gtk4Embed::hasGtk4());

        cx::Gtk4Embed embed;
        auto& surface = embed.surface();

        FieldScene scene;
        scene.init(cx::Rect{10.0f, 20.0f, 180.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        // "かき" with the cursor after the first character: one character is
        // three UTF-8 bytes. This is what the handler derives.
        surface.dispatchImePreedit(StringView(u8"かき"), cx::gtk4::utf8OffsetFromChars(StringView(u8"かき"), 1));

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"かき"));
        STD_INSIST(event.textCaret == 3);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.compositionCaret() == 3);

        const cx::Rect middle = scene.field.caretRect();
        STD_INSIST(middle.w == 1.0f);
        STD_INSIST(scene.root.paint(scene.list));

        // A context that reports no cursor leaves the caret at the preview end.
        surface.dispatchImePreedit(StringView(u8"かき"));

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.textCaret == cx::noTextCaret);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.compositionCaret() == 6);
        STD_INSIST(scene.field.caretRect().x > middle.x);

        // The commit inserts the whole preview in one frame.
        const u64 frames = scene.root.frame().frames();

        surface.dispatchImeCommit(StringView(u8"かき"));

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value() == StringView(u8"かき"));
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }
}
#endif
