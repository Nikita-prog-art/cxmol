#include <mol/bricks/text_area.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>
#include <std/str/view.h>

using namespace stl;

namespace {
    cx::ViewRoot* gRoot = nullptr;
    cx::TextArea* gArea = nullptr;
    int gSubmits = 0;

    void onSubmit(void*) {
        ++gSubmits;
    }

    void makeArea() {
        cx::setBricksTextBackend(nullptr);

        gSubmits = 0;
        gRoot = new cx::ViewRoot();
        gArea = gRoot->make<cx::TextArea>();
        gArea->setSubmit(cx::Action{&onSubmit, nullptr});
        gRoot->setRoot(gArea);
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 120.0f});
    }

    void dropArea() {
        delete gRoot;

        gRoot = nullptr;
        gArea = nullptr;
    }

    void press(cx::Key key, cx::Mods mods = cx::Mods::None) {
        cx::Event event;

        event.type = cx::EventType::KeyDown;
        event.key = key;
        event.mods = mods;
        gArea->onKeyDown(event);
    }

    void type(stl::StringView text) {
        for (u8 ch : text) {
            if (ch >= u8'a' && ch <= u8'z') {
                press(static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(ch - u8'a')));
            } else if (ch == u8' ') {
                press(cx::Key::Space);
            } else if (ch == u8'\n') {
                press(cx::Key::Enter, cx::Mods::Shift);
            }
        }
    }
}

STD_TEST_SUITE(TextArea) {
    STD_TEST(StoresValueAndCaret) {
        makeArea();
        gArea->setValue(StringView(u8"hello"));

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"hello"));
        STD_INSIST(gArea->caret() == 5);
        STD_INSIST(!gArea->hasSelection());
        dropArea();
    }

    STD_TEST(TypesPrintableKeys) {
        makeArea();
        type(StringView(u8"abc"));

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"abc"));
        STD_INSIST(gArea->caret() == 3);
        dropArea();
    }

    STD_TEST(EnterSubmitsShiftEnterBreaksLine) {
        makeArea();
        type(StringView(u8"one"));

        press(cx::Key::Enter);
        STD_INSIST(gSubmits == 1);
        STD_INSIST(StringView(gArea->Value()) == StringView(u8"one"));

        press(cx::Key::Enter, cx::Mods::Shift);
        type(StringView(u8"two"));

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"one\ntwo"));
        STD_INSIST(gSubmits == 1);
        dropArea();
    }

    STD_TEST(BackspaceJoinsLines) {
        makeArea();
        gArea->setValue(StringView(u8"ab\ncd"));

        // Caret starts at the end; two deletes remove "cd", the third joins.
        press(cx::Key::Backspace);
        press(cx::Key::Backspace);
        STD_INSIST(StringView(gArea->Value()) == StringView(u8"ab\n"));
        press(cx::Key::Backspace);
        STD_INSIST(StringView(gArea->Value()) == StringView(u8"ab"));
        dropArea();
    }

    STD_TEST(MovesByLineAcrossExplicitLines) {
        makeArea();
        gArea->setValue(StringView(u8"ab\ncd\nef"));

        // Lines are [0,2) [3,5) [6,8); the caret starts at the end of line 3.
        press(cx::Key::Up);
        STD_INSIST(gArea->caret() == 5);

        press(cx::Key::Up);
        STD_INSIST(gArea->caret() == 2);

        press(cx::Key::Down);
        STD_INSIST(gArea->caret() == 5);

        press(cx::Key::Down);
        STD_INSIST(gArea->caret() == 8);
        dropArea();
    }

    STD_TEST(MovesByLineAcrossWrap) {
        makeArea();
        // 32 px of text width inside the field's horizontal inset: four 8 px
        // characters per visual line.
        gArea->arrange(cx::Rect{0.0f, 0.0f, 32.0f + 2.0f * cx::bricksTheme().insetX, 120.0f});
        gArea->setValue(StringView(u8"abcdefgh"));

        press(cx::Key::Up);
        STD_INSIST(gArea->caret() == 4);

        // The caret is at the column target on the first line already, so a
        // second Up keeps it there instead of wrapping around.
        press(cx::Key::Up);
        STD_INSIST(gArea->caret() == 4);

        press(cx::Key::Down);
        STD_INSIST(gArea->caret() == 8);
        dropArea();
    }

    STD_TEST(HomeAndEndFollowVisualLine) {
        makeArea();
        // 32 px of text width inside the field's horizontal inset.
        gArea->arrange(cx::Rect{0.0f, 0.0f, 32.0f + 2.0f * cx::bricksTheme().insetX, 120.0f});
        gArea->setValue(StringView(u8"abcdefgh"));

        press(cx::Key::Home);
        STD_INSIST(gArea->caret() == 4);

        press(cx::Key::End);
        STD_INSIST(gArea->caret() == 8);
        dropArea();
    }

    STD_TEST(ShiftExtendsSelection) {
        makeArea();
        gArea->setValue(StringView(u8"abc"));

        press(cx::Key::Left, cx::Mods::Shift);
        press(cx::Key::Left, cx::Mods::Shift);

        STD_INSIST(gArea->hasSelection());
        STD_INSIST(gArea->selectionBegin() == 1);
        STD_INSIST(gArea->selectionEnd() == 3);
        STD_INSIST(StringView(gArea->selection()) == StringView(u8"bc"));

        press(cx::Key::Backspace);
        STD_INSIST(StringView(gArea->Value()) == StringView(u8"a"));
        dropArea();
    }

    STD_TEST(PasteInsertsClipboardText) {
        makeArea();
        gArea->setValue(StringView(u8"start "));

        cx::clipboard().set(StringView(u8"pasted"));
        gArea->paste();

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"start pasted"));
        dropArea();
    }

    STD_TEST(SelectAllAndCopy) {
        makeArea();
        gArea->setValue(StringView(u8"copy me"));

        press(cx::Key::A, cx::Mods::Ctrl);
        STD_INSIST(gArea->hasSelection());
        STD_INSIST(gArea->selectionBegin() == 0);
        STD_INSIST(gArea->selectionEnd() == 7);

        press(cx::Key::C, cx::Mods::Ctrl);
        STD_INSIST(StringView(cx::clipboard().text()) == StringView(u8"copy me"));
        dropArea();
    }

    STD_TEST(RowsSetMinHeight) {
        makeArea();
        gArea->setRows(3);
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 120.0f});

        const cx::Size size = gArea->measure(cx::Constraints{400.0f, 200.0f});

        // Three 16 px lines plus the theme's vertical inset on both sides.
        STD_INSIST(size.h == 3.0f * 16.0f + 2.0f * cx::bricksTheme().insetY);
        dropArea();
    }

    STD_TEST(CapacityTruncatesWithoutSplittingUtf8) {
        makeArea();

        // 4096 bytes of ASCII fit exactly; one more is rejected.
        u8 big[4200];

        for (u32 i = 0; i < sizeof(big); ++i) {
            big[i] = u8'x';
        }

        gArea->setValue(StringView(big, sizeof(big)));
        STD_INSIST(gArea->Value().length() == cx::TextArea::valueCapacity);

        // A two-byte code point straddling the capacity edge is dropped whole:
        // 4095 'x' then U+043F fills the 4096-byte buffer at a cluster boundary,
        // and the next code point does not fit.
        u8 mixed[4097];

        for (u32 i = 0; i < 4095; ++i) {
            mixed[i] = u8'x';
        }
        mixed[4095] = 0xD0;
        mixed[4096] = 0xBF;

        gArea->setValue(StringView(mixed, sizeof(mixed)));
        STD_INSIST(gArea->Value().length() == 4095);
        dropArea();
    }

    STD_TEST(CompositionCommitTypesText) {
        makeArea();

        cx::Event event;

        event.type = cx::EventType::CompositionCommit;
        event.text = StringView(u8"\xD0\xBF\xD1\x80\xD0\xB8");
        gArea->onEvent(event);

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"\xD0\xBF\xD1\x80\xD0\xB8"));
        dropArea();
    }

    STD_TEST(DisabledIgnoresKeys) {
        makeArea();
        gArea->setValue(StringView(u8"locked"));
        gArea->setDisabled(true);

        type(StringView(u8"x"));

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"locked"));
        dropArea();
    }

    STD_TEST(SuperChordsAreNotTyped) {
        makeArea();
        gArea->setValue(StringView(u8"abc"));

        cx::Event event{};
        event.type = cx::EventType::KeyDown;
        event.key = cx::Key::Space;
        event.mods = cx::Mods::Super;
        event.text = StringView(u8" ");
        STD_INSIST(!gArea->onKeyDown(event));

        event.key = cx::Key::LeftBracket;
        event.text = StringView(u8"[");
        STD_INSIST(!gArea->onKeyDown(event));

        STD_INSIST(StringView(gArea->Value()) == StringView(u8"abc"));
        dropArea();
    }

    STD_TEST(CaretFollowsTrailingSpaces) {
        makeArea();
        gArea->setFlat(true);
        gArea->setValue(StringView(u8"abc      "));
        gArea->focus();
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 120.0f});

        cx::DrawList list;
        gRoot->invalidate();
        STD_INSIST(gRoot->paint(list));

        const cx::Rect box = gArea->windowBounds();
        const cx::Rect caret = gArea->caretRect();

        // The stub backend advances 8 px per ASCII code point; the caret must
        // sit after all six trailing spaces, not immediately after "abc".
        STD_INSIST(caret.x == box.x + cx::bricksTheme().insetX + 9.0f * 8.0f);
        dropArea();
    }

    STD_TEST(FlatFieldStillPaintsTheCaret) {
        makeArea();
        gArea->setFlat(true);
        gArea->setValue(StringView(u8"hello"));
        gArea->focus();

        cx::DrawList list;

        gRoot->invalidate();
        STD_INSIST(gRoot->paint(list));

        bool caret = false;
        bool text = false;

        for (size_t i = 0; i < list.size(); ++i) {
            const cx::DrawCommand& command = list.commands()[i];

            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f && command.rect.h > 4.0f) {
                caret = true;
            }
            if (command.kind == cx::DrawCommandKind::Text && command.text == StringView(u8"hello")) {
                text = true;
            }
        }

        STD_INSIST(text);
        STD_INSIST(caret);
        dropArea();
    }

    STD_TEST(MouseDragSelectsRange) {
        makeArea();
        gArea->setValue(StringView(u8"hello world"));
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 120.0f});

        const cx::Theme& theme = cx::bricksTheme();
        const cx::Rect box = gArea->windowBounds();
        const cx::f32 x0 = box.x + theme.insetX;
        const cx::f32 y0 = box.y + theme.insetY + 5.0f;

        auto mouse = [&](cx::EventType type, cx::MouseButton button,
                         cx::Point point) {
            cx::Event event;

            event.type = type;
            event.button = button;
            event.pos = point;
            return gRoot->handle(event);
        };

        STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                         cx::Point{x0 + 2.0f, y0}));
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         cx::Point{x0 + 5.0f * 8.0f + 2.0f, y0}));
        STD_INSIST(mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
                         cx::Point{x0 + 5.0f * 8.0f + 2.0f, y0}));

        STD_INSIST(StringView(gArea->selection()) == StringView(u8"hello"));
        STD_INSIST(!gArea->selectionDragging());
        dropArea();
    }

    STD_TEST(DoubleAndTripleClickSelectWordAndParagraph) {
        makeArea();
        gArea->setValue(StringView(u8"alpha beta\ngamma delta"));
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 120.0f});

        const cx::Theme& theme = cx::bricksTheme();
        const cx::Rect box = gArea->windowBounds();
        const cx::f32 x0 = box.x + theme.insetX;
        const cx::f32 y0 = box.y + theme.insetY + 5.0f;

        auto mouse = [&](cx::EventType type, cx::MouseButton button,
                         cx::Point point) {
            cx::Event event;

            event.type = type;
            event.button = button;
            event.pos = point;
            return gRoot->handle(event);
        };

        // Double-click beta, hold, drag left.
        const cx::Point beta{x0 + 6.0f * 8.0f + 8.0f, y0};
        mouse(cx::EventType::MouseDown, cx::MouseButton::Left, beta);
        mouse(cx::EventType::MouseUp, cx::MouseButton::Left, beta);
        mouse(cx::EventType::MouseDown, cx::MouseButton::Left, beta);
        STD_INSIST(StringView(gArea->selection()) == StringView(u8"beta"));
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         cx::Point{x0 + 2.0f, y0}));
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"alpha beta"));
        // Moving back inside the base word must not cut the word itself.
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         beta));
        STD_INSIST(StringView(gArea->selection()) == StringView(u8"beta"));
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         cx::Point{x0 + 2.0f, y0}));
        mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
              cx::Point{x0 + 2.0f, y0});
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"alpha beta"));

        // Triple-click the second paragraph, hold, drag to the first line.
        const cx::Point second{x0 + 10.0f * 8.0f + 4.0f, y0 + 16.0f};
        mouse(cx::EventType::MouseDown, cx::MouseButton::Left, second);
        mouse(cx::EventType::MouseUp, cx::MouseButton::Left, second);
        mouse(cx::EventType::MouseDown, cx::MouseButton::Left, second);
        mouse(cx::EventType::MouseUp, cx::MouseButton::Left, second);
        mouse(cx::EventType::MouseDown, cx::MouseButton::Left, second);
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"gamma delta"));
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         cx::Point{x0 + 2.0f, y0}));
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"alpha beta\ngamma delta"));
        // Moving back inside the base paragraph keeps the whole paragraph.
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         second));
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"gamma delta"));
        STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                         cx::Point{x0 + 2.0f, y0}));
        mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
              cx::Point{x0 + 2.0f, y0});
        STD_INSIST(StringView(gArea->selection()) ==
                   StringView(u8"alpha beta\ngamma delta"));
        dropArea();
    }

    STD_TEST(WheelScrollsFieldWithoutSnappingBackToCaret) {
        makeArea();
        gArea->setRows(1);
        gArea->setValue(StringView(
            u8"line 1\nline 2\nline 3\nline 4\nline 5\nline 6\nline 7"
            u8"\nline 8\nline 9\nline 10"));
        gArea->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 80.0f});
        gArea->focus();

        for (u32 i = 0; i < 15; ++i) {
            press(cx::Key::Up);
        }
        press(cx::Key::Home);

        cx::DrawList list;

        gRoot->invalidate();
        STD_INSIST(gRoot->paint(list));

        const cx::Rect before = gArea->caretRect();

        cx::Event wheel;

        wheel.type = cx::EventType::Wheel;
        wheel.pos = cx::Point{50.0f, 30.0f};
        wheel.wheel = cx::Point{0.0f, -1.0f};
        STD_INSIST(gRoot->handle(wheel));

        list.clear();
        gRoot->invalidate();
        STD_INSIST(gRoot->paint(list));

        const cx::Rect after = gArea->caretRect();

        STD_INSIST(after.y == before.y - cx::wheelScrollStep);

        // Scrolling back up returns to the top, still without moving the caret.
        wheel.wheel = cx::Point{0.0f, 1.0f};
        STD_INSIST(gRoot->handle(wheel));

        list.clear();
        gRoot->invalidate();
        STD_INSIST(gRoot->paint(list));

        const cx::Rect back = gArea->caretRect();

        STD_INSIST(back.y == before.y);
        STD_INSIST(gArea->caret() == 0);
        dropArea();
    }
}
