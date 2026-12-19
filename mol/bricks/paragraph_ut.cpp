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

    STD_TEST(SelectsAcrossSoftWrapAndPaintsHighlight) {
        makeParagraph();
        gParagraph->setText(StringView(u8"aaaa bbbb cccc"));
        arrange(40.0f, 100.0f);

        const u32 length = gParagraph->selectableLength();

        STD_INSIST(length == 14u);
        STD_INSIST(gParagraph->textOffsetAt(cx::Point{0.0f, 0.0f}) == 0u);
        STD_INSIST(gParagraph->textOffsetAt(cx::Point{80.0f, 50.0f}) == length);

        gParagraph->setSelection(0u, length);
        STD_INSIST(gParagraph->hasSelection());
        STD_INSIST(gParagraph->selectionStart() == 0u);
        STD_INSIST(gParagraph->selectionEnd() == length);

        stl::Buffer copied;

        gParagraph->appendSelectedText(copied);
        STD_INSIST(StringView(copied) == StringView(u8"aaaa bbbb cccc"));

        cx::DrawList list;

        gParagraph->paint(list);

        bool highlight = false;

        for (size_t i = 0; i < list.size(); ++i) {
            if (list.commands()[i].kind == cx::DrawCommandKind::Rect) {
                highlight = true;
            }
        }

        STD_INSIST(highlight);

        gParagraph->setText(StringView(u8"changed"));
        STD_INSIST(!gParagraph->hasSelection());
        dropParagraph();
    }

    STD_TEST(SelectionSurvivesWidthOnlyRelayout) {
        makeParagraph();
        gParagraph->setText(StringView(u8"aaaa bbbb cccc"));
        arrange(40.0f, 100.0f);

        const u32 length = gParagraph->selectableLength();

        gParagraph->setSelection(0u, length);
        STD_INSIST(gParagraph->hasSelection());

        // Measuring at another width (as a parent does to choose a bubble size)
        // and arranging back must not drop the logical selection.
        STD_INSIST(gParagraph->measure(cx::Constraints{120.0f, 100.0f}).h == 16.0f);
        arrange(40.0f, 100.0f);
        STD_INSIST(gParagraph->hasSelection());

        stl::Buffer copied;

        gParagraph->appendSelectedText(copied);
        STD_INSIST(StringView(copied) == StringView(u8"aaaa bbbb cccc"));

        // A real text edit still drops the selection.
        gParagraph->setText(StringView(u8"changed"));
        STD_INSIST(!gParagraph->hasSelection());
        dropParagraph();
    }

    STD_TEST(ForcedSplitOfALongWordCopiesWithoutSpaces) {
        makeParagraph();
        gParagraph->setText(StringView(u8"abcdefghij"));
        arrange(32.0f, 100.0f);

        const u32 length = gParagraph->selectableLength();

        STD_INSIST(length == 10u);

        gParagraph->setSelection(0u, length);

        stl::Buffer copied;
        gParagraph->appendSelectedText(copied);
        STD_INSIST(StringView(copied) == StringView(u8"abcdefghij"));
        dropParagraph();
    }

    STD_TEST(WordRangeAtSelectsWordOrSinglePunctuation) {
        makeParagraph();
        gParagraph->setText(StringView(u8"alpha beta_gamma, x"));
        arrange(400.0f, 100.0f);

        u32 start = 0;
        u32 end = 0;

        gParagraph->wordRangeAt(cx::Point{52.0f, 5.0f}, start, end);
        STD_INSIST(start == 6u && end == 16u);

        gParagraph->setSelection(start, end);

        stl::Buffer word;
        gParagraph->appendSelectedText(word);
        STD_INSIST(StringView(word) == StringView(u8"beta_gamma"));

        gParagraph->wordRangeAt(cx::Point{132.0f, 5.0f}, start, end);
        STD_INSIST(start == 16u && end == 17u);
        dropParagraph();
    }

    STD_TEST(ParagraphRangeAtSelectsWrappedParagraph) {
        makeParagraph();
        gParagraph->setText(StringView(u8"one two three four five six\nseven eight"));
        arrange(160.0f, 100.0f);

        u32 start = 0;
        u32 end = 0;

        // The first source paragraph wraps over several visual lines.
        gParagraph->paragraphRangeAt(cx::Point{4.0f, 5.0f}, start, end);
        STD_INSIST(start == 0u && end == 27u);

        gParagraph->paragraphRangeAt(cx::Point{4.0f, 37.0f}, start, end);
        STD_INSIST(start == 28u && end == 39u);

        gParagraph->setSelection(start, end);

        stl::Buffer paragraph;
        gParagraph->appendSelectedText(paragraph);
        STD_INSIST(StringView(paragraph) == StringView(u8"seven eight"));
        dropParagraph();
    }
}
