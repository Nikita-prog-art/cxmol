// Inline-expectation tests for the M1 todo slice: the generated tree, add
// through the UI (typing + submit and typing + Add), toggle, delete,
// virtualization with the model, idle frames, determinism and a small bench
// smoke run. Frames are the production cx::Frame counters inside ViewRoot, and
// every expectation is computed in the test: no golden files, no images.

#include <app/todo/todo_base.h>
#include <app/todo/todo_bench.h>
#include <app/todo/todo_harness.h>
#include <app/todo/todo_list.h>
#include <app/todo/todo_model.h>

#include <mol/bricks/bricks.h>
#include <mol/bricks/label.h>
#include <mol/frame/frame.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/fmt.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool containsText(const Buffer& dump, StringView text) {
        return StringView(dump).search(text) != nullptr;
    }

    // Types a draft into the focused input and submits it with its peer.
    void addWithSubmit(TodoHarness& harness, StringView text) {
        harness.click(harness.scene().screenCenter(harness.app().Input()));
        harness.pump();

        harness.typeText(text);
        harness.pump();

        harness.key(cx::Key::Enter);
        harness.pump();
    }

    // The row slot bound to `index`, or null.
    TodoRow* findRow(TodoHarness& harness, u32 index) {
        for (u32 slot = 0; slot < harness.app().Items()->createdRows(); ++slot) {
            TodoRow* row = harness.scene().rowView(slot);

            if (row != nullptr && row->rowIndex() == index) {
                return row;
            }
        }

        return nullptr;
    }

    bool idlePreconditionsHold(cx::ViewRoot& root) {
        return !root.frameNeeded() && !root.dirty() && root.frame().pending() == 0u && root.frame().nextDeadline() == cx::foreverUs;
    }
}

STD_TEST_SUITE(AppTodo) {
    // The generated bind() creates the Input/Add/Items children and wires the
    // Rows Mem into the list; the tree literals come through the catalog and
    // the list gets the model through the setter, not a hand-written bind().
    STD_TEST(GeneratedBindCreatesTheTreeAndBindsRows) {
        TodoHarness harness;
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        STD_INSIST(root.root() == &app);
        STD_INSIST(app.childCount() == 3u);
        STD_INSIST(app.Input() != nullptr);
        STD_INSIST(app.Add() != nullptr);
        STD_INSIST(app.Items() != nullptr);
        STD_INSIST(app.Input()->parent() == &app);
        STD_INSIST(app.Add()->parent() == &app);
        STD_INSIST(app.Items()->parent() == &app);

        // Localized literals from the generated catalog.
        STD_INSIST(app.Title() == StringView(u8"Todos"));
        STD_INSIST(app.Input()->Hint() == StringView(u8"What needs doing?"));
        STD_INSIST(app.Add()->Label() == StringView(u8"Add"));

        // `rows? <=> Rows`: the base's Mem is the one bound into the list, and
        // it is the model's row-count Mem.
        STD_INSIST(app.RowsMem() == model.rowsMem());
        STD_INSIST(app.Items()->RowsMem() == model.rowsMem());
        STD_INSIST(app.Items()->rowCount() == 0u);
        STD_INSIST(app.Items()->model() == &model);

        // The warm-up paint is exactly one frame and the tree is settled.
        STD_INSIST(root.frame().frames() == 1u);
        STD_INSIST(idlePreconditionsHold(root));
    }

    // Gate: type a phrase and press Enter (the generated `submit?` peer) ->
    // one model row, the draft cleared, the row text painted.
    STD_TEST(TypingAndSubmittingAddsAPaintedRow) {
        TodoHarness harness;
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        const u64 allocBase = model.memPool().allocations();
        const u64 revisionBase = model.revision();

        harness.click(harness.scene().screenCenter(app.Input()));
        harness.pump();
        STD_INSIST(root.focused() == app.Input());

        harness.typeText(u8"buy milk");
        harness.pump();
        STD_INSIST(app.Input()->Value() == StringView(u8"buy milk"));

        harness.key(cx::Key::Enter);
        harness.pump();

        STD_INSIST(model.count() == 1u);
        STD_INSIST(model.text(0) == StringView(u8"buy milk"));
        STD_INSIST(model.rowsMem()->get() == 1u);
        STD_INSIST(model.revision() == revisionBase + 1u);
        STD_INSIST(model.id(0) != 0u);
        STD_INSIST(app.Input()->Value().empty());

        // The row count and text reach the viewport and the display list.
        STD_INSIST(app.Items()->visibleRows() == 1u);
        STD_INSIST(findRow(harness, 0u) != nullptr);

        Buffer dump;
        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"buy milk\""));

        // One submit is one painted frame and allocates nothing from the pool.
        STD_INSIST(model.memPool().allocations() == allocBase);
        STD_INSIST(!root.frameNeeded());
    }

    // The Add button goes through the same generated `click?` peer: type a
    // draft, click Add, one row appears; clicking Add with an empty draft does
    // not add a second row.
    STD_TEST(AddButtonAddsTheDraftAndRejectsAnEmptyOne) {
        TodoHarness harness;
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();

        harness.click(harness.scene().screenCenter(app.Input()));
        harness.pump();

        harness.typeText(u8"call bob");
        harness.pump();

        const u64 framesBase = harness.scene().viewRoot().frame().frames();

        harness.click(harness.scene().screenCenter(app.Add()));
        const u64 presents = harness.pump();

        STD_INSIST(model.count() == 1u);
        STD_INSIST(model.text(0) == StringView(u8"call bob"));
        STD_INSIST(app.Input()->Value().empty());
        STD_INSIST(presents >= 1u && presents <= 2u);
        STD_INSIST(harness.scene().viewRoot().frame().frames() - framesBase <= 2u);

        Buffer dump;
        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"call bob\""));

        // An empty draft is rejected: no row, no revision bump, no frame (the
        // click still focuses the button, so only the focus change paints).
        const u64 revision = model.revision();

        harness.click(harness.scene().screenCenter(app.Add()));
        harness.pump();

        STD_INSIST(model.count() == 1u);
        STD_INSIST(model.revision() == revision);
    }

    // Gate: the row's toggle button flips the model state, the label ("done" ->
    // "undo") and the text tone, in one frame.
    STD_TEST(ToggleChangesToneLabelAndModelState) {
        TodoHarness harness;
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        addWithSubmit(harness, u8"toggle me");
        STD_INSIST(model.count() == 1u);
        STD_INSIST(!model.done(0u));

        TodoRow* row = findRow(harness, 0u);

        STD_INSIST(row != nullptr);
        STD_INSIST(row->textLabel() != nullptr);
        STD_INSIST(row->toggleButton() != nullptr);
        STD_INSIST(row->deleteButton() != nullptr);
        STD_INSIST(row->toggleButton()->Label() == StringView(u8"done"));
        STD_INSIST(!row->textLabel()->Muted());

        const u64 framesBase = root.frame().frames();

        harness.click(harness.scene().screenCenter(row->toggleButton()));
        const u64 presents = harness.pump();

        STD_INSIST(model.done(0u));
        STD_INSIST(model.revision() >= 2u);
        STD_INSIST(row->toggleButton()->Label() == StringView(u8"undo"));
        STD_INSIST(row->textLabel()->Muted());
        STD_INSIST(presents >= 1u && presents <= 2u);
        STD_INSIST(root.frame().frames() - framesBase <= 2u);

        Buffer dump;
        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"undo\""));
        STD_INSIST(containsText(dump, u8"\"toggle me\""));

        // Clicking again returns to the open state and the "done" label.
        harness.click(harness.scene().screenCenter(row->toggleButton()));
        harness.pump();

        STD_INSIST(!model.done(0u));
        STD_INSIST(row->toggleButton()->Label() == StringView(u8"done"));
        STD_INSIST(!row->textLabel()->Muted());
    }

    // Gate: the delete button removes the model row; the list rebinds what
    // remains in the same interaction.
    STD_TEST(DeleteRemovesTheRow) {
        TodoHarness harness;
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        addWithSubmit(harness, u8"first");
        addWithSubmit(harness, u8"second");
        STD_INSIST(model.count() == 2u);
        STD_INSIST(model.rowsMem()->get() == 2u);

        const u32 firstId = model.id(0u);
        const u32 secondId = model.id(1u);

        TodoRow* row = findRow(harness, 0u);

        STD_INSIST(row != nullptr);

        const u64 framesBase = root.frame().frames();

        harness.click(harness.scene().screenCenter(row->deleteButton()));
        const u64 presents = harness.pump();

        STD_INSIST(model.count() == 1u);
        STD_INSIST(model.text(0) == StringView(u8"second"));
        STD_INSIST(model.id(0) == secondId);
        STD_INSIST(model.id(0) != firstId);
        STD_INSIST(model.rowsMem()->get() == 1u);
        STD_INSIST(harness.app().Items()->visibleRows() == 1u);
        STD_INSIST(presents >= 1u && presents <= 2u);
        STD_INSIST(root.frame().frames() - framesBase <= 2u);

        // The surviving row is rebound to the shifted item: no stale text is
        // painted (the List's own index rule cannot see the shift).
        TodoRow* survivor = findRow(harness, 0u);

        STD_INSIST(survivor != nullptr);
        STD_INSIST(survivor->textLabel()->Text() == StringView(u8"second"));

        Buffer dump;
        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"second\""));
        STD_INSIST(!containsText(dump, u8"\"first\""));
    }

    // Gate: virtualization with the real model. Ten thousand rows, a handful of
    // row views, only the visible indices bound and painted, content height
    // from the model, and scrolling to the end shows the last row without
    // creating a view.
    STD_TEST(ListVirtualizesTheModel) {
        TodoHarness harness(cx::Size{400.0f, 300.0f}, 10'000u);
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();
        TodoList& list = *harness.app().Items();

        for (u32 i = 0; i < 10'000u; ++i) {
            u8 digits[16];
            u8* end = static_cast<u8*>(stl::formatU64Base10(i, digits));
            u8 text[16];
            const u8 prefix[5] = {u8'i', u8't', u8'e', u8'm', u8' '};

            for (u32 k = 0; k < 5; ++k) {
                text[k] = prefix[k];
            }

            const size_t digitsLength = static_cast<size_t>(end - digits);

            for (size_t k = 0; k < digitsLength; ++k) {
                text[5 + k] = digits[k];
            }

            model.add(cx::StringView(text, 5 + digitsLength));
        }

        const u64 allocBase = model.memPool().allocations();

        root.invalidate();
        harness.pump();

        STD_INSIST(model.count() == 10'000u);
        STD_INSIST(list.rowCount() == 10'000u);
        STD_INSIST(list.contentSize().h == 440'000.0f);
        STD_INSIST(list.scrollable());

        // The pool holds the visible window plus at most one spare slot.
        const u32 created = list.createdRows();
        const u32 visible = list.visibleRows();

        STD_INSIST(visible > 0u);
        STD_INSIST(created <= visible + 2u);
        STD_INSIST(created >= visible);
        STD_INSIST(created <= 12u);

        // Exactly the visible slots are bound to consecutive model indices; the
        // spare slots are parked.
        for (u32 slot = 0; slot < created; ++slot) {
            TodoRow* row = harness.scene().rowView(slot);

            STD_INSIST(row != nullptr);

            if (slot < visible) {
                STD_INSIST(row->rowIndex() == slot);
                STD_INSIST(row->textLabel()->Text() == model.text(slot));
                STD_INSIST(row->placed());
            } else {
                STD_INSIST(row->rowIndex() == cx::ListRow::noRow);
                STD_INSIST(row->slot().y < 0.0f);
            }
        }

        // Scroll to the end: the offset clamps, the last row is bound, and no
        // view was created or pool-allocated.
        const cx::f32 maxScroll = list.contentSize().h - list.bounds().h;

        // One notch is 40 px, so overshoot the whole content: the offset clamps
        // to the exact end.
        harness.wheel(list.bounds().center(), 0.0f, -20'000.0f);
        harness.pump();

        STD_INSIST(list.scrollOffset().y == maxScroll);
        STD_INSIST(list.createdRows() == created);
        STD_INSIST(model.memPool().allocations() == allocBase);

        u32 maxIndex = 0;
        bool sawLast = false;

        for (u32 slot = 0; slot < list.createdRows(); ++slot) {
            TodoRow* row = harness.scene().rowView(slot);

            if (row->rowIndex() != cx::ListRow::noRow) {
                if (row->rowIndex() > maxIndex) {
                    maxIndex = row->rowIndex();
                }
                if (row->rowIndex() == 9'999u) {
                    sawLast = true;
                }
            }
        }

        STD_INSIST(sawLast);
        STD_INSIST(maxIndex == 9'999u);

        Buffer dump;
        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"item 9999\""));
    }

    // Gate 6 (same as the counter): an idle window runs no frames, no actions,
    // no pool allocations; a due deadline still runs the frame body.
    STD_TEST(IdleRunsNoFramesOrActions) {
        TodoHarness harness;
        cx::ViewRoot& root = harness.scene().viewRoot();
        TodoModel& model = harness.model();

        STD_INSIST(harness.host().pending() == 0u);
        STD_INSIST(root.frame().frames() == 1u);
        STD_INSIST(idlePreconditionsHold(root));

        const u64 frames = root.frame().frames();
        const u64 actions = root.frame().actionsRun();
        const u64 allocs = model.memPool().allocations();

        const bool ready = harness.idleWait(5000);

        STD_INSIST(!ready);
        STD_INSIST(root.frame().frames() == frames);
        STD_INSIST(root.frame().actionsRun() == actions);
        STD_INSIST(model.memPool().allocations() == allocs);
        STD_INSIST(!root.frameNeeded());

        // Prove the counters are live: a due deadline runs the frame body
        // without painting anything.
        root.frame().schedule(cx::nowUs());
        STD_INSIST(root.frameNeeded());

        cx::DrawList list;
        STD_INSIST(!root.paint(list));
        STD_INSIST(list.empty());
        STD_INSIST(root.frame().frames() == frames + 1u);
        STD_INSIST(root.frame().actionsRun() == actions);
        STD_INSIST(!root.frameNeeded());
    }

    // Gate 9: painting the same state twice yields byte-identical dumps.
    STD_TEST(TwoPaintsAreByteIdentical) {
        TodoHarness harness;
        cx::ViewRoot& root = harness.scene().viewRoot();

        addWithSubmit(harness, u8"determinism");
        STD_INSIST(harness.model().count() == 1u);

        cx::DrawList list;
        Buffer first;
        Buffer second;

        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(first);

        list.clear();
        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(second);

        STD_INSIST(first.length() > 0u);
        STD_INSIST(StringView(first) == StringView(second));

        // A different state (toggle through the row's button, which rebinds the
        // row) is deterministic too, and its dump differs from the open state.
        TodoRow* row = findRow(harness, 0u);

        STD_INSIST(row != nullptr);

        harness.click(harness.scene().screenCenter(row->toggleButton()));
        harness.pump();

        Buffer toggledFirst;
        Buffer toggledSecond;

        list.clear();
        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(toggledFirst);

        list.clear();
        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(toggledSecond);

        STD_INSIST(StringView(toggledFirst) == StringView(toggledSecond));
        STD_INSIST(StringView(first) != StringView(toggledFirst));
    }

    // The benchmark smoke run: the real loop at a small size must paint every
    // step, keep the row pool inside visible + 2 and stay far below the gate.
    // The `--inspector` payload: the arranged todo tree dumped with the runtime
    // inspector. Deterministic, no addresses and no platform text, and the
    // on-screen structure (page, buttons, string, list) is all present.
    STD_TEST(InspectorDumpIsDeterministicAndPointerFree) {
        TodoHarness harness;
        Buffer dump;

        cx::dumpViewTree(harness.app(), dump);

        Buffer again;
        cx::dumpViewTree(harness.app(), again);
        STD_INSIST(StringView(dump) == StringView(again));

        STD_INSIST(containsText(dump, u8"page bounds="));
        STD_INSIST(containsText(dump, u8"button bounds="));
        STD_INSIST(containsText(dump, u8"string bounds="));
        STD_INSIST(containsText(dump, u8"list bounds="));
        STD_INSIST(containsText(dump, u8"title=\"Todos\""));
        STD_INSIST(containsText(dump, u8"label=\"Add\""));

        // No addresses, no display-list colors and no platform words.
        STD_INSIST(!containsText(dump, u8"0x"));
        STD_INSIST(!containsText(dump, u8"rgba"));
        STD_INSIST(!containsText(dump, u8"SDL"));
        STD_INSIST(!containsText(dump, u8"EGL"));

        // Every byte is printable ASCII or a newline: no platform text and no
        // unescaped control bytes can reach the terminal.
        for (u8 ch : StringView(dump)) {
            STD_INSIST(ch == u8'\n' || (ch >= 0x20 && ch < 0x7f));
        }
    }

    STD_TEST(BenchSmokeAtSmallSize) {
        TodoBenchConfig config;

        config.canvas = cx::Size{320.0f, 200.0f};
        config.rows = 100u;
        config.steps = 12u;
        config.warmupSteps = 2u;

        const TodoBenchResult result = runTodoBench(config);

        STD_INSIST(result.canvasWidth == 320u);
        STD_INSIST(result.canvasHeight == 200u);
        STD_INSIST(result.rows == 100u);
        STD_INSIST(result.steps == 12u);
        STD_INSIST(result.frames == 12u);
        STD_INSIST(result.rowsVisible > 0u);
        STD_INSIST(result.rowsCreated <= result.rowsVisible + 2u);
        STD_INSIST(result.scrollOffset > 0u);
        STD_INSIST(result.contentHeight == 100u * static_cast<u64>(todoRowHeight));
        STD_INSIST(result.p95Us <= 4000u);
        STD_INSIST(todo_bench_detail::passed(result));
    }

    // The model's contract: deterministic ids, deterministic truncation,
    // rejection at capacity, and the row-count Mem following every mutation.
    STD_TEST(ModelRejectsAndTruncatesDeterministically) {
        TodoModel model(3u);

        STD_INSIST(model.capacity() == 3u);
        STD_INSIST(model.count() == 0u);
        STD_INSIST(model.rowsMem()->get() == 0u);
        STD_INSIST(model.revision() == 0u);

        STD_INSIST(!model.add(StringView(u8"")));
        STD_INSIST(model.revision() == 0u);

        STD_INSIST(model.add(StringView(u8"alpha")));
        STD_INSIST(model.add(StringView(u8"beta")));
        STD_INSIST(model.add(StringView(u8"gamma")));
        STD_INSIST(model.count() == 3u);
        STD_INSIST(model.rowsMem()->get() == 3u);
        STD_INSIST(model.revision() == 3u);

        // Capacity: rejected without a mutation.
        STD_INSIST(!model.add(StringView(u8"delta")));
        STD_INSIST(model.count() == 3u);
        STD_INSIST(model.revision() == 3u);

        // Ids are monotonic per successful add and survive erase.
        STD_INSIST(model.id(0) != 0u);
        STD_INSIST(model.id(1) > model.id(0));
        STD_INSIST(model.id(2) > model.id(1));

        const u32 betaId = model.id(1u);

        STD_INSIST(model.toggle(0u));
        STD_INSIST(model.done(0u));
        STD_INSIST(!model.toggle(3u));

        STD_INSIST(model.erase(1u));
        STD_INSIST(model.count() == 2u);
        STD_INSIST(model.text(1) == StringView(u8"gamma"));
        STD_INSIST(model.rowsMem()->get() == 2u);
        STD_INSIST(!model.erase(2u));

        // An erased id is never reused: the next add gets a fresh one.
        const u64 revision = model.revision();

        STD_INSIST(model.add(StringView(u8"delta")));
        STD_INSIST(model.id(2) != betaId);
        STD_INSIST(model.revision() == revision + 1u);

        // Over-long text truncates to textCapacity, at a code point boundary.
        TodoModel wide(4u);
        u8 longText[TodoModel::textCapacity + 8];
        u8 utf8[TodoModel::textCapacity + 4];

        for (size_t i = 0; i < sizeof(longText); ++i) {
            longText[i] = u8'a';
        }

        STD_INSIST(wide.add(cx::StringView(longText, sizeof(longText))));
        STD_INSIST(wide.text(0).length() == TodoModel::textCapacity);

        // 63 ASCII bytes + a 2-byte sequence: the cut would split 'é', so the
        // lead byte is dropped as well and the stored text stays valid UTF-8.
        for (size_t i = 0; i < TodoModel::textCapacity - 1; ++i) {
            utf8[i] = u8'a';
        }

        utf8[TodoModel::textCapacity - 1] = static_cast<u8>(0xC3);
        utf8[TodoModel::textCapacity] = static_cast<u8>(0xA9);
        utf8[TodoModel::textCapacity + 1] = u8'z';

        STD_INSIST(wide.add(cx::StringView(utf8, TodoModel::textCapacity + 2)));
        STD_INSIST(wide.text(1).length() == TodoModel::textCapacity - 1);

        // Determinism: the same call sequence gives the same ids and texts.
        TodoModel again(3u);

        again.add(StringView(u8"alpha"));
        again.add(StringView(u8"beta"));
        again.add(StringView(u8"gamma"));

        STD_INSIST(again.id(0) == model.id(0));
        STD_INSIST(again.text(0) == StringView(u8"alpha"));
    }
}
