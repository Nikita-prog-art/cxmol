#include <mol/host/qt5.h>

#include <mol/bricks/scroll.h>
#include <mol/bricks/string.h>
#include <mol/host/embed.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

#if CX_HOST_HAS_QT5
    #include <QtCore/QCoreApplication>
    #include <QtCore/QString>
    #include <QtGui/QFocusEvent>
    #include <QtGui/QImage>
    #include <QtGui/QInputMethodEvent>
    #include <QtGui/QKeyEvent>
    #include <QtGui/QMouseEvent>
    #include <QtGui/QWheelEvent>
    #include <QtWidgets/QApplication>
    #include <QtWidgets/QWidget>
#endif

#include <cstring>

using namespace stl;

// The pure mapping runs in every build: it takes Qt's stable integer values, so
// it needs neither the toolkit headers nor a QApplication. This file is compiled
// twice: into the main suite without CX_WITH_QT5 (map tests plus the honest
// skip line) and into .build/tst/test-qt5 with it (those tests plus the real
// adapter and IME suites). See build.py for why Qt5 has its own test binary.
STD_TEST_SUITE(HostQt5Map) {
    STD_TEST(LettersDigitsAndFunctionKeysMapByRange) {
        STD_INSIST(cx::qt5::keyFromKeyCode('A') == cx::Key::A);
        STD_INSIST(cx::qt5::keyFromKeyCode('M') == cx::Key::M);
        STD_INSIST(cx::qt5::keyFromKeyCode('Z') == cx::Key::Z);
        STD_INSIST(cx::qt5::keyFromKeyCode('0') == cx::Key::Digit0);
        STD_INSIST(cx::qt5::keyFromKeyCode('7') == cx::Key::Digit7);
        STD_INSIST(cx::qt5::keyFromKeyCode('9') == cx::Key::Digit9);

        for (u32 i = 0; i < 12u; ++i) {
            const cx::Key expected = static_cast<cx::Key>(static_cast<u16>(cx::Key::F1) + static_cast<u16>(i));

            STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyF1 + i) == expected);
        }
    }

    STD_TEST(SpecialKeysMapToTheCxEnum) {
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keySpace) == cx::Key::Space);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyEscape) == cx::Key::Escape);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyTab) == cx::Key::Tab);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyBackspace) == cx::Key::Backspace);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyReturn) == cx::Key::Enter);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyEnter) == cx::Key::Enter);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyInsert) == cx::Key::Insert);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyDelete) == cx::Key::Delete);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyHome) == cx::Key::Home);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyEnd) == cx::Key::End);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyLeft) == cx::Key::Left);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyRight) == cx::Key::Right);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyUp) == cx::Key::Up);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyDown) == cx::Key::Down);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyPageUp) == cx::Key::PageUp);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyPageDown) == cx::Key::PageDown);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyShift) == cx::Key::ShiftLeft);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyControl) == cx::Key::CtrlLeft);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyAlt) == cx::Key::AltLeft);
        STD_INSIST(cx::qt5::keyFromKeyCode(cx::qt5::keyMeta) == cx::Key::Unknown);
        STD_INSIST(cx::qt5::keyFromKeyCode(0u) == cx::Key::Unknown);
    }

    STD_TEST(PunctuationMapsThroughTheAsciiTable) {
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8';')) == cx::Key::Semicolon);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8',')) == cx::Key::Comma);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'.')) == cx::Key::Period);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'/')) == cx::Key::Slash);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'-')) == cx::Key::Minus);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'=')) == cx::Key::Equal);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'`')) == cx::Key::Grave);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'[')) == cx::Key::LeftBracket);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'\\')) == cx::Key::Backslash);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8']')) == cx::Key::RightBracket);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'\'')) == cx::Key::Apostrophe);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8':')) == cx::Key::Semicolon);
        STD_INSIST(cx::qt5::keyFromKeyCode(static_cast<u32>(u8'?')) == cx::Key::Slash);
    }

    STD_TEST(ModifierBitsBecomeTheCxMask) {
        STD_INSIST(cx::qt5::modsFromModifierBits(0u) == cx::Mods::None);
        STD_INSIST(cx::qt5::modsFromModifierBits(cx::qt5::shiftModifier) == cx::Mods::Shift);
        STD_INSIST(cx::qt5::modsFromModifierBits(cx::qt5::controlModifier) == cx::Mods::Ctrl);
        STD_INSIST(cx::qt5::modsFromModifierBits(cx::qt5::altModifier) == cx::Mods::Alt);
        STD_INSIST(cx::qt5::modsFromModifierBits(cx::qt5::metaModifier) == cx::Mods::Super);

        const cx::Mods both = cx::qt5::modsFromModifierBits(cx::qt5::shiftModifier | cx::qt5::controlModifier);
        STD_INSIST(cx::hasMod(both, cx::Mods::Shift));
        STD_INSIST(cx::hasMod(both, cx::Mods::Ctrl));
        STD_INSIST(!cx::hasMod(both, cx::Mods::Alt));
    }

    STD_TEST(ButtonsMapWithXButtonsLast) {
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::leftButton) == cx::MouseButton::Left);
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::rightButton) == cx::MouseButton::Right);
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::middleButton) == cx::MouseButton::Middle);
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::backButton) == cx::MouseButton::X1);
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::forwardButton) == cx::MouseButton::X2);
        STD_INSIST(cx::qt5::buttonFromButtonCode(0u) == cx::MouseButton::None);
        STD_INSIST(cx::qt5::buttonFromButtonCode(cx::qt5::backButton | cx::qt5::forwardButton) == cx::MouseButton::None);
    }

    STD_TEST(AngleDeltaBecomesNotches) {
        STD_INSIST(cx::qt5::wheelNotches(120) == 1.0f);
        STD_INSIST(cx::qt5::wheelNotches(-120) == -1.0f);
        STD_INSIST(cx::qt5::wheelNotches(240) == 2.0f);
        STD_INSIST(cx::qt5::wheelNotches(60) == 0.5f);
        STD_INSIST(cx::qt5::wheelNotches(0) == 0.0f);
    }

    // Qt counts QString indices (UTF-16 code units), cx carries UTF-8 bytes: the
    // adapter converts, and an astral code point is two units.
    STD_TEST(Utf16PositionCountsQStringUnits) {
        const StringView ascii(u8"abc");
        STD_INSIST(cx::qt5::utf16Position(ascii, 0) == 0);
        STD_INSIST(cx::qt5::utf16Position(ascii, 2) == 2);
        STD_INSIST(cx::qt5::utf16Position(ascii, 3) == 3);
        // Out of range clamps to the text length.
        STD_INSIST(cx::qt5::utf16Position(ascii, 99) == 3);

        const StringView cjk(u8"かき");
        STD_INSIST(cx::qt5::utf16Position(cjk, 3) == 1);
        STD_INSIST(cx::qt5::utf16Position(cjk, 6) == 2);
        // A byte offset inside a sequence rounds down to the sequence start.
        STD_INSIST(cx::qt5::utf16Position(cjk, 4) == 1);

        const StringView astral(u8"😀");
        STD_INSIST(cx::qt5::utf16Position(astral, 4) == 2);
        STD_INSIST(cx::qt5::utf16Position(astral, 2) == 0);

        STD_INSIST(cx::qt5::utf16Position(StringView{}, 0) == 0);
    }

    // The inverse conversion, for the preedit cursor: QInputMethodEvent's Cursor
    // attribute start is a QString index and the queue carries UTF-8 bytes.
    STD_TEST(Utf8OffsetIsTheInverseOfUtf16Position) {
        const StringView ascii(u8"abc");
        STD_INSIST(cx::qt5::utf8Offset(ascii, 0) == 0);
        STD_INSIST(cx::qt5::utf8Offset(ascii, 2) == 2);
        // Out of range clamps to the text length.
        STD_INSIST(cx::qt5::utf8Offset(ascii, 99) == 3);

        const StringView cjk(u8"かき");
        STD_INSIST(cx::qt5::utf8Offset(cjk, 1) == 3);
        STD_INSIST(cx::qt5::utf8Offset(cjk, 2) == 6);

        // An astral code point is one code point but two UTF-16 units; an index
        // inside the surrogate pair rounds down to the code point start.
        const StringView astral(u8"😀");
        STD_INSIST(cx::qt5::utf8Offset(astral, 1) == 0);
        STD_INSIST(cx::qt5::utf8Offset(astral, 2) == 4);

        STD_INSIST(cx::qt5::utf8Offset(StringView{}, 1) == 0);

        // Round trip: every boundary maps back to itself.
        STD_INSIST(cx::qt5::utf8Offset(cjk, static_cast<u32>(cx::qt5::utf16Position(cjk, 3))) == 3);
    }

    STD_TEST(CanvasSizeRoundsLogicalToPhysical) {
        const cx::Size one = cx::qt5::canvasSize(cx::Size{320.0f, 200.0f}, 1.0f);
        STD_INSIST(one.w == 320.0f && one.h == 200.0f);

        const cx::Size half = cx::qt5::canvasSize(cx::Size{320.0f, 200.0f}, 1.5f);
        STD_INSIST(half.w == 480.0f && half.h == 300.0f);

        const cx::Size two = cx::qt5::canvasSize(cx::Size{64.0f, 48.0f}, 2.0f);
        STD_INSIST(two.w == 128.0f && two.h == 96.0f);

        // Non-positive scales fall back to 1, non-positive sizes clamp to 0.
        const cx::Size fallback = cx::qt5::canvasSize(cx::Size{10.0f, 20.0f}, 0.0f);
        STD_INSIST(fallback.w == 10.0f && fallback.h == 20.0f);

        const cx::Size empty = cx::qt5::canvasSize(cx::Size{-4.0f, 0.0f}, 1.0f);
        STD_INSIST(empty.w == 0.0f && empty.h == 0.0f);

        // 10.4 rounds down, 10.6 rounds up.
        STD_INSIST(cx::qt5::canvasSize(cx::Size{10.4f, 10.6f}, 1.0f).w == 10.0f);
        STD_INSIST(cx::qt5::canvasSize(cx::Size{10.4f, 10.6f}, 1.0f).h == 11.0f);
    }

#if !CX_HOST_HAS_QT5 && !defined(CX_TEST_WITH_QT5)
    // Honest skip: the adapter and its real-toolkit tests live in
    // .build/tst/test-qt5, which build.py only creates when pkg-config resolves
    // Qt5Widgets. The map tests above still ran. When Qt5 *is* installed the
    // main suite is told so (CX_TEST_WITH_QT5, no include paths) and does not
    // print this line: the dedicated binary is the one that skipped nothing.
    STD_TEST(AdapterTestsSkipWithoutTheToolkit) {
        _ctx.output() << StringView(u8"SKIP: pkg-config found no Qt5Widgets; the Qt5 adapter suite was not built") << endL;
    }
#endif
}

#if CX_HOST_HAS_QT5
namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    // A view that turns a primary-button press into damage: enough of a real
    // scene to prove that events polled from the adapter drive cxmol's input
    // path, not just the host queue.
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

    // One QApplication per process: Qt does not support creating a second one
    // after the first is destroyed, so the suite keeps the only instance alive.
    // QT_QPA_PLATFORM is set just for its construction and restored afterwards;
    // the offscreen platform never maps a window on screen. The Qt5 suite runs
    // in its own binary, so it never shares a process with the Qt6 one: Qt5 and
    // Qt6 export the same C++ symbols and a single link would bind half of them
    // to the wrong ABI.
    QApplication* testApplication() {
        if (QCoreApplication::instance() != nullptr) {
            return qobject_cast<QApplication*>(QCoreApplication::instance());
        }

        qputenv("QT_QPA_PLATFORM", "offscreen");

        static int argc = 1;
        static char name[] = "test-qt5";
        static char* argv[] = {name, nullptr};
        auto* app = new QApplication(argc, argv);

        qunsetenv("QT_QPA_PLATFORM");

        return app;
    }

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

    // One field in a root, painted once so frame counting starts from a clean
    // tree. Everything the IME tests assert runs through the real ViewRoot.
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

        // Routes one polled event and settles the frame it asked for.
        bool handle(cx::Event const& event) {
            const bool handled = root.handle(event);

            if (handled) {
                STD_INSIST(root.paint(list));
            }

            return handled;
        }
    };
}

STD_TEST_SUITE(HostQt5) {
    STD_TEST(WidgetReportsAvailabilityAndSize) {
        STD_INSIST(testApplication() != nullptr);
        STD_INSIST(cx::Qt5Embed::hasQt5());

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());
        STD_INSIST(embed.surface().available());
        STD_INSIST(embed.surface().widget() != nullptr);

        embed.surface().resize(cx::Size{64.0f, 48.0f});

        STD_INSIST(embed.size().w == 64.0f && embed.size().h == 48.0f);
        STD_INSIST(embed.surface().size().w == 64.0f && embed.surface().size().h == 48.0f);
        STD_INSIST(embed.dpiScale() == 1.0f);
        STD_INSIST(embed.surface().canvas().width == 64);
        STD_INSIST(embed.surface().canvas().height == 48);
        STD_INSIST(embed.surface().canvas().stride == 64 * 4);
        STD_INSIST(!embed.surface().focused());
    }

    STD_TEST(QtEventsAreTranslatedIntoTheHostQueue) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        QWidget* widget = surface.widget();

        STD_INSIST(widget != nullptr);

        surface.resize(cx::Size{64.0f, 48.0f});

        QMouseEvent move(QEvent::MouseMove, QPointF(10.0, 12.0), QPointF(10.0, 12.0), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &move);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseMove);
        STD_INSIST(event.pos.x == 10.0f && event.pos.y == 12.0f);
        STD_INSIST(event.button == cx::MouseButton::None);

        QMouseEvent press(QEvent::MouseButtonPress, QPointF(3.0, 4.0), QPointF(3.0, 4.0), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(widget, &press);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseDown);
        STD_INSIST(event.pos.x == 3.0f && event.pos.y == 4.0f);
        STD_INSIST(event.button == cx::MouseButton::Left);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Ctrl));

        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(3.0, 4.0), QPointF(3.0, 4.0), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &release);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseUp);
        STD_INSIST(event.button == cx::MouseButton::Right);

        QWheelEvent wheel(QPointF(8.0, 9.0), QPointF(8.0, 9.0), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(widget, &wheel);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::Wheel);
        STD_INSIST(event.wheel.x == 0.0f && event.wheel.y == 1.0f);

        // Shift+Ctrl+A: key, modifiers and the UTF-8 text of the event.
        QKeyEvent keyDown(QEvent::KeyPress, Qt::Key_A, Qt::ShiftModifier | Qt::ControlModifier, QStringLiteral("a"));
        QApplication::sendEvent(widget, &keyDown);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Shift));
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Ctrl));
        STD_INSIST(event.text == StringView(u8"a"));

        QKeyEvent keyUp(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier);
        QApplication::sendEvent(widget, &keyUp);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyUp);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(event.text.empty());

        QFocusEvent focusIn(QEvent::FocusIn);
        QApplication::sendEvent(widget, &focusIn);
        STD_INSIST(surface.focused());

        QFocusEvent focusOut(QEvent::FocusOut);
        QApplication::sendEvent(widget, &focusOut);
        STD_INSIST(!surface.focused());

        // The scripted sequence is drained: no phantom events.
        STD_INSIST(!embed.poll(event));
    }

    STD_TEST(DamageLimitedPresentOnlyTouchesDamagedPixels) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        STD_INSIST(surface.canvas().width == 64);

        // A real scene: the root fill covers the whole frame.
        ClickView root;
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&root);
        root.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));
        STD_INSIST(list.size() > 0u);

        Frame frame;
        frame.init(64, 48);
        cx::rasterize(list, frame.canvas);

        cx::Damage first = viewRoot.damage();
        STD_INSIST(!first.empty());

        cx::Damage taken{};
        viewRoot.takeDamage(taken);
        STD_INSIST(!taken.empty());

        embed.present(frame.canvas, taken);
        STD_INSIST(embed.surface().updates() == 1u);
        STD_INSIST(embed.embedHost().presentedFrames() == 1u);

        // Damage-limited present copied exactly the damaged pixels, and the
        // canvas keeps Canvas' byte order: R, G, B, A with no premultiply.
        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                const u8* pixel = surface.canvas().row(y) + x * 4;

                STD_INSIST(pixel[0] == 0u);
                STD_INSIST(pixel[1] == 200u);
                STD_INSIST(pixel[2] == 0u);
                STD_INSIST(pixel[3] == 255u);
            }
        }

        // A second present of a small rect only touches that rect: the frame is
        // repainted blue everywhere but the damage says 16,16 8x8.
        std::memset(frame.pixels.mutData(), 0, static_cast<size_t>(64) * 48u * 4u);

        for (i32 y = 0; y < 48; ++y) {
            for (i32 x = 0; x < 64; ++x) {
                u8* pixel = frame.canvas.row(y) + x * 4;

                pixel[2] = 255u;
                pixel[3] = 255u;
            }
        }

        cx::Damage small{};
        small.add(cx::Rect{16.0f, 16.0f, 8.0f, 8.0f});
        embed.present(frame.canvas, small);

        STD_INSIST(embed.embedHost().presentedFrames() == 2u);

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

    STD_TEST(PaintPassRendersTheCanvasAndIdleDoesNot) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});
        surface.show();
        surface.pump();

        STD_INSIST(surface.dpiScale() == 1.0f);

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

        const u64 updatesBefore = surface.updates();
        embed.present(frame.canvas);
        STD_INSIST(surface.updates() == updatesBefore + 1u);

        const u64 paintsBefore = surface.paints();
        surface.pump();
        STD_INSIST(surface.paints() > paintsBefore);

        QWidget* widget = surface.widget();
        STD_INSIST(widget != nullptr);

        // QWidget::grab() paints through the surface's QImage: the pixel proves
        // that Format_RGBA8888 matches Canvas and that present was a copy.
        const QImage rendered = widget->grab().toImage();
        const qreal ratio = rendered.devicePixelRatio();
        const QColor center = rendered.pixelColor(static_cast<int>(32.0 * ratio), static_cast<int>(24.0 * ratio));

        STD_INSIST(center.green() == 200);
        STD_INSIST(center.red() == 0);
        STD_INSIST(center.blue() == 0);
        STD_INSIST(center.alpha() == 255);

        // Idle: no event, no damage, no paint request, no frame.
        const u64 paintsIdle = surface.paints();
        const u64 updatesIdle = surface.updates();
        const u64 framesIdle = embed.embedHost().presentedFrames();

        surface.pump();
        surface.pump();

        STD_INSIST(surface.paints() == paintsIdle);
        STD_INSIST(surface.updates() == updatesIdle);
        STD_INSIST(embed.embedHost().presentedFrames() == framesIdle);
    }

    STD_TEST(EventsDriveARealViewTreeAndResizeUpdatesTheHost) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        ClickView root;
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&root);
        root.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));

        cx::Damage taken{};
        viewRoot.takeDamage(taken);

        QMouseEvent press(QEvent::MouseButtonPress, QPointF(20.0, 24.0), QPointF(20.0, 24.0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface.widget(), &press);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseDown);

        STD_INSIST(viewRoot.handle(event));
        STD_INSIST(root.clicks == 1u);
        STD_INSIST(!viewRoot.damage().empty());

        // Resize is reported by the host and reallocates the canvas.
        surface.resize(cx::Size{128.0f, 96.0f});

        STD_INSIST(embed.size().w == 128.0f && embed.size().h == 96.0f);
        STD_INSIST(surface.canvas().width == 128 && surface.canvas().height == 96);
        STD_INSIST(surface.canvas().stride == 128 * 4);

        // A frame that fits the new canvas presents without clipping.
        Frame frame;
        frame.init(128, 96);
        embed.present(frame.canvas);
        STD_INSIST(embed.embedHost().presentedPixels() == 128u * 96u);

        viewRoot.setRoot(nullptr);
    }

    // The wheel sign and step used to be pinned only by a unit test of
    // wheelNotches(). A real QWheelEvent through the widget, the queue and
    // ViewRoot proves the whole chain: one notch down is one wheelScrollStep of
    // content offset, up returns to the top.
    STD_TEST(RealWheelEventScrollsTheNearestScrollableByOneNotch) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        cx::Scroll scroll;

        scroll.useContext(testRoot().context());
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&scroll);
        scroll.setContentHeight(400.0f);
        scroll.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});
        STD_INSIST(scroll.scrollable());
        STD_INSIST(scroll.scrollOffset().y == 0.0f);

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));

        QWidget* widget = surface.widget();
        STD_INSIST(widget != nullptr);

        const QPointF pos(32.0, 24.0);

        // angleDelta -120 = one notch toward the user = scroll down.
        QWheelEvent down(pos, pos, QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(widget, &down);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::Wheel);
        STD_INSIST(event.wheel.x == 0.0f && event.wheel.y == -1.0f);
        STD_INSIST(viewRoot.handle(event));
        STD_INSIST(scroll.scrollOffset().y == cx::wheelScrollStep);

        // The other sign scrolls back to the top (one notch up).
        QWheelEvent up(pos, pos, QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(widget, &up);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.wheel.y == 1.0f);
        STD_INSIST(viewRoot.handle(event));
        STD_INSIST(scroll.scrollOffset().y == 0.0f);

        // Real hardware often reports pixel and angle deltas together;
        // angleDelta is the source and the step stays one notch.
        QWheelEvent both(pos, pos, QPoint(0, -40), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(widget, &both);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.wheel.y == -1.0f);
        STD_INSIST(viewRoot.handle(event));
        STD_INSIST(scroll.scrollOffset().y == cx::wheelScrollStep);

        STD_INSIST(!embed.poll(event));
        viewRoot.setRoot(nullptr);
    }

    // A mouse event is not just translated, it drives hit testing, hover and
    // focus in a real tree — the adapter fields read from QMouseEvent (position,
    // button, modifiers) are exercised by the toolkit's own constructor.
    STD_TEST(RealMouseEventsHoverAndFocusTheField) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 120.0f, 32.0f});

        QWidget* widget = surface.widget();
        STD_INSIST(widget != nullptr);
        STD_INSIST(scene.root.hovered() == nullptr);

        QMouseEvent move(QEvent::MouseMove, QPointF(10.0, 10.0), QPointF(10.0, 10.0), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &move);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseMove);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.root.hovered() == &scene.field);
        STD_INSIST(scene.root.cursor() == cx::Cursor::Text);

        const u64 frames = scene.root.frame().frames();

        QMouseEvent press(QEvent::MouseButtonPress, QPointF(10.0, 10.0), QPointF(10.0, 10.0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &press);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::MouseDown);
        STD_INSIST(event.button == cx::MouseButton::Left);
        STD_INSIST(event.pos.x == 10.0f && event.pos.y == 10.0f);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.focused());
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }

    // Key field reads (key code, modifiers, UTF-8 text) through the toolkit
    // constructor and into String's editing path, with the one-frame invariant.
    STD_TEST(RealKeyEventsTypeIntoTheFocusedField) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());

        auto& surface = embed.surface();
        surface.resize(cx::Size{64.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 120.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        QWidget* widget = surface.widget();
        STD_INSIST(widget != nullptr);

        u64 frames = scene.root.frame().frames();

        // Shift+A types an uppercase letter: the Key and Mods fields, not
        // QKeyEvent::text, are what String edits from.
        QKeyEvent shiftA(QEvent::KeyPress, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A"));
        QApplication::sendEvent(widget, &shiftA);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::A);
        STD_INSIST(cx::hasMod(event.mods, cx::Mods::Shift));
        STD_INSIST(event.text == StringView(u8"A"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.Value() == StringView(u8"A"));
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);
        STD_INSIST(!scene.root.paint(scene.list));

        frames = scene.root.frame().frames();

        QKeyEvent backspace(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        QApplication::sendEvent(widget, &backspace);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::KeyDown);
        STD_INSIST(event.key == cx::Key::Backspace);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.Value().empty());
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }
}

// The IME bridge. Every assertion goes through a real QInputMethodEvent sent to
// the widget with QApplication::sendEvent (its constructor is public), the
// adapter's queue and a real ViewRoot with a focused String.
STD_TEST_SUITE(EmbedIme) {
    STD_TEST(Qt5PreeditReachesTheFieldAndCommitInsertsInOneFrame) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());
        embed.surface().resize(cx::Size{200.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        QWidget* widget = embed.surface().widget();
        STD_INSIST(widget != nullptr);

        // The first preview starts a composition: the field shows the preview and
        // the value is untouched.
        QInputMethodEvent start(QStringLiteral("k"), {});
        QApplication::sendEvent(widget, &start);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"k"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composing());
        STD_INSIST(scene.field.composition() == StringView(u8"k"));
        STD_INSIST(scene.field.Value().empty());

        QInputMethodEvent update(QStringLiteral("か"), {});
        QApplication::sendEvent(widget, &update);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.text == StringView(u8"か"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composition() == StringView(u8"か"));
        STD_INSIST(scene.field.Value().empty());

        // Settle the preview's frames, then count what the commit costs.
        const u64 frames = scene.root.frame().frames();

        QInputMethodEvent commit(QString(), {});
        commit.setCommitString(QStringLiteral("か"));
        QApplication::sendEvent(widget, &commit);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(event.text == StringView(u8"か"));
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value() == StringView(u8"か"));

        // Exactly one frame for the commit, and a second paint is a no-op frame.
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);
        STD_INSIST(!scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }

    // QInputMethodEvent carries the preedit cursor in a Cursor attribute whose
    // start is a QString index. The bridge converts it to the byte offset the
    // queue and String use, so the composition caret sits where the IME says
    // rather than at the preview end.
    STD_TEST(Qt5PreeditCursorPlacesTheCompositionCaret) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());
        embed.surface().resize(cx::Size{200.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{10.0f, 20.0f, 180.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        QWidget* widget = embed.surface().widget();
        STD_INSIST(widget != nullptr);

        // "かき" with the cursor after the first character: QChar index 1 is
        // three UTF-8 bytes.
        QInputMethodEvent start(QStringLiteral("かき"), {QInputMethodEvent::Attribute(QInputMethodEvent::Cursor, 1, 0)});
        QApplication::sendEvent(widget, &start);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(event.text == StringView(u8"かき"));
        STD_INSIST(event.textCaret == 3);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composing());
        STD_INSIST(scene.field.compositionCaret() == 3);

        const cx::Rect middle = scene.field.caretRect();
        STD_INSIST(middle.w == 1.0f);
        STD_INSIST(scene.root.paint(scene.list));

        // The cursor at the end of the preedit is QChar index 2 = six bytes.
        QInputMethodEvent end(QStringLiteral("かき"), {QInputMethodEvent::Attribute(QInputMethodEvent::Cursor, 2, 0)});
        QApplication::sendEvent(widget, &end);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.textCaret == 6);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.compositionCaret() == 6);
        STD_INSIST(scene.field.caretRect().x > middle.x);

        // No Cursor attribute: the adapter reports no cursor and the field falls
        // back to the preview end, never to a stale offset.
        QInputMethodEvent plain(QStringLiteral("かき"), {});
        QApplication::sendEvent(widget, &plain);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionUpdate);
        STD_INSIST(event.textCaret == cx::noTextCaret);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.compositionCaret() == 6);

        // The commit still inserts the whole preview, and costs one frame.
        const u64 frames = scene.root.frame().frames();

        QInputMethodEvent commit(QString(), {});
        commit.setCommitString(QStringLiteral("かき"));
        QApplication::sendEvent(widget, &commit);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCommit);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value() == StringView(u8"かき"));
        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);

        STD_INSIST(!embed.poll(event));
    }

    STD_TEST(Qt5EmptyPreeditCancelsAndLeavesTheValue) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());
        embed.surface().resize(cx::Size{200.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        STD_INSIST(scene.field.focus());
        STD_INSIST(scene.root.paint(scene.list));

        QWidget* widget = embed.surface().widget();
        STD_INSIST(widget != nullptr);

        QInputMethodEvent start(QStringLiteral("xy"), {});
        QApplication::sendEvent(widget, &start);

        cx::Event event{};
        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionStart);
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(scene.field.composition() == StringView(u8"xy"));

        const u64 frames = scene.root.frame().frames();

        // An empty preedit with no commit string is how Qt reports a cancelled
        // composition.
        QInputMethodEvent cancel(QString(), {});
        QApplication::sendEvent(widget, &cancel);

        STD_INSIST(embed.poll(event));
        STD_INSIST(event.type == cx::EventType::CompositionCancel);
        STD_INSIST(event.text.empty());
        STD_INSIST(scene.root.handle(event));
        STD_INSIST(!scene.field.composing());
        STD_INSIST(scene.field.Value().empty());

        STD_INSIST(scene.root.paint(scene.list));
        STD_INSIST(scene.root.frame().frames() == frames + 1u);
        STD_INSIST(!scene.root.paint(scene.list));

        // A second empty preedit is not an event at all.
        QInputMethodEvent quiet(QString(), {});
        QApplication::sendEvent(widget, &quiet);
        STD_INSIST(!embed.poll(event));
    }

    STD_TEST(Qt5InputMethodQueryAnswersFromThePublishedCaret) {
        STD_INSIST(testApplication() != nullptr);

        cx::Qt5Embed embed;
        STD_INSIST(embed.available());
        embed.surface().resize(cx::Size{200.0f, 48.0f});

        FieldScene scene;
        scene.init(cx::Rect{10.0f, 20.0f, 180.0f, 32.0f});

        // An unfocused field publishes no caret.
        STD_INSIST(scene.field.caretRect().w == 0.0f);

        scene.field.setValue(StringView(u8"ab"));
        STD_INSIST(scene.field.focus());

        const cx::Rect caret = scene.field.caretRect();
        STD_INSIST(caret.w == 1.0f && caret.h > 0.0f);
        STD_INSIST(caret.x >= 10.0f && caret.x <= 190.0f);
        STD_INSIST(caret.y >= 20.0f && caret.y + caret.h <= 52.0f);

        embed.surface().setImeState(cx::ImeState{caret, scene.field.Value(), scene.field.caret()});

        QWidget* widget = embed.surface().widget();
        STD_INSIST(widget != nullptr);

        const QRectF queried = widget->inputMethodQuery(Qt::ImCursorRectangle).toRectF();
        STD_INSIST(queried.x() == caret.x && queried.y() == caret.y);
        STD_INSIST(queried.width() == caret.w && queried.height() == caret.h);

        STD_INSIST(widget->inputMethodQuery(Qt::ImSurroundingText).toString() == QStringLiteral("ab"));
        STD_INSIST(widget->inputMethodQuery(Qt::ImCursorPosition).toInt() == 2);
        STD_INSIST(widget->inputMethodQuery(Qt::ImAnchorPosition).toInt() == 2);
        STD_INSIST(widget->inputMethodQuery(Qt::ImEnabled).toBool());

        // A UTF-8 byte caret becomes a QString index: an astral code point is two
        // UTF-16 units, and the surrounding text round-trips through QString.
        embed.surface().setImeState(cx::ImeState{cx::Rect{}, StringView(u8"a😀"), 5u});
        STD_INSIST(widget->inputMethodQuery(Qt::ImSurroundingText).toString() == QStringLiteral("a😀"));
        STD_INSIST(widget->inputMethodQuery(Qt::ImCursorPosition).toInt() == 3);

        // The caret moves with the value: Right then Left return the rectangle.
        scene.field.setValue(StringView(u8"abc"));
        const cx::Rect end = scene.field.caretRect();

        cx::Event left{};
        left.type = cx::EventType::KeyDown;
        left.key = cx::Key::Left;
        STD_INSIST(scene.field.onKeyDown(left));
        const cx::Rect before = scene.field.caretRect();
        STD_INSIST(before.x < end.x);

        cx::Event right{};
        right.type = cx::EventType::KeyDown;
        right.key = cx::Key::Right;
        STD_INSIST(scene.field.onKeyDown(right));
        STD_INSIST(scene.field.caretRect().x == end.x);
    }
}
#endif
