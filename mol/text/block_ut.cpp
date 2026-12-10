#include <mol/text/block.h>

#include <std/tst/ut.h>
#include <std/str/view.h>

using namespace stl;

namespace {
    // The deterministic stub: 8 px per character, 16 px line height, no locale.
    cx::StubTextBackend stub;
    const cx::TextStyle style{16.0f};
}

STD_TEST_SUITE(Block) {
    STD_TEST(SingleLine) {
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8"hello"), style, 1000.0f);

        STD_INSIST(layout.count == 1);
        STD_INSIST(layout.height == 16.0f);
        STD_INSIST(layout.width == 40.0f);
        STD_INSIST(!layout.truncated);
    }

    STD_TEST(EmptyTextIsOneLine) {
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8""), style, 100.0f);

        STD_INSIST(layout.count == 1);
        STD_INSIST(layout.height == 16.0f);
        STD_INSIST(layout.width == 0.0f);
    }

    STD_TEST(ExplicitNewlines) {
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8"a\nbb\n"), style, 1000.0f);

        // "a", "bb" and the empty line after the trailing newline.
        STD_INSIST(layout.count == 3);
        STD_INSIST(layout.height == 48.0f);
        STD_INSIST(layout.width == 16.0f);
    }

    STD_TEST(WrapsAtWidth) {
        // Ten characters is 80 px; a 32 px line holds four of them.
        cx::BlockLine lines[4];
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8"abcdefghij"), style, 32.0f, lines, 4);
        STD_INSIST(layout.count == 3);
        STD_INSIST(layout.stored == 3);
        STD_INSIST(layout.height == 48.0f);
        STD_INSIST(layout.width == 32.0f);
    }

    STD_TEST(WrapsWordsOnSpaces) {
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8"abcd efgh"), style, 40.0f);

        STD_INSIST(layout.count == 2);
    }

    STD_TEST(StoresSpans) {
        const StringView text(u8"one\ntwo");
        cx::BlockLine lines[4];
        const cx::BlockLayout layout = cx::layoutBlock(stub, text, style, 1000.0f, lines, 4);

        STD_INSIST(layout.stored == 2);
        STD_INSIST(lines[0].begin == 0 && lines[0].end == 3);
        STD_INSIST(lines[1].begin == 4 && lines[1].end == 7);
        STD_INSIST(lines[0].y == 0.0f);
        STD_INSIST(lines[1].y == 16.0f);
        STD_INSIST(lines[1].width == 24.0f);
    }

    STD_TEST(TruncatesStorageButCountsAll) {
        cx::BlockLine lines[1];
        const cx::BlockLayout layout = cx::layoutBlock(stub, StringView(u8"a\nb\nc"), style, 1000.0f, lines, 1);

        STD_INSIST(layout.count == 3);
        STD_INSIST(layout.stored == 1);
        STD_INSIST(layout.truncated);
        STD_INSIST(layout.height == 48.0f);
    }

    STD_TEST(LineAtOffset) {
        const StringView text(u8"ab\ncd");
        cx::BlockLine lines[4];
        const cx::BlockLayout layout = cx::layoutBlock(stub, text, style, 1000.0f, lines, 4);

        STD_INSIST(layout.stored == 2);
        STD_INSIST(cx::blockLineAt(lines, 2, 0) == 0);
        STD_INSIST(cx::blockLineAt(lines, 2, 2) == 0);
        STD_INSIST(cx::blockLineAt(lines, 2, 3) == 1);
        STD_INSIST(cx::blockLineAt(lines, 2, 5) == 1);
        // Out of range clamps to the last line.
        STD_INSIST(cx::blockLineAt(lines, 2, 99) == 1);
    }

    STD_TEST(OffsetAtX) {
        const StringView text(u8"abcd");
        cx::BlockLine lines[2];
        const cx::BlockLayout layout = cx::layoutBlock(stub, text, style, 1000.0f, lines, 2);

        STD_INSIST(layout.stored == 1);
        // 8 px per character: x=20 is nearest to the boundary before 'c' (16 px).
        STD_INSIST(cx::blockOffsetAtX(stub, text, style, lines[0], 20.0f) == 2);
        STD_INSIST(cx::blockOffsetAtX(stub, text, style, lines[0], 0.0f) == 0);
        STD_INSIST(cx::blockOffsetAtX(stub, text, style, lines[0], 1000.0f) == 4);
    }

    STD_TEST(BlockHeightMatchesLayout) {
        STD_INSIST(cx::blockHeight(stub, StringView(u8"a\nb\nc"), style, 1000.0f) == 48.0f);
        STD_INSIST(cx::blockHeight(stub, StringView(u8"abcdef"), style, 24.0f) == 32.0f);
    }
}
