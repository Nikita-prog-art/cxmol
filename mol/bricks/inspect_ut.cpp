// Inline-expectation tests for the M3 inspector half of the brick set: every
// brick reports a stable viewKind(), dumpProps() prints its text/number
// properties in the documented encoding, and the light/dark presets differ in
// colors only (the arranged structure and the tree dump stay identical).
// No golden files, no stored images, no fixture directories.

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/list.h>
#include <mol/bricks/page.h>
#include <mol/bricks/row.h>
#include <mol/bricks/scroll.h>
#include <mol/bricks/string.h>
#include <mol/bricks/theme.h>

#include <mol/mem/mem.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool contains(const Buffer& dump, StringView text) {
        return StringView(dump).search(text) != nullptr;
    }

    size_t offsetOf(const Buffer& dump, StringView text) {
        const u8* found = StringView(dump).search(text);

        return found != nullptr ? static_cast<size_t>(found - StringView(dump).data()) : static_cast<size_t>(-1);
    }

    // The list factory needs a concrete row; the inspector only reads the kind
    // and the bound index, so the test row paints nothing.
    class TestRow final: public cx::ListRow {
    public:
        void bindRow(u32 index) override {
            bound_ = index;
        }

        u32 bound() const noexcept {
            return bound_;
        }

    private:
        u32 bound_ = cx::ListRow::noRow;
    };

    cx::ListRow* makeTestRow(void*, cx::ViewRoot& root) {
        return root.make<TestRow>();
    }
}

STD_TEST_SUITE(MolBricksInspect) {
    // Every brick kind, the text properties and the number properties in one
    // tree; the selectors run in pre-order offsets, so a wrong walk fails even
    // if every token exists somewhere.
    STD_TEST(EveryBrickReportsItsKindAndProperties) {
        cx::Pool mem;
        cx::ViewRoot root;
        auto* page = root.make<cx::Page>();
        auto* row = root.make<cx::Row>();
        auto* button = root.make<cx::Button>();
        auto* field = root.make<cx::String>();
        auto* label = root.make<cx::Label>();
        auto* scroll = root.make<cx::Scroll>();
        auto* list = root.make<cx::List>();

        page->setTitle(u8"Todos");
        button->setLabel(u8"Add");
        field->setValue(u8"draft");
        field->setHint(u8"hint?");
        label->setText(u8"item");
        list->bindRows(mem.atom<u32>(3u));
        list->setRowHeight(10.0f);
        list->setRowFactory(&makeTestRow, nullptr);

        row->addChild(button);
        row->addChild(field);
        row->addChild(label);
        page->addChild(row);
        page->addChild(scroll);
        page->addChild(list);
        root.setRoot(page);
        page->arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});

        Buffer dump;
        cx::dumpViewTree(*page, dump);

        STD_INSIST(contains(dump, u8"page bounds=0,0,400,300 arranged"));
        STD_INSIST(contains(dump, u8"title=\"Todos\""));
        STD_INSIST(contains(dump, u8"button bounds="));
        STD_INSIST(contains(dump, u8"label=\"Add\""));
        STD_INSIST(contains(dump, u8"string bounds="));
        STD_INSIST(contains(dump, u8"value=\"draft\" hint=\"hint?\""));
        STD_INSIST(contains(dump, u8"label bounds="));
        STD_INSIST(contains(dump, u8"text=\"item\""));
        STD_INSIST(contains(dump, u8"row bounds="));
        STD_INSIST(contains(dump, u8"scroll bounds="));
        STD_INSIST(contains(dump, u8"list bounds="));
        STD_INSIST(contains(dump, u8"rows=3 rowHeight=10.00"));

        // Three rows exist, so the virtualized list dumps three list-row nodes.
        STD_INSIST(contains(dump, u8"list-row bounds="));
        STD_INSIST(contains(dump, u8"row=0"));
        STD_INSIST(contains(dump, u8"row=1"));
        STD_INSIST(contains(dump, u8"row=2"));

        // Pre-order: page, row, its three children, then scroll, list, rows.
        STD_INSIST(offsetOf(dump, u8"page bounds=") < offsetOf(dump, u8"row bounds="));
        STD_INSIST(offsetOf(dump, u8"row bounds=") < offsetOf(dump, u8"button bounds="));
        STD_INSIST(offsetOf(dump, u8"button bounds=") < offsetOf(dump, u8"string bounds="));
        STD_INSIST(offsetOf(dump, u8"string bounds=") < offsetOf(dump, u8"label bounds="));
        STD_INSIST(offsetOf(dump, u8"label bounds=") < offsetOf(dump, u8"scroll bounds="));
        STD_INSIST(offsetOf(dump, u8"scroll bounds=") < offsetOf(dump, u8"list bounds="));
        STD_INSIST(offsetOf(dump, u8"list bounds=") < offsetOf(dump, u8"list-row bounds="));

        // Deterministic across calls and free of addresses.
        Buffer again;
        cx::dumpViewTree(*page, again);
        STD_INSIST(StringView(dump) == StringView(again));
        STD_INSIST(!contains(dump, u8"0x"));
    }

    // The dark preset changes the rendered page color; the arranged geometry and
    // the dump (which carries structure/props, never colors) are identical.
    STD_TEST(DarkThemeChangesThePageColourButNotTheStructure) {
        cx::ViewRoot root;
        auto* page = root.make<cx::Page>();

        page->setTitle(u8"Todos");
        root.setRoot(page);
        page->arrange(cx::Rect{0.0f, 0.0f, 120.0f, 80.0f});

        root.setTheme(cx::ThemeKind::Light);
        STD_INSIST(root.themeKind() == cx::ThemeKind::Light);

        cx::DrawList lightList;
        STD_INSIST(root.paint(lightList));

        Buffer lightPaint;
        lightList.toText(lightPaint);
        STD_INSIST(contains(lightPaint, u8"rect 0.00 0.00 120.00 80.00 rgba(245,246,250,255)"));

        // Both dumps are taken on a settled (clean) tree: the theme changes no
        // node, so even the flags are identical.
        Buffer lightDump;
        cx::dumpViewTree(*page, lightDump);

        root.setTheme(cx::ThemeKind::Dark);
        STD_INSIST(root.themeKind() == cx::ThemeKind::Dark);

        Buffer darkDump;
        cx::dumpViewTree(*page, darkDump);
        STD_INSIST(StringView(lightDump) == StringView(darkDump));
        STD_INSIST(contains(darkDump, u8"arranged children=0"));
        STD_INSIST(!contains(darkDump, u8"dirty"));

        // A theme switch does not invalidate on its own; the caller does.
        root.invalidate();

        cx::DrawList darkList;
        STD_INSIST(root.paint(darkList));

        Buffer darkPaint;
        darkList.toText(darkPaint);
        STD_INSIST(contains(darkPaint, u8"rect 0.00 0.00 120.00 80.00 rgba(18,20,26,255)"));
        STD_INSIST(!(StringView(lightPaint) == StringView(darkPaint)));

        // Same token names, same geometry: only the colors differ between the
        // two presets, so switching never relayouts a tree.
        STD_INSIST(cx::lightTheme().padding == cx::darkTheme().padding);
        STD_INSIST(cx::lightTheme().gap == cx::darkTheme().gap);
        STD_INSIST(cx::lightTheme().radius == cx::darkTheme().radius);
        STD_INSIST(cx::lightTheme().pageBackground != cx::darkTheme().pageBackground);

    }
}
