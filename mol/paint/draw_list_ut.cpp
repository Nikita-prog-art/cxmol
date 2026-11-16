#include <mol/paint/draw_list.h>

#include <std/str/builder.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    void recordSequence(cx::DrawList& list) {
        list.rect(cx::Rect{0, 0, 100, 50}, cx::rgb(255, 0, 0));
        list.clip(cx::Rect{10, 10, 80, 30});
        list.round(cx::Rect{12, 12, 76, 26}, 6.5f, cx::rgba(0, 0, 255, 128));
        list.unclip();
        list.text(cx::Point{4, 8}, u8"hi", cx::rgb(0, 0, 0));
        list.image(cx::Rect{20, 20, 32, 32}, cx::ImageHandle{7});
    }
}

STD_TEST_SUITE(PaintDrawList) {
    STD_TEST(EmptyDumpHasHeaderOnly) {
        cx::DrawList list;
        StringBuilder out;

        list.toText(out);

        STD_INSIST(list.empty());
        STD_INSIST(list.size() == 0);
        STD_INSIST(StringView(out) == StringView(u8"drawlist 0\n"));
    }

    STD_TEST(DumpOfCommandSequenceIsByteIdentical) {
        cx::DrawList first;
        cx::DrawList second;

        recordSequence(first);
        recordSequence(second);

        StringBuilder firstDump;
        StringBuilder secondDump;

        first.toText(firstDump);
        second.toText(secondDump);

        STD_INSIST(first.size() == 6);
        STD_INSIST(StringView(firstDump) == StringView(secondDump));
        STD_INSIST(
            StringView(firstDump) == StringView(u8"drawlist 6\n"
                                                u8"rect 0.00 0.00 100.00 50.00 rgba(255,0,0,255)\n"
                                                u8"clip 10.00 10.00 80.00 30.00\n"
                                                u8"round 12.00 12.00 76.00 26.00 6.50 rgba(0,0,255,128)\n"
                                                u8"unclip\n"
                                                u8"text 4.00 8.00 rgba(0,0,0,255) \"hi\"\n"
                                                u8"image 20.00 20.00 32.00 32.00 id=7\n")
        );
    }

    STD_TEST(ClearResetsCommandsAndClipStack) {
        cx::DrawList list;

        recordSequence(list);
        list.clip(cx::Rect{1, 2, 3, 4});
        list.clear();

        StringBuilder out;

        list.toText(out);

        STD_INSIST(list.size() == 0);
        STD_INSIST(StringView(out) == StringView(u8"drawlist 0\n"));

        // The clip stack was cleared too: a new command is unclipped.
        list.rect(cx::Rect{0, 0, 1, 1}, cx::rgb(0, 0, 0));
        STD_INSIST(!list.commands()[0].clipped);
    }

    STD_TEST(ClearKeepsCommandCapacity) {
        cx::DrawList list;

        recordSequence(list);
        const size_t capacity = list.capacity();

        STD_INSIST(capacity >= list.size());
        STD_INSIST(capacity >= 6u);

        list.clear();
        STD_INSIST(list.empty());
        STD_INSIST(list.capacity() == capacity);

        // Repainting the same sequence fits the existing storage.
        recordSequence(list);
        STD_INSIST(list.capacity() == capacity);
    }

    STD_TEST(FloatsUseFixedTwoDecimals) {
        cx::DrawList list;

        list.rect(cx::Rect{-1.5f, 2.25f, 0.125f, -0.0f}, cx::rgb(1, 2, 3));

        StringBuilder out;

        list.toText(out);

        STD_INSIST(StringView(out) == StringView(u8"drawlist 1\nrect -1.50 2.25 0.13 0.00 rgba(1,2,3,255)\n"));
    }

    STD_TEST(NonFiniteFloatsAreSpelledOut) {
        cx::DrawList list;

        list.rect(cx::Rect{__builtin_nanf(""), __builtin_inff(), -__builtin_inff(), 1.0f}, cx::rgb(0, 0, 0));

        StringBuilder out;

        list.toText(out);

        STD_INSIST(StringView(out) == StringView(u8"drawlist 1\nrect nan inf -inf 1.00 rgba(0,0,0,255)\n"));
    }

    STD_TEST(NestedClipDumpAndDanglingUnclip) {
        cx::DrawList list;

        list.clip(cx::Rect{0, 0, 10, 10});
        list.clip(cx::Rect{5, 5, 10, 10});
        list.unclip();
        list.unclip();
        list.unclip();

        StringBuilder out;

        list.toText(out);

        STD_INSIST(list.size() == 4);
        STD_INSIST(
            StringView(out) == StringView(u8"drawlist 4\n"
                                          u8"clip 0.00 0.00 10.00 10.00\n"
                                          u8"clip 5.00 5.00 10.00 10.00\n"
                                          u8"unclip\n"
                                          u8"unclip\n")
        );
    }

    STD_TEST(TextIsNonOwningAndEscaped) {
        u8 raw[] = {u8'a', u8'"', u8'\\', u8'\n', u8'\t', static_cast<u8>(0x01)};
        cx::DrawList list;

        list.text(cx::Point{0, 0}, StringView(raw, sizeof(raw)), cx::rgb(0, 0, 0));

        StringBuilder before;
        list.toText(before);

        const StringView first(before);

        STD_INSIST(first.startsWith(u8"drawlist 1\ntext 0.00 0.00 rgba(0,0,0,255) "));
        STD_INSIST(first.search(u8R"("a\"\\\n\t\x01")") != nullptr);

        // The list stored a view, not a copy: the next dump reads the live
        // caller bytes.
        raw[0] = u8'z';

        StringBuilder after;
        list.toText(after);

        STD_INSIST(StringView(after) != first);
        STD_INSIST(StringView(after).search(u8R"("z\"\\\n\t\x01")") != nullptr);
    }

    STD_TEST(CommandsCarryEffectiveClip) {
        cx::DrawList list;

        list.clip(cx::Rect{0, 0, 10, 10});
        list.clip(cx::Rect{4, 4, 10, 10});
        list.rect(cx::Rect{0, 0, 100, 100}, cx::rgb(1, 2, 3));
        list.unclip();
        list.round(cx::Rect{0, 0, 100, 100}, 2.0f, cx::rgb(1, 2, 3));
        list.unclip();
        list.rect(cx::Rect{0, 0, 100, 100}, cx::rgb(1, 2, 3));

        STD_INSIST(list.size() == 7);

        const auto& commands = list.commands();
        const cx::DrawCommand& inner = commands[2];

        STD_INSIST(inner.kind == cx::DrawCommandKind::Rect);
        STD_INSIST(inner.clipped);
        STD_INSIST(inner.clip.x == 4.0f);
        STD_INSIST(inner.clip.y == 4.0f);
        STD_INSIST(inner.clip.w == 6.0f);
        STD_INSIST(inner.clip.h == 6.0f);

        STD_INSIST(commands[4].clipped);
        STD_INSIST(commands[4].clip.x == 0.0f);
        STD_INSIST(commands[4].clip.w == 10.0f);

        STD_INSIST(!commands[6].clipped);
    }
}
