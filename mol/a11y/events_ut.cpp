#include <mol/a11y/events.h>

#include <mol/a11y/snapshot.h>
#include <mol/bricks/bricks.h>
#include <mol/view/view.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    // Index of the only event of `kind`, or a11yNoNode.
    u32 onlyEvent(cx::A11yEventList const& events, cx::A11yEventKind kind) {
        u32 found = cx::a11yNoNode;

        for (u32 i = 0; i < events.count; ++i) {
            if (events.items[i].kind == kind) {
                STD_INSIST(found == cx::a11yNoNode);
                found = i;
            }
        }

        return found;
    }

    u32 indexOf(cx::A11ySnapshot const& snapshot, cx::A11yRole role, stl::StringView name) {
        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            if (snapshot.nodes[i].role == role && snapshot.nameOf(i) == name) {
                return i;
            }
        }

        return cx::a11yNoNode;
    }
}

STD_TEST_SUITE(A11yEvents) {
    STD_TEST(UnchangedTreeEmitsNothing) {
        cx::Page page;
        cx::Button button;
        button.setLabel(u8"Add");
        page.addChild(&button);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, before);
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        STD_INSIST(events.count == 0u);
        STD_INSIST(!events.truncated);
    }

    STD_TEST(FocusMovesEmitLossThenGain) {
        cx::Page page;
        cx::String field;
        cx::Button button;
        field.setHint(u8"input");
        button.setLabel(u8"Add");
        page.addChild(&field);
        page.addChild(&button);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot idle;
        cx::buildA11ySnapshot(page, idle);

        STD_INSIST(field.focus());

        cx::A11ySnapshot focused;
        cx::buildA11ySnapshot(page, focused);

        cx::A11yEventList gained;
        cx::diffA11ySnapshots(idle, focused, gained);

        STD_INSIST(gained.count == 1u);
        STD_INSIST(gained.items[0].kind == cx::A11yEventKind::FocusGained);
        STD_INSIST(gained.items[0].node == indexOf(focused, cx::A11yRole::TextField, u8"input"));

        STD_INSIST(button.focus());

        cx::A11ySnapshot moved;
        cx::buildA11ySnapshot(page, moved);

        cx::A11yEventList transition;
        cx::diffA11ySnapshots(focused, moved, transition);

        STD_INSIST(transition.count == 2u);
        STD_INSIST(transition.items[0].kind == cx::A11yEventKind::FocusLost);
        STD_INSIST(transition.items[0].node == indexOf(moved, cx::A11yRole::TextField, u8"input"));
        STD_INSIST(transition.items[1].kind == cx::A11yEventKind::FocusGained);
        STD_INSIST(transition.items[1].node == indexOf(moved, cx::A11yRole::Button, u8"Add"));

        root.setRoot(nullptr);
    }

    STD_TEST(NameValueAndTextEditsAreSeparateChannels) {
        cx::Page page;
        cx::Label label;
        cx::String field;
        label.setText(u8"one");
        field.setHint(u8"hint");
        field.setValue(u8"buy milk");
        page.addChild(&label);
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        label.setText(u8"two");
        field.setValue(u8"buy milk!");

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        // label first (pre-order), then the entry's value and its text insert.
        STD_INSIST(events.count == 3u);
        STD_INSIST(events.items[0].kind == cx::A11yEventKind::NameChanged);
        STD_INSIST(events.items[0].node == indexOf(after, cx::A11yRole::Text, u8"two"));
        STD_INSIST(events.items[1].kind == cx::A11yEventKind::ValueChanged);
        STD_INSIST(events.items[1].node == indexOf(after, cx::A11yRole::TextField, u8"hint"));
        STD_INSIST(events.items[2].kind == cx::A11yEventKind::TextInserted);
        STD_INSIST(events.items[2].node == events.items[1].node);
        STD_INSIST(events.items[2].offset == 8u);
        STD_INSIST(events.items[2].length == 1u);
        STD_INSIST(events.items[2].child == indexOf(before, cx::A11yRole::TextField, u8"hint"));
        STD_INSIST(after.valueOf(events.items[2].node) == u8"buy milk!");
    }

    STD_TEST(ShrinkingTextEmitsADeletion) {
        cx::Page page;
        cx::String field;
        field.setValue(u8"buy milk");
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);
        field.setValue(u8"buy");
        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        const u32 deleted = onlyEvent(events, cx::A11yEventKind::TextDeleted);
        STD_INSIST(deleted != cx::a11yNoNode);
        STD_INSIST(events.items[deleted].offset == 3u);
        STD_INSIST(events.items[deleted].length == 5u);
        STD_INSIST(before.valueOf(events.items[deleted].child) == u8"buy milk");
    }

    STD_TEST(EnabledStateHasItsOwnEvents) {
        cx::Page page;
        cx::Button button;
        button.setLabel(u8"Add");
        page.addChild(&button);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot enabled;
        cx::buildA11ySnapshot(page, enabled);

        button.setDisabled(true);
        cx::A11ySnapshot disabled;
        cx::buildA11ySnapshot(page, disabled);

        cx::A11yEventList off;
        cx::diffA11ySnapshots(enabled, disabled, off);

        STD_INSIST(off.count == 1u);
        STD_INSIST(off.items[0].kind == cx::A11yEventKind::DisabledChanged);
        STD_INSIST(!disabled.nodes[off.items[0].node].enabled);

        cx::A11yEventList on;
        cx::diffA11ySnapshots(disabled, enabled, on);

        STD_INSIST(on.count == 1u);
        STD_INSIST(on.items[0].kind == cx::A11yEventKind::EnabledChanged);
    }

    STD_TEST(ChildAddAndRemoveReportTheParentAndSlot) {
        cx::Page page;
        cx::Label first;
        cx::Label second;
        first.setText(u8"first");
        second.setText(u8"second");
        page.addChild(&first);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        page.addChild(&second);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot added;
        cx::buildA11ySnapshot(page, added);
        STD_INSIST(added.nodeCount == 3u);

        cx::A11yEventList add;
        cx::diffA11ySnapshots(before, added, add);

        STD_INSIST(add.count == 1u);
        STD_INSIST(add.items[0].kind == cx::A11yEventKind::ChildAdded);
        STD_INSIST(add.items[0].node == 0u);
        STD_INSIST(add.items[0].offset == 1u);
        STD_INSIST(add.items[0].child == indexOf(added, cx::A11yRole::Text, u8"second"));

        page.removeChild(&second);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot removed;
        cx::buildA11ySnapshot(page, removed);

        cx::A11yEventList remove;
        cx::diffA11ySnapshots(added, removed, remove);

        STD_INSIST(remove.count == 1u);
        STD_INSIST(remove.items[0].kind == cx::A11yEventKind::ChildRemoved);
        STD_INSIST(remove.items[0].node == 0u);
        STD_INSIST(remove.items[0].offset == 1u);
    }

    STD_TEST(OverflowIsFlaggedNotSilent) {
        static cx::Page page;
        static cx::Label labels[cx::a11yMaxEvents + 16u];

        for (u32 i = 0; i < cx::a11yMaxEvents + 16u; ++i) {
            labels[i].setText(u8"row");
            page.addChild(&labels[i]);
        }

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        for (u32 i = 0; i < cx::a11yMaxEvents + 16u; ++i) {
            labels[i].setText(u8"changed");
        }

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        STD_INSIST(events.count == cx::a11yMaxEvents);
        STD_INSIST(events.truncated);
    }
}
