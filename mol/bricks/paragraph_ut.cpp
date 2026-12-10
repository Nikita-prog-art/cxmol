#include <mol/bricks/paragraph.h>

#include <mol/bricks/theme.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>
#include <std/str/view.h>

using namespace stl;

namespace {
    // Every test installs the deterministic stub: the paragraph's geometry must
    // not depend on SDL_ttf or on whichever backend a previous suite left.
    cx::ViewRoot* gRoot = nullptr;
    cx::Paragraph* gParagraph = nullptr;

    void makeParagraph() {
        cx::setBricksTextBackend(nullptr);

        gRoot = new cx::ViewRoot();
        gParagraph = gRoot->make<cx::Paragraph>();
        gRoot->setRoot(gParagraph);
    }

    void arrange(cx::f32 width, cx::f32 height) {
        gParagraph->arrange(cx::Rect{0.0f, 0.0f, width, height});
    }

    void dropParagraph() {
        delete gRoot;

        gRoot = nullptr;
        gParagraph = nullptr;
    }
}

STD_TEST_SUITE(Paragraph) {
    STD_TEST(MeasuresOneLine) {
        makeParagraph();
        gParagraph->setText(StringView(u8"hello"));
        arrange(400.0f, 100.0f);

        const cx::Size size = gParagraph->measure(cx::Constraints{400.0f, 100.0f});

        STD_INSIST(size.w == 40.0f);
        STD_INSIST(size.h == 16.0f);
        dropParagraph();
    }

    STD_TEST(MeasuresWrappedLines) {
        makeParagraph();
        gParagraph->setText(StringView(u8"abcdefghij"));
        arrange(32.0f, 100.0f);

        const cx::Size size = gParagraph->measure(cx::Constraints{32.0f, 100.0f});

        STD_INSIST(size.w == 32.0f);
        STD_INSIST(size.h == 48.0f);
        dropParagraph();
    }

    STD_TEST(CountsExplicitNewlines) {
        makeParagraph();
        gParagraph->setText(StringView(u8"a\nb\nc"));
        arrange(400.0f, 100.0f);

        STD_INSIST(gParagraph->measure(cx::Constraints{400.0f, 100.0f}).h == 48.0f);
        STD_INSIST(gParagraph->heightAt(400.0f) == 48.0f);
        dropParagraph();
    }

    STD_TEST(InvalidatesOnTextChange) {
        makeParagraph();
        gParagraph->setText(StringView(u8"one"));
        arrange(400.0f, 100.0f);

        STD_INSIST(gParagraph->measure(cx::Constraints{400.0f, 100.0f}).h == 16.0f);

        gParagraph->setText(StringView(u8"one\ntwo\nthree"));

        STD_INSIST(gParagraph->measure(cx::Constraints{400.0f, 100.0f}).h == 48.0f);
        dropParagraph();
    }

    STD_TEST(PaintsEveryLine) {
        makeParagraph();
        gParagraph->setText(StringView(u8"one\ntwo"));
        arrange(400.0f, 100.0f);

        cx::DrawList list;
        gParagraph->paint(list);

        // One clip/unclip pair plus one text command per non-empty line.
        STD_INSIST(list.size() == 4);
        dropParagraph();
    }

    STD_TEST(TruncatedMeasureKeepsFullHeight) {
        makeParagraph();
        gParagraph->setText(StringView(u8"aaaa bbbb cccc dddd"));
        arrange(40.0f, 100.0f);

        // Four words of four characters each wrap to four lines at 8 px/char.
        STD_INSIST(gParagraph->measure(cx::Constraints{40.0f, 100.0f}).h == 64.0f);
        dropParagraph();
    }
}
