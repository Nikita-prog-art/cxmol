#include <mol/a11y/events.h>

#include <mol/a11y/snapshot.h>
#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/page.h>
#include <mol/bricks/string.h>
#include <mol/view/view.h>

#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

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

    // ---- randomized property helpers -------------------------------------
    //
    // Same shape as mol/layout's property tests: bounded iteration counts,
    // fixed xorshift32 seeds, inline expectations, no stored images or
    // fixtures. Every expectation is derived from the two snapshots, so a
    // broken diff shows up as a count or a justification mismatch rather than
    // a golden blob.

    struct Rng {
        u32 state;

        explicit Rng(u32 seed)
            : state(seed) {
        }

        u32 next() noexcept {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;

            return state;
        }

        u32 below(u32 n) noexcept {
            return next() % n;
        }

        bool coin() noexcept {
            return (next() & 1u) != 0u;
        }
    };

    // Short ASCII words. ASCII keeps the event character offsets equal to byte
    // offsets, so the expectations stay exact; the UTF-8 boundary rules have
    // their own deterministic tests above.
    stl::StringView randomWord(Rng& rng, u8* bytes, u32 capacity) {
        const u32 length = rng.below(capacity);

        for (u32 i = 0; i < length; ++i) {
            bytes[i] = static_cast<u8>('a' + rng.below(5));
        }

        return stl::StringView(bytes, length);
    }

    struct ChildRef {
        cx::View* view = nullptr;
        u8 kind = 0u; // 0 label, 1 entry, 2 button
    };

    // A small live tree that can be rebuilt from a seed, snapshotted, mutated
    // and snapshotted again. The views stay the same objects across the
    // mutation, so the diff matches them by identity exactly like a real frame
    // would.
    struct RandomTree {
        stl::ObjPool::Ref pool = stl::ObjPool::fromMemory();
        cx::Page page;
        cx::ViewRoot root;
        cx::Label labels[8];
        cx::String fields[8];
        cx::Button buttons[8];
        cx::Label spareLabels[2];
        cx::Button spareButtons[2];
        ChildRef children[12];
        u32 childCount = 0;
        u32 usedLabels = 0;
        u32 usedFields = 0;
        u32 usedButtons = 0;
        u32 usedSpares = 0;

        RandomTree() noexcept {
            root.setRoot(&page);
        }

        ~RandomTree() {
            root.setRoot(nullptr);
        }
    };

    cx::View* addChild(RandomTree& tree, Rng& rng, u8 kind) {
        u8 bytes[8];
        cx::View* view = nullptr;

        if (kind == 0u) {
            cx::Label& label = tree.labels[tree.usedLabels++];
            label.setText(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            view = &label;
        } else if (kind == 1u) {
            cx::String& field = tree.fields[tree.usedFields++];
            field.setHint(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            field.setValue(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            view = &field;
        } else {
            cx::Button& button = tree.buttons[tree.usedButtons++];
            button.setLabel(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            button.setDisabled(rng.below(4) == 0u);
            view = &button;
        }

        tree.page.addChild(view);
        tree.children[tree.childCount++] = ChildRef{view, kind};

        return view;
    }

    // A child that exists only in the after snapshot: the diff must not emit a
    // per-node event for it, only ChildAdded on the parent.
    void addSpareChild(RandomTree& tree, Rng& rng) {
        if (tree.usedSpares >= 4u) {
            return;
        }

        u8 bytes[8];
        const u32 slot = tree.usedSpares++;
        cx::View* view = nullptr;
        u8 kind = 0u;

        if (slot < 2u) {
            cx::Label& label = tree.spareLabels[slot];
            label.setText(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            view = &label;
        } else {
            cx::Button& button = tree.spareButtons[slot - 2u];
            button.setLabel(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            view = &button;
            kind = 2u;
        }

        tree.page.addChild(view);
        tree.children[tree.childCount++] = ChildRef{view, kind};
    }

    void mutateTree(RandomTree& tree, Rng& rng) {
        u8 bytes[8];

        for (u32 i = 0; i < tree.childCount; ++i) {
            if (!rng.coin()) {
                continue;
            }

            ChildRef& child = tree.children[i];

            if (child.kind == 0u) {
                static_cast<cx::Label*>(child.view)->setText(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
            } else if (child.kind == 1u) {
                cx::String* field = static_cast<cx::String*>(child.view);

                if (rng.below(3) == 0u) {
                    field->setHint(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
                } else {
                    field->setValue(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
                }
            } else {
                cx::Button* button = static_cast<cx::Button*>(child.view);

                if (rng.below(3) == 0u) {
                    button->setDisabled(!button->Disabled());
                } else {
                    button->setLabel(tree.pool.mutPtr()->intern(randomWord(rng, bytes, static_cast<u32>(sizeof(bytes)))));
                }
            }
        }

        // Focus moves to a random focusable child, or is dropped.
        if (rng.below(3) == 0u) {
            for (u32 attempt = 0; attempt < 4u && tree.childCount > 0u; ++attempt) {
                ChildRef const& child = tree.children[rng.below(tree.childCount)];

                if (child.kind == 0u) {
                    continue;
                }

                if (!child.view->focused()) {
                    child.view->focus();
                }

                break;
            }
        } else if (rng.below(6) == 0u) {
            for (u32 i = 0; i < tree.childCount; ++i) {
                if (tree.children[i].view->focused()) {
                    tree.children[i].view->blur();
                }
            }
        }

        // Structure: one add or one remove per mutation round.
        if (rng.below(3) == 0u) {
            if (tree.childCount > 1u && rng.coin()) {
                const u32 slot = rng.below(tree.childCount);
                tree.page.removeChild(tree.children[slot].view);

                for (u32 i = slot + 1u; i < tree.childCount; ++i) {
                    tree.children[i - 1u] = tree.children[i];
                }

                --tree.childCount;
            } else {
                addSpareChild(tree, rng);
            }
        }
    }

    u32 indexOfViewIn(cx::A11ySnapshot const& snapshot, cx::View const* view) {
        if (view == nullptr) {
            return cx::a11yNoNode;
        }

        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            if (snapshot.nodes[i].view == view) {
                return i;
            }
        }

        return cx::a11yNoNode;
    }

    u32 focusedIn(cx::A11ySnapshot const& snapshot) {
        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            if (snapshot.nodes[i].focused) {
                return i;
            }
        }

        return cx::a11yNoNode;
    }

    u32 commonPrefix(stl::StringView a, stl::StringView b) {
        const u32 limit = static_cast<u32>(a.length() < b.length() ? a.length() : b.length());
        u32 prefix = 0;

        while (prefix < limit && a.data()[prefix] == b.data()[prefix]) {
            ++prefix;
        }

        return prefix;
    }

    u32 commonSuffix(stl::StringView a, stl::StringView b, u32 prefix) {
        const u32 roomA = static_cast<u32>(a.length()) - prefix;
        const u32 roomB = static_cast<u32>(b.length()) - prefix;
        const u32 limit = roomA < roomB ? roomA : roomB;
        u32 suffix = 0;

        while (suffix < limit && a.data()[a.length() - 1u - suffix] == b.data()[b.length() - 1u - suffix]) {
            ++suffix;
        }

        while (suffix > 0u && (b.data()[b.length() - suffix] & 0xC0u) == 0x80u) {
            --suffix;
        }

        return suffix;
    }

    // Character offset of a UTF-8 byte offset, the unit TextCaretMoved and
    // TextSelectionChanged report.
    u32 charOfByte(stl::StringView text, u32 byte) {
        const u32 limit = byte > text.length() ? static_cast<u32>(text.length()) : byte;
        u32 count = 0;

        for (u32 i = 0; i < limit; ++i) {
            if ((text.data()[i] & 0xC0u) != 0x80u) {
                ++count;
            }
        }

        return count;
    }

    bool nodeHasSelection(cx::A11ySnapshotNode const& node) {
        return node.selectionStart != cx::a11yNoOffset && node.selectionEnd != cx::a11yNoOffset
            && node.selectionEnd > node.selectionStart;
    }

    // The number of events the snapshot difference calls for, computed from
    // the snapshots alone. A node present only in `after` contributes nothing;
    // its parent reports the child-count change, exactly one event per parent.
    u32 expectedEventCount(cx::A11ySnapshot const& before, cx::A11ySnapshot const& after) {
        u32 expected = 0;

        const u32 oldFocus = focusedIn(before);
        const u32 newFocus = focusedIn(after);
        cx::View const* oldFocusView = oldFocus == cx::a11yNoNode ? nullptr : before.nodes[oldFocus].view;
        cx::View const* newFocusView = newFocus == cx::a11yNoNode ? nullptr : after.nodes[newFocus].view;

        if (oldFocusView != newFocusView) {
            if (oldFocusView != nullptr && indexOfViewIn(after, oldFocusView) != cx::a11yNoNode) {
                ++expected;
            }

            if (newFocusView != nullptr) {
                ++expected;
            }
        }

        for (u32 i = 0; i < after.nodeCount; ++i) {
            const u32 oldIndex = indexOfViewIn(before, after.nodes[i].view);

            if (oldIndex == cx::a11yNoNode) {
                continue;
            }

            if (!(before.nameOf(oldIndex) == after.nameOf(i))) {
                ++expected;
            }

            if (!(before.valueOf(oldIndex) == after.valueOf(i))) {
                ++expected;

                if (after.nodes[i].role == cx::A11yRole::TextField) {
                    const stl::StringView oldText = before.valueOf(oldIndex);
                    const stl::StringView newText = after.valueOf(i);
                    const u32 prefix = commonPrefix(oldText, newText);
                    const u32 suffix = commonSuffix(oldText, newText, prefix);

                    if (oldText.length() > prefix + suffix) {
                        ++expected;
                    }

                    if (newText.length() > prefix + suffix) {
                        ++expected;
                    }
                }
            }

            if (before.nodes[oldIndex].enabled != after.nodes[i].enabled) {
                ++expected;
            }

            if (before.nodes[oldIndex].caret != after.nodes[i].caret) {
                ++expected;
            }

            const bool oldSelected = nodeHasSelection(before.nodes[oldIndex]);
            const bool newSelected = nodeHasSelection(after.nodes[i]);

            if (oldSelected != newSelected
                || (newSelected
                    && (before.nodes[oldIndex].selectionStart != after.nodes[i].selectionStart
                        || before.nodes[oldIndex].selectionEnd != after.nodes[i].selectionEnd))) {
                ++expected;
            }

            if (before.nodes[oldIndex].childCount != after.nodes[i].childCount) {
                ++expected;
            }
        }

        return expected;
    }

    // First slot where two matched parents' child lists disagree.
    u32 firstChildMismatch(cx::A11ySnapshot const& before, u32 oldIndex, cx::A11ySnapshot const& after, u32 node) {
        const cx::A11ySnapshotNode& oldParent = before.nodes[oldIndex];
        const cx::A11ySnapshotNode& newParent = after.nodes[node];
        u32 slot = 0;

        while (slot < oldParent.childCount && slot < newParent.childCount) {
            const u32 oldChild = before.childAt(oldIndex, slot);
            const u32 newChild = after.childAt(node, slot);

            if (oldChild == cx::a11yNoNode || newChild == cx::a11yNoNode || before.nodes[oldChild].view != after.nodes[newChild].view) {
                break;
            }

            ++slot;
        }

        return slot;
    }

    // True when an event is backed by a real snapshot difference: no event may
    // be emitted for an unchanged channel, and every payload must point at the
    // node/slot the change happened on.
    bool justified(cx::A11ySnapshot const& before, cx::A11ySnapshot const& after, cx::A11yEvent const& event) {
        switch (event.kind) {
            case cx::A11yEventKind::FocusLost: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                cx::View const* view = after.nodes[event.node].view;
                const u32 oldIndex = indexOfViewIn(before, view);

                return view != nullptr && oldIndex != cx::a11yNoNode && before.nodes[oldIndex].focused && !after.nodes[event.node].focused;
            }
            case cx::A11yEventKind::FocusGained:
                return event.node < after.nodeCount && after.nodes[event.node].focused;
            case cx::A11yEventKind::NameChanged: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                return oldIndex != cx::a11yNoNode && !(before.nameOf(oldIndex) == after.nameOf(event.node));
            }
            case cx::A11yEventKind::ValueChanged: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                return oldIndex != cx::a11yNoNode && !(before.valueOf(oldIndex) == after.valueOf(event.node));
            }
            case cx::A11yEventKind::TextInserted:
            case cx::A11yEventKind::TextDeleted: {
                if (event.node >= after.nodeCount || event.child >= before.nodeCount) {
                    return false;
                }

                if (before.nodes[event.child].view != after.nodes[event.node].view || after.nodes[event.node].role != cx::A11yRole::TextField) {
                    return false;
                }

                const stl::StringView oldText = before.valueOf(event.child);
                const stl::StringView newText = after.valueOf(event.node);

                if (oldText == newText) {
                    return false;
                }

                const u32 prefix = commonPrefix(oldText, newText);
                const u32 suffix = commonSuffix(oldText, newText, prefix);

                if (event.kind == cx::A11yEventKind::TextInserted) {
                    return event.offset == prefix && event.length == static_cast<u32>(newText.length()) - prefix - suffix && event.length > 0u;
                }

                return event.offset == prefix && event.length == static_cast<u32>(oldText.length()) - prefix - suffix && event.length > 0u;
            }
            case cx::A11yEventKind::TextCaretMoved: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                if (oldIndex == cx::a11yNoNode || before.nodes[oldIndex].caret == after.nodes[event.node].caret) {
                    return false;
                }

                return event.offset == charOfByte(after.valueOf(event.node), after.nodes[event.node].caret);
            }
            case cx::A11yEventKind::TextSelectionChanged: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                if (oldIndex == cx::a11yNoNode) {
                    return false;
                }

                const cx::A11ySnapshotNode& old = before.nodes[oldIndex];
                const cx::A11ySnapshotNode& node = after.nodes[event.node];

                if (nodeHasSelection(old) == nodeHasSelection(node)
                    && old.selectionStart == node.selectionStart && old.selectionEnd == node.selectionEnd) {
                    return false;
                }

                if (!nodeHasSelection(node)) {
                    return event.length == 0u;
                }

                return event.offset == charOfByte(after.valueOf(event.node), node.selectionStart)
                    && event.length == charOfByte(after.valueOf(event.node), node.selectionEnd) - event.offset;
            }
            case cx::A11yEventKind::EnabledChanged: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                return oldIndex != cx::a11yNoNode && !before.nodes[oldIndex].enabled && after.nodes[event.node].enabled;
            }
            case cx::A11yEventKind::DisabledChanged: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                return oldIndex != cx::a11yNoNode && before.nodes[oldIndex].enabled && !after.nodes[event.node].enabled;
            }
            case cx::A11yEventKind::ChildAdded: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                if (oldIndex == cx::a11yNoNode) {
                    return false;
                }

                const cx::A11ySnapshotNode& oldParent = before.nodes[oldIndex];
                const cx::A11ySnapshotNode& newParent = after.nodes[event.node];

                return newParent.childCount > oldParent.childCount && event.offset == firstChildMismatch(before, oldIndex, after, event.node) && event.offset < newParent.childCount && after.childAt(event.node, event.offset) != cx::a11yNoNode;
            }
            case cx::A11yEventKind::ChildRemoved: {
                if (event.node >= after.nodeCount) {
                    return false;
                }

                const u32 oldIndex = indexOfViewIn(before, after.nodes[event.node].view);

                if (oldIndex == cx::a11yNoNode) {
                    return false;
                }

                const cx::A11ySnapshotNode& oldParent = before.nodes[oldIndex];
                const cx::A11ySnapshotNode& newParent = after.nodes[event.node];

                return newParent.childCount < oldParent.childCount && event.offset == firstChildMismatch(before, oldIndex, after, event.node) && event.offset < oldParent.childCount;
            }
        }

        return false;
    }

    u32 kindRank(cx::A11yEventKind kind) {
        switch (kind) {
            case cx::A11yEventKind::FocusLost:
                return 0u;
            case cx::A11yEventKind::FocusGained:
                return 1u;
            case cx::A11yEventKind::NameChanged:
                return 2u;
            case cx::A11yEventKind::ValueChanged:
                return 3u;
            case cx::A11yEventKind::TextDeleted:
                return 4u;
            case cx::A11yEventKind::TextInserted:
                return 5u;
            case cx::A11yEventKind::TextCaretMoved:
                return 6u;
            case cx::A11yEventKind::TextSelectionChanged:
                return 7u;
            case cx::A11yEventKind::EnabledChanged:
                return 8u;
            case cx::A11yEventKind::DisabledChanged:
                return 9u;
            case cx::A11yEventKind::ChildAdded:
                return 10u;
            case cx::A11yEventKind::ChildRemoved:
                return 11u;
        }

        return 12u;
    }

    // Documented order: the focus pair first, then one pre-order pass whose
    // node indices never go backwards; within a node the channels keep their
    // fixed order.
    bool ordered(cx::A11yEventList const& events) {
        bool focusBlock = true;
        u32 focusRank = 0u;
        bool haveNode = false;
        u32 lastNode = 0u;
        u32 lastRank = 0u;

        for (u32 i = 0; i < events.count; ++i) {
            const cx::A11yEvent& event = events.items[i];

            if (event.kind == cx::A11yEventKind::FocusLost || event.kind == cx::A11yEventKind::FocusGained) {
                if (!focusBlock || kindRank(event.kind) < focusRank) {
                    return false;
                }

                focusRank = kindRank(event.kind);

                continue;
            }

            focusBlock = false;

            if (haveNode && event.node < lastNode) {
                return false;
            }

            if (haveNode && event.node == lastNode && kindRank(event.kind) < lastRank) {
                return false;
            }

            haveNode = true;
            lastNode = event.node;
            lastRank = kindRank(event.kind);
        }

        return true;
    }
}

STD_TEST_SUITE(A11yEvents) {
    STD_TEST(UnchangedTreeEmitsNothing) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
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
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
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
        page.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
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

        // label first (pre-order), then the entry's value, its text insert and
        // the caret that setValue() moved to the new end.
        STD_INSIST(events.count == 4u);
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
        STD_INSIST(events.items[3].kind == cx::A11yEventKind::TextCaretMoved);
        STD_INSIST(events.items[3].node == events.items[1].node);
        STD_INSIST(events.items[3].offset == 9u);
    }

    STD_TEST(ShrinkingTextEmitsADeletion) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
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

    // B18: a middle edit reports the edited range, not the whole moved suffix.
    // "buy milk" -> "buy cold milk" inserts five characters at 4; the suffix
    // "milk" did not change, it only moved.
    STD_TEST(MiddleEditsReportTheChangedSpanNotTheMovedSuffix) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        field.setHint(u8"hint");
        field.setValue(u8"buy milk");
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        STD_INSIST(field.a11yInsertText(4u, u8"cold "));

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList inserted;
        cx::diffA11ySnapshots(before, after, inserted);

        STD_INSIST(inserted.count == 3u);
        STD_INSIST(inserted.items[0].kind == cx::A11yEventKind::ValueChanged);
        STD_INSIST(inserted.items[1].kind == cx::A11yEventKind::TextInserted);
        STD_INSIST(inserted.items[1].offset == 4u);
        STD_INSIST(inserted.items[1].length == 5u);
        STD_INSIST(inserted.items[2].kind == cx::A11yEventKind::TextCaretMoved);
        STD_INSIST(inserted.items[2].offset == 9u);

        STD_INSIST(field.a11yDeleteText(4u, 9u));

        cx::A11ySnapshot shrunk;
        cx::buildA11ySnapshot(page, shrunk);

        cx::A11yEventList deleted;
        cx::diffA11ySnapshots(after, shrunk, deleted);

        STD_INSIST(deleted.count == 3u);
        STD_INSIST(deleted.items[1].kind == cx::A11yEventKind::TextDeleted);
        STD_INSIST(deleted.items[1].offset == 4u);
        STD_INSIST(deleted.items[1].length == 5u);
        STD_INSIST(deleted.items[2].kind == cx::A11yEventKind::TextCaretMoved);
        STD_INSIST(deleted.items[2].offset == 4u);
    }

    // B18: caret and selection are channels of their own, in character offsets
    // from the start of the value, and they only fire when they really moved.
    STD_TEST(CaretAndSelectionChangesHaveTheirOwnEvents) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        field.setHint(u8"hint");
        field.setValue(u8"buy milk");
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        STD_INSIST(field.a11ySetCaretOffset(4u));

        cx::A11ySnapshot moved;
        cx::buildA11ySnapshot(page, moved);

        cx::A11yEventList caretEvents;
        cx::diffA11ySnapshots(before, moved, caretEvents);

        STD_INSIST(caretEvents.count == 1u);
        STD_INSIST(caretEvents.items[0].kind == cx::A11yEventKind::TextCaretMoved);
        STD_INSIST(caretEvents.items[0].offset == 4u);

        // A selection moves the caret as well: one caret event and one
        // selection event, both in characters.
        STD_INSIST(field.a11ySetSelection(0u, 3u));

        cx::A11ySnapshot selected;
        cx::buildA11ySnapshot(page, selected);

        cx::A11yEventList selectionEvents;
        cx::diffA11ySnapshots(moved, selected, selectionEvents);

        STD_INSIST(selectionEvents.count == 2u);
        STD_INSIST(selectionEvents.items[0].kind == cx::A11yEventKind::TextCaretMoved);
        STD_INSIST(selectionEvents.items[0].offset == 3u);
        STD_INSIST(selectionEvents.items[1].kind == cx::A11yEventKind::TextSelectionChanged);
        STD_INSIST(selectionEvents.items[1].offset == 0u);
        STD_INSIST(selectionEvents.items[1].length == 3u);

        // Collapsing onto the caret keeps the caret where it was and reports
        // the selection channel alone (zero length).
        STD_INSIST(field.a11ySetSelection(3u, 3u));

        cx::A11ySnapshot collapsed;
        cx::buildA11ySnapshot(page, collapsed);

        cx::A11yEventList collapsedEvents;
        cx::diffA11ySnapshots(selected, collapsed, collapsedEvents);

        STD_INSIST(collapsedEvents.count == 1u);
        STD_INSIST(collapsedEvents.items[0].kind == cx::A11yEventKind::TextSelectionChanged);
        STD_INSIST(collapsedEvents.items[0].length == 0u);
    }

    STD_TEST(EnabledStateHasItsOwnEvents) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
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
        page.useContext(testRoot().context());
        cx::Label first;
        first.useContext(testRoot().context());
        cx::Label second;
        second.useContext(testRoot().context());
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
        page.useContext(testRoot().context());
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

    // Value edits report character offsets, never byte offsets: the prefix
    // "ab" + U+0446 is four bytes but three characters, and a replaced code
    // point is one character, not two bytes.
    STD_TEST(TextEditsCountCharactersNotBytes) {
        // "ab" + U+0446 + "d": five bytes, four characters.
        const u8 value[] = {'a', 'b', 0xD1, 0x86, 'd'};
        const u8 retyped[] = {'a', 'b', 0xD1, 0x86, 'e'};
        const u8 replaced[] = {'a', 'b', 0xD1, 0x88, 'd'};

        cx::Page page;

        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(stl::StringView(value, sizeof(value)));
        page.addChild(&field);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);

        field.setValue(stl::StringView(retyped, sizeof(retyped)));

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        // The changed suffix starts at byte 4, character 3.
        STD_INSIST(events.count == 3u);
        STD_INSIST(events.items[0].kind == cx::A11yEventKind::ValueChanged);
        STD_INSIST(events.items[1].kind == cx::A11yEventKind::TextDeleted);
        STD_INSIST(events.items[1].offset == 3u);
        STD_INSIST(events.items[1].length == 1u);
        STD_INSIST(events.items[2].kind == cx::A11yEventKind::TextInserted);
        STD_INSIST(events.items[2].offset == 3u);
        STD_INSIST(events.items[2].length == 1u);

        // Replacing a code point mid-value keeps the documented suffix rule:
        // everything after the common prefix is one deleted and one inserted
        // span, counted in characters.
        field.setValue(stl::StringView(replaced, sizeof(replaced)));

        cx::A11ySnapshot mid;
        cx::buildA11ySnapshot(page, mid);

        cx::A11yEventList edits;
        cx::diffA11ySnapshots(after, mid, edits);

        STD_INSIST(edits.count == 3u);
        STD_INSIST(edits.items[1].kind == cx::A11yEventKind::TextDeleted);
        STD_INSIST(edits.items[1].offset == 2u);
        STD_INSIST(edits.items[1].length == 2u); // U+0446 then "e"
        STD_INSIST(edits.items[2].kind == cx::A11yEventKind::TextInserted);
        STD_INSIST(edits.items[2].offset == 2u);
        STD_INSIST(edits.items[2].length == 2u); // U+0448 then "d"
    }

    // ---- randomized property tests ---------------------------------------

    // The events must be exactly the snapshot difference: one justified event
    // per changed channel, in the documented order, and nothing for a channel
    // that did not change.
    STD_TEST(RandomDiffMatchesTheSnapshotDifference) {
        const u32 seeds[] = {1u, 42u, 9001u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 60u; ++iteration) {
                RandomTree tree;
                const u32 total = 1u + rng.below(8u);

                for (u32 i = 0; i < total; ++i) {
                    addChild(tree, rng, static_cast<u8>(rng.below(3u)));
                }

                if (rng.coin()) {
                    u8 title[8];
                    tree.page.setTitle(tree.pool.mutPtr()->intern(randomWord(rng, title, static_cast<u32>(sizeof(title)))));
                }

                tree.page.arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});

                cx::A11ySnapshot before;
                cx::buildA11ySnapshot(tree.page, before);

                mutateTree(tree, rng);
                tree.page.arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});

                cx::A11ySnapshot after;
                cx::buildA11ySnapshot(tree.page, after);

                cx::A11yEventList events;
                cx::diffA11ySnapshots(before, after, events);

                const u32 expected = expectedEventCount(before, after);

                if (expected > cx::a11yMaxEvents) {
                    STD_INSIST(events.count == cx::a11yMaxEvents);
                    STD_INSIST(events.truncated);
                } else {
                    STD_INSIST(events.count == expected);
                    STD_INSIST(!events.truncated);
                }

                for (u32 i = 0; i < events.count; ++i) {
                    STD_INSIST(justified(before, after, events.items[i]));
                }

                STD_INSIST(ordered(events));
            }
        }
    }

    // diff(a, a) is empty, and the same pair always yields the same bytes in
    // the same list, including after a reuse of a non-empty output list.
    STD_TEST(RandomDiffIsIdempotentAndDeterministic) {
        const u32 seeds[] = {7u, 555u, 31337u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 40u; ++iteration) {
                RandomTree tree;
                const u32 total = 1u + rng.below(6u);

                for (u32 i = 0; i < total; ++i) {
                    addChild(tree, rng, static_cast<u8>(rng.below(3u)));
                }

                tree.page.arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});

                cx::A11ySnapshot before;
                cx::buildA11ySnapshot(tree.page, before);

                mutateTree(tree, rng);
                tree.page.arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});

                cx::A11ySnapshot after;
                cx::buildA11ySnapshot(tree.page, after);

                cx::A11yEventList self;
                cx::diffA11ySnapshots(before, before, self);
                STD_INSIST(self.count == 0u);
                STD_INSIST(!self.truncated);

                cx::A11yEventList selfAfter;
                cx::diffA11ySnapshots(after, after, selfAfter);
                STD_INSIST(selfAfter.count == 0u);

                cx::A11yEventList first;
                cx::diffA11ySnapshots(before, after, first);

                // Reuse the same list: the diff must reset count/truncated and
                // produce byte-identical records.
                cx::A11yEventList second;
                cx::diffA11ySnapshots(after, after, second);
                STD_INSIST(second.count == 0u);

                cx::diffA11ySnapshots(before, after, second);
                STD_INSIST(second.count == first.count);
                STD_INSIST(second.truncated == first.truncated);

                for (u32 i = 0; i < first.count; ++i) {
                    STD_INSIST(second.items[i].kind == first.items[i].kind);
                    STD_INSIST(second.items[i].node == first.items[i].node);
                    STD_INSIST(second.items[i].child == first.items[i].child);
                    STD_INSIST(second.items[i].offset == first.items[i].offset);
                    STD_INSIST(second.items[i].length == first.items[i].length);
                }
            }
        }
    }

    // The 256-event capacity truncates deterministically: exactly at capacity
    // nothing is flagged, one event later the flag is set, and the events that
    // do fit still point at real differences.
    STD_TEST(RandomOverflowStopsAtCapacity) {
        constexpr u32 labelCount = 300u;
        static cx::Page page;
        page.useContext(testRoot().context());
        static cx::Label labels[labelCount];

        for (u32 i = 0; i < labelCount; ++i) {
            labels[i].setText(u8"row");
            page.addChild(&labels[i]);
        }

        auto check = [&](u32 changed) {
            for (u32 i = 0; i < labelCount; ++i) {
                labels[i].setText(u8"row");
            }

            cx::A11ySnapshot before;
            cx::buildA11ySnapshot(page, before);

            for (u32 i = 0; i < changed; ++i) {
                labels[i].setText(u8"changed");
            }

            cx::A11ySnapshot after;
            cx::buildA11ySnapshot(page, after);

            cx::A11yEventList events;
            cx::diffA11ySnapshots(before, after, events);

            const u32 expectedCount = changed < cx::a11yMaxEvents ? changed : cx::a11yMaxEvents;

            STD_INSIST(events.count == expectedCount);
            STD_INSIST(events.truncated == (changed > cx::a11yMaxEvents));
            STD_INSIST(ordered(events));

            for (u32 i = 0; i < events.count; ++i) {
                STD_INSIST(justified(before, after, events.items[i]));
            }
        };

        const u32 boundary[] = {1u, 255u, 256u, 257u, labelCount};

        for (u32 changed : boundary) {
            check(changed);
        }

        Rng rng(24601u);

        for (u32 iteration = 0; iteration < 10u; ++iteration) {
            check(1u + rng.below(labelCount));
        }
    }
}
