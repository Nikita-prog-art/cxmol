// B6: paragraph alignment for the bricks. Start/End depend on the paragraph
// direction, so an RTL label starts at the right inner edge and an LTR one at
// the left; Center is direction independent. These tests paint the real draw
// list and assert the text origin.
//
// The first two tests are red without B6: Label/Page used to ignore direction
// entirely. The End/Start tests pin the property itself.

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/page.h>
#include <mol/bricks/theme.h>

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    constexpr cx::f32 boxWidth = 200.0f;
    constexpr cx::f32 boxHeight = 100.0f;
    constexpr cx::f32 stubAdvance = cx::stubTextMetrics.advance;

    bool near(cx::f32 a, cx::f32 b) {
        const cx::f32 diff = a > b ? a - b : b - a;

        return diff <= 0.01f;
    }

    const cx::DrawCommand* textCommand(cx::DrawList const& list, cx::StringView text) {
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Text && command.text == text) {
                return &command;
            }
        }

        return nullptr;
    }

    // Paints the list into an RGBA frame filled with `background` and counts the
    // pixels that differ from it inside [fromX, toX). The stub backend inks one
    // solid 8 x (ascent + descent) box per code point, so this is a stable
    // pixel-level view of where the run landed.
    u32 inkInColumns(cx::DrawList const& list, i32 width, i32 height, i32 fromX, i32 toX, cx::Color background, u8* pixels, cx::Canvas& canvas) {
        canvas = cx::Canvas{width, height, width * 4, pixels};

        for (i32 y = 0; y < height; ++y) {
            u8* row = canvas.row(y);

            for (i32 x = 0; x < width; ++x) {
                row[x * 4 + 0] = background.r;
                row[x * 4 + 1] = background.g;
                row[x * 4 + 2] = background.b;
                row[x * 4 + 3] = 255;
            }
        }

        cx::rasterize(list, canvas, &cx::bricksTextBackend());

        u32 ink = 0;

        for (i32 y = 0; y < height; ++y) {
            const u8* row = canvas.row(y);

            for (i32 x = fromX; x < toX; ++x) {
                if (row[x * 4 + 0] != background.r || row[x * 4 + 1] != background.g || row[x * 4 + 2] != background.b) {
                    ++ink;
                }
            }
        }

        return ink;
    }
}

STD_TEST_SUITE(BricksBidiAlign) {
    STD_TEST(LabelStartsAtTheRightForRtlAndTheLeftForLtr) {
        cx::setBricksTextBackend(nullptr);

        {
            cx::Label label;
            cx::ViewRoot root;
            cx::DrawList list;

            label.setText(u8"\u05E9\u05DC\u05D5\u05DD");
            root.setRoot(&label);
            label.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, label.Text());
            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, boxWidth - 4.0f * stubAdvance));

            root.setRoot(nullptr);
        }

        {
            cx::Label label;
            cx::ViewRoot root;
            cx::DrawList list;

            label.setText(u8"abc");
            root.setRoot(&label);
            label.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, u8"abc");
            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, 0.0f));

            root.setRoot(nullptr);
        }
    }

    STD_TEST(PageTitleStartsAtTheRightForRtl) {
        cx::setBricksTextBackend(nullptr);

        cx::Page page;
        cx::ViewRoot root;
        cx::DrawList list;

        page.setPadding(0.0f);
        page.setTitle(u8"\u05E9\u05DC\u05D5\u05DD");
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* title = textCommand(list, page.Title());
        STD_INSIST(title != nullptr);
        STD_INSIST(near(title->point.x, boxWidth - 4.0f * stubAdvance));

        root.setRoot(nullptr);
    }

    STD_TEST(LabelEndAndCenterPlaceTheRunInsideTheBox) {
        cx::setBricksTextBackend(nullptr);

        {
            cx::Label label;
            cx::ViewRoot root;
            cx::DrawList list;

            label.setText(u8"abc");
            label.setAlign(cx::TextAlign::End);
            root.setRoot(&label);
            label.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, u8"abc");
            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, boxWidth - 3.0f * stubAdvance));

            root.setRoot(nullptr);
        }

        {
            // End on an RTL paragraph is the left edge: the property is
            // paragraph-relative, not a fixed left/right.
            cx::Label label;
            cx::ViewRoot root;
            cx::DrawList list;

            label.setText(u8"\u05E9\u05DC\u05D5\u05DD");
            label.setAlign(cx::TextAlign::End);
            root.setRoot(&label);
            label.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, label.Text());
            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, 0.0f));

            root.setRoot(nullptr);
        }

        {
            cx::Label label;
            cx::ViewRoot root;
            cx::DrawList list;

            label.setText(u8"abc");
            label.setAlign(cx::TextAlign::Center);
            root.setRoot(&label);
            label.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, u8"abc");
            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, (boxWidth - 3.0f * stubAdvance) * 0.5f));

            root.setRoot(nullptr);
        }
    }

    STD_TEST(PageTitleEndInLtrMovesItRightAndEndInRtlMovesItLeft) {
        cx::setBricksTextBackend(nullptr);

        {
            cx::Page page;
            cx::ViewRoot root;
            cx::DrawList list;

            page.setPadding(0.0f);
            page.setTitle(u8"abc");
            page.setAlign(cx::TextAlign::End);
            root.setRoot(&page);
            page.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* title = textCommand(list, u8"abc");
            STD_INSIST(title != nullptr);
            STD_INSIST(near(title->point.x, boxWidth - 3.0f * stubAdvance));

            root.setRoot(nullptr);
        }

        {
            cx::Page page;
            cx::ViewRoot root;
            cx::DrawList list;

            page.setPadding(0.0f);
            page.setTitle(u8"\u05E9\u05DC\u05D5\u05DD");
            page.setAlign(cx::TextAlign::End);
            root.setRoot(&page);
            page.arrange(cx::Rect{0.0f, 0.0f, boxWidth, boxHeight});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* title = textCommand(list, page.Title());
            STD_INSIST(title != nullptr);
            STD_INSIST(near(title->point.x, 0.0f));

            root.setRoot(nullptr);
        }
    }

    STD_TEST(ButtonAlignsItsLabelInsideTheInnerBox) {
        cx::setBricksTextBackend(nullptr);

        auto paintAt = [](cx::TextAlign align) {
            cx::Button button;
            cx::ViewRoot root;
            cx::DrawList list;

            button.setLabel(u8"ok");
            button.setAlign(align);
            root.setRoot(&button);
            button.arrange(cx::Rect{0.0f, 0.0f, 120.0f, 40.0f});
            list.clear();
            STD_INSIST(root.paint(list));

            const cx::DrawCommand* text = textCommand(list, u8"ok");

            STD_INSIST(text != nullptr);

            const cx::f32 x = text->point.x;

            root.setRoot(nullptr);
            return x;
        };

        // Center is the default and the pre-B6 look; Start/End are the new
        // paragraph-relative property applied inside the button's inner box.
        STD_INSIST(near(paintAt(cx::TextAlign::Center), (120.0f - 2.0f * stubAdvance) * 0.5f));
        STD_INSIST(near(paintAt(cx::TextAlign::Start), 0.0f));
        STD_INSIST(near(paintAt(cx::TextAlign::End), 120.0f - 2.0f * stubAdvance));
    }

    STD_TEST(RtlLabelInkLandsRightAndEndMovesItLeft) {
        cx::setBricksTextBackend(nullptr);

        constexpr i32 width = 200;
        constexpr i32 height = 24;
        const cx::Color background = cx::bricksTheme().pageBackground;
        u8 pixels[width * height * 4];
        cx::Canvas canvas{};

        cx::Label label;
        cx::ViewRoot root;
        cx::DrawList list;

        label.setText(u8"\u05E9\u05DC\u05D5\u05DD");
        root.setRoot(&label);
        label.arrange(cx::Rect{0.0f, 0.0f, static_cast<cx::f32>(width), static_cast<cx::f32>(height)});

        list.clear();
        STD_INSIST(root.paint(list));

        const u32 leftInk = inkInColumns(list, width, height, 0, width / 2, background, pixels, canvas);
        const u32 rightInk = inkInColumns(list, width, height, width / 2, width, background, pixels, canvas);

        STD_INSIST(leftInk == 0);
        STD_INSIST(rightInk > 0);

        // End on the same RTL text is the left edge; the pixels follow the
        // property, so the two halves swap.
        label.setAlign(cx::TextAlign::End);
        list.clear();
        STD_INSIST(root.paint(list));

        const u32 endLeft = inkInColumns(list, width, height, 0, width / 2, background, pixels, canvas);
        const u32 endRight = inkInColumns(list, width, height, width / 2, width, background, pixels, canvas);

        STD_INSIST(endLeft > 0);
        STD_INSIST(endRight == 0);

        // And Center splits the ink across both halves.
        label.setAlign(cx::TextAlign::Center);
        list.clear();
        STD_INSIST(root.paint(list));

        const u32 centerLeft = inkInColumns(list, width, height, 0, width / 2, background, pixels, canvas);
        const u32 centerRight = inkInColumns(list, width, height, width / 2, width, background, pixels, canvas);

        STD_INSIST(centerLeft > 0 && centerRight > 0);

        root.setRoot(nullptr);
    }
}
