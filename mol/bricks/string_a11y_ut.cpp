// B18: the accessible text seam on String. A provider thread never touches the
// field: it queues character offsets and the app thread applies them here,
// clamped to the value and to editing-cluster boundaries. Every test asserts a
// value/selection that a screen reader could observe afterwards, plus the
// no-split-cluster invariant.

#include <mol/a11y/snapshot.h>
#include <mol/bricks/page.h>
#include <mol/bricks/string.h>
#include <mol/bricks/string.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    // "e" + U+0301 COMBINING ACUTE ACCENT + "x": one editing cluster, three
    // bytes for the first two code points.
    const u8 eAcuteX[] = {'e', 0xCC, 0x81, 'x'};

    // Structural UTF-8 validity: the same rule the text backends use.
    bool validUtf8(cx::StringView text) {
        size_t index = 0;

        while (index < text.length()) {
            const u8 lead = text[index];
            size_t extra = 0;

            if (lead < 0x80u) {
                ++index;
                continue;
            }
            if ((lead & 0xE0u) == 0xC0u) {
                extra = 1;
            } else if ((lead & 0xF0u) == 0xE0u) {
                extra = 2;
            } else if ((lead & 0xF8u) == 0xF0u) {
                extra = 3;
            } else {
                return false;
            }

            for (size_t i = 1; i <= extra; ++i) {
                if (index + i >= text.length() || (text[index + i] & 0xC0u) != 0x80u) {
                    return false;
                }
            }

            index += extra + 1u;
        }

        return true;
    }
}

STD_TEST_SUITE(BricksStringA11y) {
    STD_TEST(InsertAtAByteOffsetLandsInTheMiddleAndMovesTheCaret) {
        cx::ViewRoot root;
        cx::String field;
        field.useContext(testRoot().context());
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"buy milk");
        STD_INSIST(field.focus());
        list.clear();
        root.paint(list);

        // AT-SPI's InsertText(4, "cold ", 5): the adapter converts character 4
        // to byte 4, the field inserts there and puts the caret after it.
        STD_INSIST(field.a11yInsertText(4u, u8"cold "));
        STD_INSIST(field.Value() == u8"buy cold milk");
        STD_INSIST(field.caret() == 9u);
        STD_INSIST(field.a11yCaretOffset() == 9u);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(root.frameNeeded());

        // One edit, one paint: the next frame is clean again.
        list.clear();
        root.paint(list);
        STD_INSIST(!root.frameNeeded());

        root.setRoot(nullptr);
    }

    STD_TEST(InsertClampsInsideAClusterToItsStart) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(cx::StringView(eAcuteX, sizeof(eAcuteX)));

        // Byte 1 is between the base "e" and its combining mark, not a cluster
        // boundary: the insert goes before the whole cluster.
        STD_INSIST(field.a11yInsertText(1u, u8"Z"));

        static const u8 want[] = {'Z', 'e', 0xCC, 0x81, 'x'};
        STD_INSIST(field.Value() == cx::StringView(want, sizeof(want)));
        STD_INSIST(field.caret() == 1u);
    }

    STD_TEST(InsertClampsPastTheEndAndToTheValue) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"ab");

        STD_INSIST(field.a11yInsertText(999u, u8"!"));
        STD_INSIST(field.Value() == u8"ab!");

        // An offset at the start is a real position too.
        STD_INSIST(field.a11yInsertText(0u, u8">"));
        STD_INSIST(field.Value() == u8">ab!");
        STD_INSIST(field.caret() == 1u);
    }

    STD_TEST(DeleteExpandsToWholeClustersAndClampsPastTheEnd) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(cx::StringView(eAcuteX, sizeof(eAcuteX)));

        // [0, 1) covers only the base "e" of the first cluster: the whole
        // cluster goes, never a dangling combining mark.
        STD_INSIST(field.a11yDeleteText(0u, 1u));
        STD_INSIST(field.Value() == u8"x");
        STD_INSIST(field.caret() == 0u);

        field.setValue(u8"buy milk");
        STD_INSIST(field.a11yDeleteText(4u, 999u));
        STD_INSIST(field.Value() == u8"buy ");
        STD_INSIST(field.caret() == 4u);
        STD_INSIST(field.anchor() == 4u);
    }

    STD_TEST(DeleteRejectsAnEmptyOrInvertedRange) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"abc");

        STD_INSIST(!field.a11yDeleteText(1u, 1u));
        STD_INSIST(!field.a11yDeleteText(2u, 1u));
        STD_INSIST(field.Value() == u8"abc");
    }

    STD_TEST(SetCaretClampsToAClusterAndCollapsesTheSelection) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(cx::StringView(eAcuteX, sizeof(eAcuteX)));
        field.selectAll();
        STD_INSIST(field.hasSelection());

        // A caret offset inside the cluster lands on its start and the
        // selection collapses (the anchor moves with the caret).
        STD_INSIST(field.a11ySetCaretOffset(1u));
        STD_INSIST(field.caret() == 0u);
        STD_INSIST(field.anchor() == 0u);
        STD_INSIST(!field.hasSelection());

        STD_INSIST(field.a11ySetCaretOffset(999u));
        STD_INSIST(field.caret() == 4u);
        STD_INSIST(field.a11yCaretOffset() == 4u);
    }

    STD_TEST(SetSelectionReportsTheLogicalBoundsAndClampsBothEdges) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"buy milk");

        STD_INSIST(field.a11ySetSelection(8u, 4u));
        STD_INSIST(field.selectionBegin() == 4u);
        STD_INSIST(field.selectionEnd() == 8u);
        STD_INSIST(field.a11ySelectionStart() == 4u);
        STD_INSIST(field.a11ySelectionEnd() == 8u);
        STD_INSIST(field.selection() == u8"milk");

        // An empty selection is a caret and reports "no selection" to AT-SPI.
        STD_INSIST(field.a11ySetSelection(3u, 3u));
        STD_INSIST(!field.hasSelection());
        STD_INSIST(field.a11ySelectionStart() == cx::a11yNoOffset);
        STD_INSIST(field.a11ySelectionEnd() == cx::a11yNoOffset);
        STD_INSIST(field.caret() == 3u);

        // Out-of-range selection clamps to the value.
        STD_INSIST(field.a11ySetSelection(0u, 999u));
        STD_INSIST(field.selection() == u8"buy milk");
    }

    STD_TEST(SetSelectionOnAClusterCoversWholeClusters) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(cx::StringView(eAcuteX, sizeof(eAcuteX)));

        // End inside the cluster: the selection includes the whole cluster.
        STD_INSIST(field.a11ySetSelection(0u, 1u));
        STD_INSIST(field.selectionBegin() == 0u);
        STD_INSIST(field.selectionEnd() == 3u);

        // Start inside the cluster: the selection starts at its boundary.
        STD_INSIST(field.a11ySetSelection(1u, 4u));
        STD_INSIST(field.selectionBegin() == 0u);
        STD_INSIST(field.selectionEnd() == 4u);
    }

    STD_TEST(InsertStopsAtCapacityWithoutSplittingACluster) {
        static const u8 hebrew[] = {0xD7, 0xA9, 0xD7, 0x9C, 0xD7, 0x95, 0xD7, 0x9D};

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(u8"x");
        field.a11ySetCaretOffset(1u);

        for (u32 i = 0; i < 12u; ++i) {
            field.a11yInsertText(field.caret(), cx::StringView(hebrew, sizeof(hebrew)));
        }

        STD_INSIST(field.Value().length() <= cx::String::valueCapacity);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.caret() <= field.Value().length());
    }

    STD_TEST(SnapshotCarriesTheCaretAndSelection) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        field.setHint(u8"hint");
        field.setValue(u8"buy milk");
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        const u32 index = 1u;
        STD_INSIST(snapshot.nodeCount == 2u);
        STD_INSIST(snapshot.nodes[index].role == cx::A11yRole::TextField);
        STD_INSIST(snapshot.nodes[index].caret == 8u);
        STD_INSIST(snapshot.nodes[index].selectionStart == cx::a11yNoOffset);
        STD_INSIST(snapshot.nodes[index].selectionEnd == cx::a11yNoOffset);

        field.a11ySetSelection(0u, 3u);

        cx::A11ySnapshot selected;
        cx::buildA11ySnapshot(page, selected);
        STD_INSIST(selected.nodes[index].caret == 3u);
        STD_INSIST(selected.nodes[index].selectionStart == 0u);
        STD_INSIST(selected.nodes[index].selectionEnd == 3u);
    }
}
