#include <mol/a11y/a11y.h>
#include <mol/a11y/snapshot.h>
#include <mol/bricks/bricks.h>

#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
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
}

STD_TEST_SUITE(A11yMirror) {
    STD_TEST(RolesNamesBoundsAndFlags) {
        cx::Page page;
        cx::String field;
        cx::Button button;
        cx::Label label;
        cx::Row row;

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
        cx::Button enabled;
        cx::Button disabled;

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

    // The write hook is the app-side half of EditableText/UIA SetValue: it goes
    // through the brick's own setValue(), so the value changes and the tree asks
    // for exactly the frame the write invalidated.
    STD_TEST(AccessibleWriteGoesThroughTheBrick) {
        cx::String field;
        field.setHint(u8"hint");
        field.setValue(u8"before");

        cx::Page page;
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
        cx::Row row;
        cx::Button button;
        cx::Label label;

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
        cx::Label hidden;
        cx::Label shown;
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
