#include <mol/a11y/a11y.h>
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

        STD_INSIST(contains(dump, u8"page \"Todos\""));
        STD_INSIST(contains(dump, u8"button \"Add\""));
        STD_INSIST(contains(dump, u8"text \"Row text\""));
        STD_INSIST(contains(dump, u8"textfield \"\""));
        STD_INSIST(contains(dump, u8"row \"\""));
        STD_INSIST(contains(dump, u8"children=1"));

        STD_INSIST(field.focus());
        stl::Buffer focusedDump;
        cx::dumpA11yTree(page, focusedDump);
        STD_INSIST(contains(focusedDump, u8"textfield \"\" bounds="));
        STD_INSIST(contains(focusedDump, u8"focused=1"));

        stl::Buffer again;
        cx::dumpA11yTree(page, again);
        STD_INSIST(again.length() == focusedDump.length());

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

    STD_TEST(MissingKindMapsToUnknown) {
        cx::View plain;

        STD_INSIST(cx::a11yRoleOf(plain) == cx::A11yRole::Unknown);
        STD_INSIST(stl::StringView(cx::a11yRoleName(cx::A11yRole::Unknown)) == u8"unknown");
    }
}
