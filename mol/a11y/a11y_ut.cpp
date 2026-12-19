#include <mol/a11y/a11y.h>
#include <mol/a11y/events.h>
#include <mol/a11y/snapshot.h>
#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/list.h>
#include <mol/bricks/page.h>
#include <mol/bricks/row.h>
#include <mol/bricks/scroll.h>
#include <mol/bricks/string.h>

#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    bool contains(stl::Buffer const& dump, stl::StringView needle) {
        const u8* bytes = static_cast<const u8*>(dump.data());
        const size_t length = dump.length();
        const u8* target = reinterpret_cast<const u8*>(needle.data());

        if (needle.length() == 0u || needle.length() > length) {
            return false;
        }

        for (size_t i = 0; i + needle.length() <= length; ++i) {
            size_t j = 0;

            while (j < needle.length() && bytes[i + j] == target[j]) {
                ++j;
            }

            if (j == needle.length()) {
                return true;
            }
        }

        return false;
    }

    bool sameRect(cx::Rect l, cx::Rect r) {
        return l.x == r.x && l.y == r.y && l.w == r.w && l.h == r.h;
    }

    // A leaf that records the rectangle it sees inside paint(). paintTree()
    // folds every ancestor scroll offset into bounds() before paint() runs, so
    // the recorded rectangle is exactly the window-space rectangle a brick
    // draws at — the same quantity the snapshot publishes.
    class PaintProbe final: public cx::View {
    public:
        mutable cx::Rect painted{};
        mutable bool paintedFlag = false;

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(cx::Size{50.0f, 50.0f}, constraints);
        }

        void paint(cx::DrawList& out) const override {
            painted = bounds();
            paintedFlag = true;
            out.rect(bounds(), cx::rgb(1, 2, 3));
        }
    };

    // Snapshot index of a view, or a11yNoNode. The snapshot keeps the view
    // pointer, so identity is exact even when sibling pre-order shifts.
    u32 nodeOfView(cx::A11ySnapshot const& snapshot, cx::View const* view) {
        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            if (snapshot.nodes[i].view == view) {
                return i;
            }
        }

        return cx::a11yNoNode;
    }
}

STD_TEST_SUITE(A11yMirror) {
    STD_TEST(RolesNamesBoundsAndFlags) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());
        cx::Row row;
        row.useContext(testRoot().context());

        page.setTitle(u8"Todos");
        field.setHint(u8"hint");
        field.setValue(u8"draft");
        button.setLabel(u8"Add");
        label.setText(u8"Row text");

        page.addChild(&row);
        page.addChild(&button);
        page.addChild(&label);
        row.addChild(&field);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});

        stl::Buffer dump;
        cx::dumpA11yTree(page, dump);

        STD_INSIST(contains(dump, u8"page \"Todos\" value=\"\""));
        STD_INSIST(contains(dump, u8"button \"Add\" value=\"\""));
        STD_INSIST(contains(dump, u8"text \"Row text\" value=\"\""));
        // Name and value are separate channels: the hint names the field, the
        // typed text is its value.
        STD_INSIST(contains(dump, u8"textfield \"hint\" value=\"draft\""));
        STD_INSIST(contains(dump, u8"row \"\" value=\"\""));
        STD_INSIST(contains(dump, u8"children=1"));

        STD_INSIST(field.focus());
        stl::Buffer focusedDump;
        cx::dumpA11yTree(page, focusedDump);
        STD_INSIST(contains(focusedDump, u8"textfield \"hint\" value=\"draft\" bounds="));
        STD_INSIST(contains(focusedDump, u8"focused=1"));

        stl::Buffer again;
        cx::dumpA11yTree(page, again);
        STD_INSIST(again.length() == focusedDump.length());

        root.setRoot(nullptr);
    }

    // A disabled brick is still in the tree (a reader can announce it) but the
    // mirror reports disabled=1 and a11yEnabled() false.
    STD_TEST(DisabledSourceComesFromTheBrick) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Button enabled;
        enabled.useContext(testRoot().context());
        cx::Button disabled;
        disabled.useContext(testRoot().context());

        enabled.setLabel(u8"Add");
        disabled.setLabel(u8"Delete");
        disabled.setDisabled(true);
        page.addChild(&enabled);
        page.addChild(&disabled);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        STD_INSIST(enabled.a11yEnabled());
        STD_INSIST(!disabled.a11yEnabled());

        stl::Buffer dump;
        cx::dumpA11yTree(page, dump);
        STD_INSIST(contains(dump, u8"button \"Add\" value=\"\""));
        STD_INSIST(contains(dump, u8"button \"Delete\" value=\"\""));
        STD_INSIST(contains(dump, u8"disabled=0"));
        STD_INSIST(contains(dump, u8"disabled=1"));

        root.setRoot(nullptr);
    }

    // enabled is not a Button-only channel and not a second copy of the state:
    // every brick reports the shared View state, so a disabled String or List
    // reaches the snapshot as enabled=false and the diff turns the change into
    // EnabledChanged/DisabledChanged for the provider adapters.
    STD_TEST(EnabledIsOneSourceForEveryBrick) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        cx::List list;
        list.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());

        field.setHint(u8"hint");
        field.setValue(u8"draft");
        field.setDisabled(true);
        list.setDisabled(true);
        button.setLabel(u8"Add");
        page.addChild(&field);
        page.addChild(&list);
        page.addChild(&button);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});

        STD_INSIST(!field.a11yEnabled());
        STD_INSIST(!list.a11yEnabled());
        STD_INSIST(button.a11yEnabled());

        stl::Buffer dump;
        cx::dumpA11yTree(page, dump);
        STD_INSIST(contains(dump, u8"textfield \"hint\" value=\"draft\""));
        STD_INSIST(contains(dump, u8"list \"\" value=\"\""));
        STD_INSIST(contains(dump, u8"disabled=1"));
        STD_INSIST(contains(dump, u8"disabled=0"));

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);
        const u32 fieldNode = nodeOfView(before, &field);
        const u32 listNode = nodeOfView(before, &list);
        const u32 buttonNode = nodeOfView(before, &button);

        STD_INSIST(fieldNode != cx::a11yNoNode);
        STD_INSIST(listNode != cx::a11yNoNode);
        STD_INSIST(buttonNode != cx::a11yNoNode);
        STD_INSIST(!before.nodes[fieldNode].enabled);
        STD_INSIST(!before.nodes[listNode].enabled);
        STD_INSIST(before.nodes[buttonNode].enabled);

        // Re-enabling the field is a state change the diff reports on exactly
        // that node, which is what the AT-SPI StateChanged and UIA
        // IsEnabled property event carry.
        field.setDisabled(false);

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);

        cx::A11yEventList events;
        cx::diffA11ySnapshots(before, after, events);

        STD_INSIST(events.count == 1u);
        STD_INSIST(events.items[0].kind == cx::A11yEventKind::EnabledChanged);
        STD_INSIST(events.items[0].node == fieldNode);
        STD_INSIST(after.nodes[fieldNode].enabled);

        root.setRoot(nullptr);
    }

    // Coordinates: the snapshot publishes window-space rectangles — the same
    // ones paintTree() hands to paint() — not screen rectangles. There is no
    // decorated top-level above the page: the client area is the window, so a
    // provider derives screen coordinates from this value at its edge
    // (Win32UiaProvider adds ClientToScreen/DPI, AT-SPI keeps the client origin
    // at 0,0). Keeping the snapshot in window space makes it agree with
    // hitTest, damage and the display list instead of introducing a second
    // coordinate system inside the toolkit.
    STD_TEST(SnapshotBoundsAreWindowSpaceAndMatchPaintTree) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Scroll scroll;
        scroll.useContext(testRoot().context());
        PaintProbe probe;

        page.setPadding(0.0f);
        scroll.setContentHeight(400.0f);
        scroll.addChild(&probe);
        page.addChild(&scroll);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});
        STD_INSIST(scroll.bounds().y == 0.0f);
        STD_INSIST(scroll.bounds().h == 100.0f);

        // Scrolling separates the stored rectangle from the painted one, so a
        // snapshot that skipped the ancestor offsets would fail below.
        scroll.scrollBy(0.0f, 37.5f);
        STD_INSIST(scroll.scrollOffset().y == 37.5f);

        const cx::Rect stored = probe.bounds();

        // Paint through the production path (the damage-aware ViewRoot::paint),
        // not paintTree(): the probe must see the same window-space rectangle.
        cx::DrawList list;
        STD_INSIST(root.paint(list));
        STD_INSIST(probe.paintedFlag);
        STD_INSIST(probe.painted.x == stored.x);
        STD_INSIST(probe.painted.y == stored.y - 37.5f);

        // The display list draws the probe at exactly the rectangle it saw.
        bool found = false;
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && sameRect(command.rect, probe.painted)) {
                found = true;
            }
        }
        STD_INSIST(found);

        // paintTree() (the full walk behind the damage-aware paint) folds the
        // same offsets in: a second, unpruned pass lands on the same rectangle.
        const cx::Rect paintedByRoot = probe.painted;
        cx::DrawList treeList;

        page.paintTree(treeList);
        STD_INSIST(probe.paintedFlag);
        STD_INSIST(sameRect(probe.painted, paintedByRoot));

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        const u32 probeNode = nodeOfView(snapshot, &probe);

        STD_INSIST(probeNode != cx::a11yNoNode);
        STD_INSIST(sameRect(snapshot.nodes[probeNode].bounds, probe.painted));

        // Window space has its origin at the arranged root, i.e. the client
        // area; no snapshot node is offset by a window decoration.
        STD_INSIST(snapshot.nodes[0].view == &page);
        STD_INSIST(snapshot.nodes[0].bounds.x == 0.0f);
        STD_INSIST(snapshot.nodes[0].bounds.y == 0.0f);
        STD_INSIST(snapshot.nodes[0].bounds.w == 200.0f);
        STD_INSIST(snapshot.nodes[0].bounds.h == 100.0f);

        root.setRoot(nullptr);
    }

    // The write hook is the app-side half of EditableText/UIA SetValue: it goes
    // through the brick's own setValue(), so the value changes and the tree asks
    // for exactly the frame the write invalidated.
    STD_TEST(AccessibleWriteGoesThroughTheBrick) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setHint(u8"hint");
        field.setValue(u8"before");

        cx::Page page;

        page.useContext(testRoot().context());
        page.addChild(&field);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::DrawList settled;
        while (root.frameNeeded()) {
            settled.clear();
            page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});
            (void)root.paint(settled);
        }

        STD_INSIST(!root.frameNeeded());
        STD_INSIST(field.a11ySetValue(u8"after"));
        STD_INSIST(cx::StringView(field.Value()) == u8"after");
        STD_INSIST(root.frameNeeded());
        STD_INSIST(!field.a11ySetValue(u8"after"));

        // A plain View is not writable, which is what the providers report.
        cx::View plain;
        STD_INSIST(!plain.a11ySetValue(u8"nope"));

        root.setRoot(nullptr);
    }

    STD_TEST(A11yAndInspectorAgreeOnTheNodeSet) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Row row;
        row.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());

        button.setLabel(u8"Add");
        label.setText(u8"note");
        page.addChild(&row);
        row.addChild(&button);
        page.addChild(&label);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 120.0f});

        stl::Buffer inspector;
        stl::Buffer mirror;
        cx::dumpViewTree(page, inspector);
        cx::dumpA11yTree(page, mirror);

        size_t inspectorLines = 0;
        size_t mirrorLines = 0;

        for (size_t i = 0; i < inspector.length(); ++i) {
            if (static_cast<const u8*>(inspector.data())[i] == u8'\n') {
                ++inspectorLines;
            }
        }
        for (size_t i = 0; i < mirror.length(); ++i) {
            if (static_cast<const u8*>(mirror.data())[i] == u8'\n') {
                ++mirrorLines;
            }
        }

        STD_INSIST(inspectorLines == 4u);
        STD_INSIST(mirrorLines == inspectorLines);

        root.setRoot(nullptr);
    }

    // A virtualized list parks its spare row slots outside the viewport. They
    // are not rendered and hold no bound row, so they must stay out of both the
    // dump and the snapshot: a deleted row's label/buttons cannot linger in the
    // accessible tree (and therefore cannot linger in an AT-SPI cache).
    STD_TEST(IgnoredSubtreeStaysOutOfTheMirror) {
        struct Parked: cx::View {
            bool a11yIgnored() const noexcept override {
                return true;
            }
        };

        cx::Page page;

        page.useContext(testRoot().context());
        cx::Label hidden;
        hidden.useContext(testRoot().context());
        cx::Label shown;
        shown.useContext(testRoot().context());
        Parked parked;

        hidden.setText(u8"gone");
        shown.setText(u8"kept");
        parked.addChild(&hidden);
        page.addChild(&parked);
        page.addChild(&shown);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 200.0f});

        STD_INSIST(parked.a11yIgnored());
        STD_INSIST(!shown.a11yIgnored());

        stl::Buffer dump;
        cx::dumpA11yTree(page, dump);
        STD_INSIST(contains(dump, u8"kept"));
        STD_INSIST(!contains(dump, u8"gone"));

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);
        STD_INSIST(snapshot.nodeCount == 2u);
        STD_INSIST(snapshot.nodes[0].role == cx::A11yRole::Page);
        STD_INSIST(snapshot.nodes[1].role == cx::A11yRole::Text);
        STD_INSIST(snapshot.nameOf(1u) == u8"kept");

        root.setRoot(nullptr);
    }

    STD_TEST(MissingKindMapsToUnknown) {
        cx::View plain;

        STD_INSIST(cx::a11yRoleOf(plain) == cx::A11yRole::Unknown);
        STD_INSIST(stl::StringView(cx::a11yRoleName(cx::A11yRole::Unknown)) == u8"unknown");
    }
}
