#include <mol/a11y/a11y.h>
#include <mol/a11y/atspi.h>
#include <mol/a11y/atspi_cache.h>
#include <mol/a11y/snapshot.h>

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/page.h>
#include <mol/view/view.h>

#include <std/str/view.h>
#include <std/sys/types.h>
#include <std/tst/ut.h>

#include <string.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    // Cache index of the item named `name`, or atspiCacheMaxItems when absent.
    u32 findItem(cx::AtspiCache const& cache, stl::StringView name) {
        for (u32 i = 0; i < cache.count; ++i) {
            if (cache.nameOfItem(i) == name) {
                return i;
            }
        }

        return cx::atspiCacheMaxItems;
    }

    bool sameItems(cx::AtspiCache const& left, cx::AtspiCache const& right) {
        if (left.count != right.count || left.textUsed != right.textUsed) {
            return false;
        }

        for (u32 i = 0; i < left.count; ++i) {
            const cx::AtspiCacheItem& a = left.items[i];
            const cx::AtspiCacheItem& b = right.items[i];

            if (a.view != b.view || a.node != b.node || a.parent != b.parent || a.indexInParent != b.indexInParent
                || a.childCount != b.childCount || a.role != b.role || a.interfaces != b.interfaces || a.states != b.states
                || a.nameLength != b.nameLength || !(left.nameOfItem(i) == right.nameOfItem(i))) {
                return false;
            }
        }

        return true;
    }
}

STD_TEST_SUITE(A11yAtspiCache) {
    // The cache is the snapshot plus the synthetic application root, in the same
    // pre-order the per-property methods serve: one item per accessible object,
    // with the exact role/interface/state mapping of atspiRoleOf()/
    // atspiInterfacesOf()/atspiStateOf().
    STD_TEST(CacheMirrorsTheApplicationRootAndTheSnapshot) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());

        page.setTitle(u8"Todos");
        button.setLabel(u8"Add");
        label.setText(u8"Row text");
        page.addChild(&button);
        page.addChild(&label);
        page.arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        cx::AtspiCache cache;
        cx::buildAtspiCache(snapshot, u8"cxmol todo", cache);

        STD_INSIST(snapshot.nodeCount == 3u);
        STD_INSIST(cache.count == snapshot.nodeCount + 1u);
        STD_INSIST(cache.complete);

        // Item 0: the synthetic application root, the parent a window/control
        // points at, -1 because the registry owns its place in the desktop.
        const cx::AtspiCacheItem& root = cache.items[0];

        STD_INSIST(root.view == nullptr);
        STD_INSIST(root.node == cx::a11yNoNode);
        STD_INSIST(root.parent == cx::a11yNoNode);
        STD_INSIST(root.indexInParent == -1);
        STD_INSIST(root.childCount == 1);
        STD_INSIST(root.role == cx::AtspiRole::Application);
        STD_INSIST(cx::hasInterface(root.interfaces, cx::AtspiInterfaces::Application));
        STD_INSIST(cx::hasInterface(root.interfaces, cx::AtspiInterfaces::Accessible));
        STD_INSIST((static_cast<u32>(root.states) & static_cast<u32>(cx::AtspiState::Enabled)) != 0u);
        STD_INSIST(cache.nameOfItem(0) == u8"cxmol todo");

        // Item 1: snapshot node 0 (the page/frame); its parent is the synthetic
        // root and it is that root's only child.
        const cx::AtspiCacheItem& frame = cache.items[1];

        STD_INSIST(frame.view == &page);
        STD_INSIST(frame.node == 0u);
        STD_INSIST(frame.parent == cx::a11yNoNode);
        STD_INSIST(frame.indexInParent == 0);
        STD_INSIST(frame.childCount == 2);
        STD_INSIST(frame.role == cx::AtspiRole::Frame);
        STD_INSIST(cache.nameOfItem(1) == u8"Todos");

        // Items 2/3: the children in pre-order, with their real parent index.
        const cx::AtspiCacheItem& add = cache.items[2];

        STD_INSIST(add.view == &button);
        STD_INSIST(add.node == 1u);
        STD_INSIST(add.parent == 0u);
        STD_INSIST(add.indexInParent == 0);
        STD_INSIST(add.role == cx::AtspiRole::Button);
        STD_INSIST(cx::hasInterface(add.interfaces, cx::AtspiInterfaces::Action));
        STD_INSIST(cache.nameOfItem(2) == u8"Add");

        const cx::AtspiCacheItem& text = cache.items[3];

        STD_INSIST(text.node == 2u);
        STD_INSIST(text.parent == 0u);
        STD_INSIST(text.indexInParent == 1);
        STD_INSIST(text.role == cx::AtspiRole::Label);
        STD_INSIST(cache.nameOfItem(3) == u8"Row text");
    }

    // Cached names live in the cache's own arena: the reply is served without
    // touching the published snapshot again, so a cache outlives a mutated
    // snapshot with the data it was built from.
    STD_TEST(CacheOwnsItsNames) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());

        label.setText(u8"keep me");
        page.addChild(&label);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        cx::AtspiCache first;
        cx::buildAtspiCache(snapshot, u8"app", first);

        STD_INSIST(first.nameOfItem(2) == u8"keep me");
        STD_INSIST(first.textUsed > 0u);

        // Wipe the snapshot it came from: the cache is still complete.
        memset(snapshot.text, 'x', sizeof(snapshot.text));

        STD_INSIST(first.nameOfItem(0) == u8"app");
        STD_INSIST(first.nameOfItem(1) == u8"");
        STD_INSIST(first.nameOfItem(2) == u8"keep me");

        // Determinism: building the same snapshot twice is byte-identical in
        // every field the wire item carries.
        cx::A11ySnapshot rebuilt;
        cx::buildA11ySnapshot(page, rebuilt);

        cx::AtspiCache second;
        cx::buildAtspiCache(rebuilt, u8"app", second);

        STD_INSIST(sameItems(first, second));
    }

    // A focus/name/state change is not a structure change: no AddAccessible or
    // RemoveAccessible, since the object at each path is the same object (the
    // per-property events carry those changes instead).
    STD_TEST(CacheDiffIgnoresContentChanges) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());

        button.setLabel(u8"Add");
        page.addChild(&button);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot beforeSnapshot;
        cx::buildA11ySnapshot(page, beforeSnapshot);

        cx::AtspiCache before;
        cx::buildAtspiCache(beforeSnapshot, u8"app", before);

        button.setLabel(u8"Insert");
        button.setDisabled(true);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot afterSnapshot;
        cx::buildA11ySnapshot(page, afterSnapshot);

        cx::AtspiCache after;
        cx::buildAtspiCache(afterSnapshot, u8"app", after);

        cx::AtspiCacheChanges changes;
        cx::diffAtspiCaches(before, after, changes);

        STD_INSIST(changes.count == 0u);
        STD_INSIST(!changes.truncated);
        STD_INSIST(after.nameOfItem(2) == u8"Insert");
    }

    // Appending a node is one AddAccessible with the after-cache item; removing
    // it is one RemoveAccessible. No path loses its occupant, so no other pair.
    STD_TEST(CacheDiffReportsAppendAndRemove) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Label first;
        first.useContext(testRoot().context());
        cx::Label second;
        second.useContext(testRoot().context());

        first.setText(u8"one");
        second.setText(u8"two");
        page.addChild(&first);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 200.0f});

        cx::A11ySnapshot beforeSnapshot;
        cx::buildA11ySnapshot(page, beforeSnapshot);

        cx::AtspiCache before;
        cx::buildAtspiCache(beforeSnapshot, u8"app", before);

        page.addChild(&second);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 200.0f});

        cx::A11ySnapshot addedSnapshot;
        cx::buildA11ySnapshot(page, addedSnapshot);

        cx::AtspiCache added;
        cx::buildAtspiCache(addedSnapshot, u8"app", added);

        cx::AtspiCacheChanges changes;
        cx::diffAtspiCaches(before, added, changes);

        STD_INSIST(before.count == 3u);
        STD_INSIST(added.count == 4u);
        STD_INSIST(changes.count == 1u);
        STD_INSIST(changes.items[0].added);
        STD_INSIST(changes.items[0].item == 3u);
        STD_INSIST(added.items[3].view == &second);
        STD_INSIST(added.nameOfItem(3) == u8"two");

        // Removing it again: the reverse diff, a single remove of the tail.
        cx::AtspiCacheChanges undo;
        cx::diffAtspiCaches(added, before, undo);

        STD_INSIST(undo.count == 1u);
        STD_INSIST(!undo.items[0].added);
        STD_INSIST(undo.items[0].item == 3u);
    }

    // A structural change in the middle shifts the pre-order, so the paths of
    // the nodes after it change occupants. The diff must say so: remove+add for
    // every shifted path, and the new path is an add only.
    STD_TEST(CacheDiffReportsShiftedPaths) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Label one;
        one.useContext(testRoot().context());
        cx::Label two;
        two.useContext(testRoot().context());
        cx::Label three;
        three.useContext(testRoot().context());
        cx::Label insert;
        insert.useContext(testRoot().context());

        one.setText(u8"one");
        two.setText(u8"two");
        three.setText(u8"three");
        insert.setText(u8"insert");
        page.addChild(&one);
        page.addChild(&two);
        page.addChild(&three);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 300.0f});

        cx::A11ySnapshot beforeSnapshot;
        cx::buildA11ySnapshot(page, beforeSnapshot);

        cx::AtspiCache before;
        cx::buildAtspiCache(beforeSnapshot, u8"app", before);

        // page -> {one, insert, two, three}: item 3 (two) becomes insert, item 4
        // (three) becomes two, and three appears at the new tail item 5.
        page.removeChild(&two);
        page.removeChild(&three);
        page.addChild(&insert);
        page.addChild(&two);
        page.addChild(&three);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 300.0f});

        cx::A11ySnapshot afterSnapshot;
        cx::buildA11ySnapshot(page, afterSnapshot);

        cx::AtspiCache after;
        cx::buildAtspiCache(afterSnapshot, u8"app", after);

        STD_INSIST(before.count == 5u);
        STD_INSIST(after.count == 6u);
        STD_INSIST(after.nameOfItem(3) == u8"insert");
        STD_INSIST(after.nameOfItem(4) == u8"two");

        cx::AtspiCacheChanges changes;
        cx::diffAtspiCaches(before, after, changes);

        STD_INSIST(changes.count == 5u);
        STD_INSIST(!changes.truncated);
        STD_INSIST(!changes.items[0].added && changes.items[0].item == 3u);
        STD_INSIST(changes.items[1].added && changes.items[1].item == 3u);
        STD_INSIST(!changes.items[2].added && changes.items[2].item == 4u);
        STD_INSIST(changes.items[3].added && changes.items[3].item == 4u);
        STD_INSIST(changes.items[4].added && changes.items[4].item == 5u);

        // The same change seen from the other side: an insertion is the mirror
        // image of a removal, still one pair per displaced path.
        cx::A11ySnapshot revertedSnapshot;
        page.removeChild(&insert);
        page.removeChild(&two);
        page.removeChild(&three);
        page.addChild(&two);
        page.addChild(&three);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 300.0f});
        cx::buildA11ySnapshot(page, revertedSnapshot);

        cx::AtspiCache reverted;
        cx::buildAtspiCache(revertedSnapshot, u8"app", reverted);

        cx::AtspiCacheChanges reverseChanges;
        cx::diffAtspiCaches(after, reverted, reverseChanges);

        STD_INSIST(sameItems(before, reverted));
        STD_INSIST(reverseChanges.count == 5u);
        STD_INSIST(!reverseChanges.items[0].added && reverseChanges.items[0].item == 3u);
        STD_INSIST(reverseChanges.items[1].added && reverseChanges.items[1].item == 3u);
        STD_INSIST(!reverseChanges.items[2].added && reverseChanges.items[2].item == 4u);
        STD_INSIST(reverseChanges.items[3].added && reverseChanges.items[3].item == 4u);
        STD_INSIST(!reverseChanges.items[4].added && reverseChanges.items[4].item == 5u);
    }

    // The capacity matches the snapshot's: a full 512-node tree yields 513
    // items, and even a diff that replaces every path fits without truncation
    // (two changes per path is the bound).
    STD_TEST(CacheFitsTheSnapshotCapacity) {
        static cx::Page page;
        page.useContext(testRoot().context());
        static cx::Label labels[cx::a11ySnapshotMaxNodes];
        static cx::Page other;
        other.useContext(testRoot().context());
        static cx::Label others[cx::a11ySnapshotMaxNodes];

        for (u32 i = 0; i < cx::a11ySnapshotMaxNodes; ++i) {
            labels[i].setText(u8"row");
            page.addChild(&labels[i]);
            others[i].setText(u8"row");
            other.addChild(&others[i]);
        }

        const cx::Rect rect{0.0f, 0.0f, 100.0f, 20000.0f};
        page.arrange(rect);
        other.arrange(rect);

        cx::A11ySnapshot full;
        cx::A11ySnapshot different;
        cx::buildA11ySnapshot(page, full);
        cx::buildA11ySnapshot(other, different);

        STD_INSIST(full.nodeCount == cx::a11ySnapshotMaxNodes);

        cx::AtspiCache before;
        cx::AtspiCache after;
        cx::buildAtspiCache(full, u8"app", before);
        cx::buildAtspiCache(different, u8"app", after);

        STD_INSIST(before.count == cx::atspiCacheMaxItems);
        STD_INSIST(after.count == cx::atspiCacheMaxItems);
        STD_INSIST(before.complete);
        STD_INSIST(before.items[before.count - 1u].node == cx::a11ySnapshotMaxNodes - 1u);

        // Every path except the always-identical application root changes
        // occupant: 512 removes + 512 adds, exactly the two-per-item bound.
        cx::AtspiCacheChanges changes;
        cx::diffAtspiCaches(before, after, changes);

        STD_INSIST(changes.count == 2u * (cx::atspiCacheMaxItems - 1u));
        STD_INSIST(!changes.truncated);

        for (u32 i = 0; i < cx::a11ySnapshotMaxNodes; ++i) {
            page.removeChild(&labels[i]);
            other.removeChild(&others[i]);
        }
    }

    // A UTF-8 name round-trips byte for byte through the cache arena.
    STD_TEST(CacheKeepsUtf8Names) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());

        label.setText(u8"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");
        page.addChild(&label);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        cx::AtspiCache cache;
        cx::buildAtspiCache(snapshot, u8"app", cache);

        STD_INSIST(cache.nameOfItem(2).length() == 12u);
        STD_INSIST(cache.nameOfItem(2) == stl::StringView(u8"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"));
    }
}
