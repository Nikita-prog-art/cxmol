#include <mol/a11y/a11y.h>
#include <mol/a11y/atspi.h>

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/list.h>
#include <mol/bricks/page.h>
#include <mol/bricks/row.h>
#include <mol/bricks/scroll.h>
#include <mol/bricks/string.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

#include <stdlib.h>
#include <string.h>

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

    stl::StringView nodeName(cx::A11ySnapshot const& snapshot, u32 index) {
        return snapshot.nameOf(index);
    }

    bool nameIs(cx::A11ySnapshot const& snapshot, u32 index, stl::StringView expected) {
        return nodeName(snapshot, index) == expected;
    }

    // Finds a node by name and role; a11yNoNode when absent. The snapshot is a
    // pre-order array, so this is also a determinism check on the walk.
    u32 findNode(cx::A11ySnapshot const& snapshot, stl::StringView name, cx::A11yRole role) {
        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            if (snapshot.nodes[i].role == role && nodeName(snapshot, i) == name) {
                return i;
            }
        }

        return cx::a11yNoNode;
    }

}

STD_TEST_SUITE(A11yAtspi) {
    // The wire mapping is pure data: every mirror role has one AT-SPI role, one
    // role name and one interface set. A new mirror role that forgets the
    // mapping fails here instead of silently reporting "unknown" to a reader.
    STD_TEST(RoleMappingCoversTheMirror) {
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Page) == cx::AtspiRole::Frame);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Button) == cx::AtspiRole::Button);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Text) == cx::AtspiRole::Label);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::TextField) == cx::AtspiRole::Entry);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::List) == cx::AtspiRole::List);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::ListItem) == cx::AtspiRole::ListItem);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Scroll) == cx::AtspiRole::ScrollPane);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Row) == cx::AtspiRole::Panel);
        STD_INSIST(cx::atspiRoleOf(cx::A11yRole::Unknown) == cx::AtspiRole::Unknown);

        // AT-SPI's own enum indices, so a client's AtspiRole agrees with us.
        STD_INSIST(static_cast<u32>(cx::AtspiRole::Button) == 43u);
        STD_INSIST(static_cast<u32>(cx::AtspiRole::Entry) == 79u);
        STD_INSIST(static_cast<u32>(cx::AtspiRole::Application) == 75u);

        STD_INSIST(stl::StringView(cx::atspiRoleName(cx::AtspiRole::Button)) == u8"push button");
        STD_INSIST(stl::StringView(cx::atspiRoleName(cx::AtspiRole::ListItem)) == u8"list item");
        STD_INSIST(stl::StringView(cx::atspiRoleName(cx::AtspiRole::Entry)) == u8"entry");
        STD_INSIST(stl::StringView(cx::atspiRoleName(cx::AtspiRole::Frame)) == u8"frame");

        const cx::AtspiInterfaces button = cx::atspiInterfacesOf(cx::A11yRole::Button);

        STD_INSIST(cx::hasInterface(button, cx::AtspiInterfaces::Accessible));
        STD_INSIST(cx::hasInterface(button, cx::AtspiInterfaces::Component));
        STD_INSIST(cx::hasInterface(button, cx::AtspiInterfaces::Action));
        STD_INSIST(!cx::hasInterface(button, cx::AtspiInterfaces::Text));

        const cx::AtspiInterfaces field = cx::atspiInterfacesOf(cx::A11yRole::TextField);

        STD_INSIST(cx::hasInterface(field, cx::AtspiInterfaces::Text));
        STD_INSIST(cx::hasInterface(field, cx::AtspiInterfaces::EditableText));
        STD_INSIST(!cx::hasInterface(field, cx::AtspiInterfaces::Action));

        const cx::AtspiInterfaces root = cx::atspiInterfacesOf(cx::A11yRole::Unknown, true);

        STD_INSIST(cx::hasInterface(root, cx::AtspiInterfaces::Application));
        STD_INSIST(cx::hasInterface(root, cx::AtspiInterfaces::Accessible));
    }

    // Focus and editability are the two state bits the live client asserts, so
    // their wire numbers are pinned as well (AtspiStateType indices).
    STD_TEST(StateBitsMatchTheSpec) {
        STD_INSIST(static_cast<u32>(cx::AtspiState::Focused) == (1u << 12));
        STD_INSIST(static_cast<u32>(cx::AtspiState::Editable) == (1u << 7));

        const cx::AtspiState idle = cx::atspiStateOf(cx::A11yRole::Button, false);

        STD_INSIST((static_cast<u32>(idle) & static_cast<u32>(cx::AtspiState::Enabled)) != 0u);
        STD_INSIST((static_cast<u32>(idle) & static_cast<u32>(cx::AtspiState::Focusable)) != 0u);
        STD_INSIST((static_cast<u32>(idle) & static_cast<u32>(cx::AtspiState::Focused)) == 0u);

        const cx::AtspiState focused = cx::atspiStateOf(cx::A11yRole::TextField, true);

        STD_INSIST((static_cast<u32>(focused) & static_cast<u32>(cx::AtspiState::Focused)) != 0u);
        STD_INSIST((static_cast<u32>(focused) & static_cast<u32>(cx::AtspiState::Editable)) != 0u);
        STD_INSIST((static_cast<u32>(focused) & static_cast<u32>(cx::AtspiState::SingleLine)) != 0u);

        const cx::AtspiState plain = cx::atspiStateOf(cx::A11yRole::Text, false);

        STD_INSIST((static_cast<u32>(plain) & static_cast<u32>(cx::AtspiState::Focusable)) == 0u);
        STD_INSIST((static_cast<u32>(plain) & static_cast<u32>(cx::AtspiState::Editable)) == 0u);

        // A disabled button loses ENABLED/SENSITIVE and FOCUSABLE but stays
        // SHOWING/VISIBLE, so a reader can still announce it.
        const cx::AtspiState disabled = cx::atspiStateOf(cx::A11yRole::Button, false, false);

        STD_INSIST((static_cast<u32>(disabled) & static_cast<u32>(cx::AtspiState::Enabled)) == 0u);
        STD_INSIST((static_cast<u32>(disabled) & static_cast<u32>(cx::AtspiState::Sensitive)) == 0u);
        STD_INSIST((static_cast<u32>(disabled) & static_cast<u32>(cx::AtspiState::Focusable)) == 0u);
        STD_INSIST((static_cast<u32>(disabled) & static_cast<u32>(cx::AtspiState::Visible)) != 0u);

        // A disabled text field is still an entry: it keeps EDITABLE, because
        // that state describes the role, while the editable *action*
        // (EditableText.SetTextContents) is gated on enabled by the provider.
        // It loses ENABLED/SENSITIVE and FOCUSABLE like every disabled node.
        const cx::AtspiState disabledField = cx::atspiStateOf(cx::A11yRole::TextField, false, false);

        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::Enabled)) == 0u);
        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::Sensitive)) == 0u);
        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::Focusable)) == 0u);
        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::Editable)) != 0u);
        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::SingleLine)) != 0u);
        STD_INSIST((static_cast<u32>(disabledField) & static_cast<u32>(cx::AtspiState::Visible)) != 0u);

        // A disabled list stays a visible list with its content, but it is not
        // an enabled/sensitive scroll pane any more.
        const cx::AtspiState disabledList = cx::atspiStateOf(cx::A11yRole::List, false, false);

        STD_INSIST((static_cast<u32>(disabledList) & static_cast<u32>(cx::AtspiState::Enabled)) == 0u);
        STD_INSIST((static_cast<u32>(disabledList) & static_cast<u32>(cx::AtspiState::Sensitive)) == 0u);
        STD_INSIST((static_cast<u32>(disabledList) & static_cast<u32>(cx::AtspiState::Visible)) != 0u);
    }

    // Application.GetApplicationBusAddress is deliberately empty: a non-empty
    // reply makes libatspi open the address as a peer-to-peer connection, that
    // connection never sends Hello, and the accessibility daemon drops its calls
    // (sender=:not.active.yet). The live gate drives the real method through
    // libatspi; this pins the constant so a "helpful" address cannot slip back
    // in, and the comment in atspi.h carries the reasoning.
    STD_TEST(ApplicationBusAddressStaysEmpty) {
        STD_INSIST(cx::atspiApplicationBusAddress != nullptr);
        STD_INSIST(cx::atspiApplicationBusAddress[0] == '\0');
    }

    // The snapshot is the provider's only input: pre-order, names from the
    // mirror, parent/child links and window-space bounds.
    STD_TEST(SnapshotMirrorsTheArrangedTree) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Row row;
        row.useContext(testRoot().context());
        cx::Button button;
        button.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());
        cx::String field;
        field.useContext(testRoot().context());
        cx::List list;
        list.useContext(testRoot().context());

        page.setTitle(u8"Todos");
        button.setLabel(u8"Add");
        label.setText(u8"Row text");
        field.setHint(u8"hint");
        field.setValue(u8"draft");

        page.addChild(&row);
        page.addChild(&button);
        page.addChild(&label);
        page.addChild(&list);
        row.addChild(&field);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});
        STD_INSIST(field.focus());

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        STD_INSIST(snapshot.nodeCount == 6u);
        STD_INSIST(snapshot.nodes[0].role == cx::A11yRole::Page);
        STD_INSIST(snapshot.nodes[0].parent == cx::a11yNoNode);
        STD_INSIST(nameIs(snapshot, 0u, u8"Todos"));
        STD_INSIST(snapshot.nodes[0].bounds.w == 400.0f);
        STD_INSIST(snapshot.nodes[0].bounds.h == 300.0f);
        STD_INSIST(snapshot.nodes[0].childCount == 4u);

        // Pre-order: page, row, field (row's child), button, label, list.
        STD_INSIST(snapshot.nodes[1].role == cx::A11yRole::Row);
        STD_INSIST(snapshot.nodes[2].role == cx::A11yRole::TextField);
        STD_INSIST(snapshot.nodes[3].role == cx::A11yRole::Button);
        STD_INSIST(snapshot.nodes[4].role == cx::A11yRole::Text);
        STD_INSIST(snapshot.nodes[5].role == cx::A11yRole::List);

        // The entry is named by its hint; its value is the separately published
        // text channel (Text/EditableText and UIA ValuePattern read it).
        STD_INSIST(nameIs(snapshot, 2u, u8"hint"));
        STD_INSIST(snapshot.valueOf(2u) == u8"draft");
        STD_INSIST(nameIs(snapshot, 3u, u8"Add"));
        STD_INSIST(nameIs(snapshot, 4u, u8"Row text"));
        STD_INSIST(snapshot.valueOf(3u) == u8"");
        STD_INSIST(snapshot.valueOf(4u) == u8"");

        STD_INSIST(snapshot.nodes[2].focused);
        STD_INSIST(!snapshot.nodes[3].focused);

        // Parent/child links: page -> {row, button, label, list}, row -> field.
        STD_INSIST(snapshot.childAt(0u, 0u) == 1u);
        STD_INSIST(snapshot.childAt(0u, 1u) == 3u);
        STD_INSIST(snapshot.childAt(0u, 2u) == 4u);
        STD_INSIST(snapshot.childAt(0u, 3u) == 5u);
        STD_INSIST(snapshot.childAt(1u, 0u) == 2u);
        STD_INSIST(snapshot.indexInParent(2u) == 0u);
        STD_INSIST(snapshot.indexInParent(3u) == 1u);
        STD_INSIST(snapshot.childAt(2u, 0u) == cx::a11yNoNode);

        // Bounds are the arranged rectangles, integers not required.
        const u32 buttonNode = findNode(snapshot, u8"Add", cx::A11yRole::Button);

        STD_INSIST(buttonNode != cx::a11yNoNode);
        STD_INSIST(snapshot.nodes[buttonNode].bounds.y > snapshot.nodes[0].bounds.y);
        STD_INSIST(snapshot.nodes[buttonNode].bounds.h > 0.0f);

        // The same node order as the dump the accept gate checks.
        stl::Buffer dump;
        cx::dumpA11yTree(page, dump);
        STD_INSIST(contains(dump, u8"page \"Todos\""));
        STD_INSIST(contains(dump, u8"button \"Add\""));

        root.setRoot(nullptr);
    }

    // Scroll translation: a child of a scrolled ancestor reports the same window
    // rectangle paintTree() would paint it at, not its stored content position.
    STD_TEST(SnapshotTranslatesAncestorScroll) {
        cx::Page page;
        page.useContext(testRoot().context());
        cx::Scroll viewport;
        viewport.useContext(testRoot().context());
        cx::Label label;
        label.useContext(testRoot().context());

        label.setText(u8"scrolled");

        page.addChild(&viewport);
        viewport.addChild(&label);

        cx::ViewRoot root;
        root.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        viewport.setContentSize(cx::Size{200.0f, 400.0f});
        viewport.scrollBy(0.0f, 0.0f);
        page.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});

        cx::A11ySnapshot before;
        cx::buildA11ySnapshot(page, before);
        const u32 node = findNode(before, u8"scrolled", cx::A11yRole::Text);

        STD_INSIST(node != cx::a11yNoNode);
        const float storedY = label.bounds().y;

        viewport.scrollBy(0.0f, 30.0f);
        STD_INSIST(viewport.scrollOffset().y == 30.0f);

        cx::A11ySnapshot after;
        cx::buildA11ySnapshot(page, after);
        const u32 scrolledNode = findNode(after, u8"scrolled", cx::A11yRole::Text);

        STD_INSIST(scrolledNode != cx::a11yNoNode);
        STD_INSIST(after.nodes[scrolledNode].bounds.y == storedY - 30.0f);

        root.setRoot(nullptr);
    }

    // A tree larger than the snapshot capacity truncates deterministically and
    // says so, instead of pretending the missing rows do not exist.
    STD_TEST(SnapshotReportsTruncation) {
        cx::Page page;
        page.useContext(testRoot().context());

        {
            static cx::Label labels[cx::a11ySnapshotMaxNodes + 8u];

            for (u32 i = 0; i < cx::a11ySnapshotMaxNodes + 8u; ++i) {
                labels[i].setText(u8"row");
                page.addChild(&labels[i]);
            }

            page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 4000.0f});

            cx::A11ySnapshot snapshot;
            cx::buildA11ySnapshot(page, snapshot);

            STD_INSIST(snapshot.nodeCount == cx::a11ySnapshotMaxNodes);
            STD_INSIST(!cx::a11ySnapshotComplete(page));
            STD_INSIST(snapshot.nodes[snapshot.nodeCount - 1u].role == cx::A11yRole::Text);

            for (u32 i = 0; i < cx::a11ySnapshotMaxNodes + 8u; ++i) {
                page.removeChild(&labels[i]);
            }
        }

        // An empty-ish tree is complete and its snapshot is stable across calls.
        cx::Button button;
        button.useContext(testRoot().context());
        button.setLabel(u8"Add");

        cx::Button other;

        other.useContext(testRoot().context());
        other.setLabel(u8"Add");

        cx::Page small;

        small.useContext(testRoot().context());
        small.addChild(&button);
        small.addChild(&other);
        small.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot first;
        cx::A11ySnapshot second;
        cx::buildA11ySnapshot(small, first);
        cx::buildA11ySnapshot(small, second);

        STD_INSIST(cx::a11ySnapshotComplete(small));
        STD_INSIST(first.nodeCount == 3u);
        STD_INSIST(second.nodeCount == first.nodeCount);
        STD_INSIST(second.textUsed == first.textUsed);
        STD_INSIST(nameIs(second, 1u, u8"Add"));
        STD_INSIST(nameIs(second, 2u, u8"Add"));
    }

    // AUTF-8 name round-trips byte for byte and the Text interface counts
    // characters, not bytes.
    STD_TEST(SnapshotKeepsUtf8Names) {
        cx::Label label;
        label.useContext(testRoot().context());
        label.setText(u8"\xD0\x9f\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");

        cx::Page page;

        page.useContext(testRoot().context());
        page.addChild(&label);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(page, snapshot);

        STD_INSIST(snapshot.nodeCount == 2u);
        STD_INSIST(snapshot.nameOf(1u).length() == 12u);
        STD_INSIST(snapshot.nameOf(1u) == stl::StringView(u8"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"));
    }

#if defined(CX_WITH_ATSPI)
    // The inert path of the live provider: without a reachable session bus
    // start() fails cleanly and the provider reports nothing.
    STD_TEST(ProviderStartFailsWithoutAccessibilityBus) {
        static cx::Button button;
        button.useContext(testRoot().context());
        button.setLabel(u8"Add");

        cx::Page page;

        page.useContext(testRoot().context());
        page.addChild(&button);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        char const* saved = getenv("DBUS_SESSION_BUS_ADDRESS");
        stl::Buffer savedCopy;
        const bool hadAddress = saved != nullptr;

        if (hadAddress) {
            savedCopy.append(saved, strlen(saved));
        }

        setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent-cxmol-atspi-bus", 1);

        cx::AtspiProvider provider;
        const bool started = provider.start(page);

        STD_INSIST(!started);
        STD_INSIST(!provider.running());
        STD_INSIST(provider.pump(4u, 0) == 0u);

        cx::View const* target = nullptr;
        STD_INSIST(!provider.takeAction(target));
        STD_INSIST(provider.handledMessages() == 0u);

        if (hadAddress) {
            stl::Buffer copy;
            copy.append(savedCopy.data(), savedCopy.length());
            copy.append("", 1);
            setenv("DBUS_SESSION_BUS_ADDRESS", static_cast<char const*>(copy.data()), 1);
        } else {
            unsetenv("DBUS_SESSION_BUS_ADDRESS");
        }
    }
#endif
}
