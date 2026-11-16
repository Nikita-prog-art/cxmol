// The codegen acceptance for mol/bricks: a `.view.tree` compiled by molc into
// `gen/BricksTree.view.h`, deriving from bricks and bound through the generated
// `bind()` only (there is no hand-written wiring in this file). The tree is
// literal-only at the root; the child bindings (`rows?`, `submit?`) need the
// hand-written `BricksTreeRoot` base declared in tests/tree_base.h.

#include <mol/bricks/tests/tree_base.h>

#include <gen/BricksTree.view.h>

#include <mol/bricks/list.h>
#include <mol/bricks/page.h>
#include <mol/bricks/string.h>
#include <mol/layout/layout.h>
#include <mol/mem/mem.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    // The generated class owns the child wiring; the app only overrides the
    // action peer, exactly like a hand-written component would.
    class CountingBricksTree final: public BricksTree {
    public:
        int adds = 0;

        void addRow() override {
            ++adds;
        }
    };

    bool containsText(const Buffer& dump, StringView text) {
        return StringView(dump).search(text) != nullptr;
    }
}

STD_TEST_SUITE(BricksTreeCodegen) {
    STD_TEST(GeneratedBindCreatesBrickChildrenAndWiresLiterals) {
        cx::ViewRoot root;
        auto* tree = root.make<CountingBricksTree>();

        root.setRoot(tree);

        // `bind()` created both children through the root's pool and added them.
        STD_INSIST(tree->childCount() == 2);
        STD_INSIST(tree->input() != nullptr);
        STD_INSIST(tree->list() != nullptr);
        STD_INSIST(tree->input()->parent() == tree);
        STD_INSIST(tree->list()->parent() == tree);

        // Literal properties, including the inherited View padding through the
        // Page property spelling.
        STD_INSIST(tree->Title() == StringView(u8"Bricks fixture"));
        STD_INSIST(tree->Padding() == 8.0f);
        STD_INSIST(tree->padding() == 8.0f);
        STD_INSIST(tree->Gap() == 4.0f);
        STD_INSIST(tree->input()->Hint() == StringView(u8"Type a name"));
        STD_INSIST(tree->list()->RowHeight() == 20.0f);

        // The localized `@ \Text` values came through the generated catalog.
        STD_INSIST(cx::tr(StringView(u8"BricksTree.title")) == StringView(u8"Bricks fixture"));
        STD_INSIST(cx::tr(StringView(u8"BricksTree.input.hint")) == StringView(u8"Type a name"));
    }

    STD_TEST(GeneratedBindWiresTheMemAndTheActionPeer) {
        cx::ViewRoot root;
        auto* tree = root.make<CountingBricksTree>();

        root.setRoot(tree);

        // A `<=>` binding needs the owner property before bind() re-wires it.
        cx::Pool mem;
        auto* rows = mem.atom<u32>(7);
        tree->bindRows(rows);

        // Idempotent rebind: no new children, the Mem reaches the list.
        tree->bind();
        STD_INSIST(tree->childCount() == 2);
        STD_INSIST(tree->list()->RowsMem() == rows);
        STD_INSIST(tree->list()->rowCount() == 7u);

        // `submit? => addRow` is wired through actionOf(); the derived override
        // receives the call.
        tree->input()->invokeSubmit();
        STD_INSIST(tree->adds == 1);
        tree->input()->invokeSubmit();
        STD_INSIST(tree->adds == 2);

        // The bound row count drives the list's virtual content height.
        tree->arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});
        STD_INSIST(tree->list()->bounds().h > 0.0f);
        STD_INSIST(tree->list()->contentSize().h == 7.0f * 20.0f);

        rows->set(3u);
        tree->arrange(cx::Rect{0.0f, 0.0f, 320.0f, 240.0f});
        STD_INSIST(tree->list()->rowCount() == 3u);
        STD_INSIST(tree->list()->contentSize().h == 60.0f);
    }

    STD_TEST(GeneratedTreePaintsTheBrickScene) {
        cx::ViewRoot root;
        auto* tree = root.make<CountingBricksTree>();

        root.setRoot(tree);

        cx::DrawList list;
        STD_INSIST(root.paint(list));
        STD_INSIST(!list.empty());

        Buffer dump;
        list.toText(dump);

        // Page background + title through bricksTextBackend(), and the hint of
        // the empty string field.
        STD_INSIST(containsText(dump, u8"Bricks fixture"));
        STD_INSIST(containsText(dump, u8"Type a name"));
        STD_INSIST(containsText(dump, u8"drawlist "));

        // The page background is the first command (the tree order is stable).
        STD_INSIST(list.commands().length() > 2);
        STD_INSIST(list.commands()[0].kind == cx::DrawCommandKind::Rect);

        // Painting twice without a change is a clean frame: nothing new.
        STD_INSIST(!root.paint(list));
        STD_INSIST(!root.frameNeeded());
    }
}
