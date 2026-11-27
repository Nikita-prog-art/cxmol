// Inline-expectation tests for the M0 counter slice: synthetic clicks are
// injected into a `cx::HeadlessHost`, frames are pumped through the real
// view/paint/raster/host path and the observable numbers (value, frames,
// actions, pool allocations, display-list dump) are asserted directly.

#include <app/counter/counter_scene.h>

#include <mol/paint/draw_list.h>
#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool containsText(const stl::Buffer& dump, stl::StringView text) {
        return stl::StringView(dump).search(text) != nullptr;
    }
}

STD_TEST_SUITE(AppCounter) {
    // Gate 5: a synthetic click on the button increments the number, both in
    // the Mem and in what the frame actually paints.
    STD_TEST(ClickIncrementsTheNumber) {
        CounterHarness harness;
        CounterScene& scene = harness.scene();

        STD_INSIST(scene.valueMem()->get() == 0u);
        STD_INSIST(scene.buttonBounds().w > 0.0f);
        STD_INSIST(scene.buttonBounds().h > 0.0f);

        harness.clickButton();
        harness.pump();

        STD_INSIST(scene.valueMem()->get() == 1u);
        STD_INSIST(scene.value() == 1u);

        stl::Buffer dump;

        harness.lastFrame().toText(dump);
        STD_INSIST(containsText(dump, u8"\"1\""));

        // A second click keeps counting.
        harness.clickButton();
        harness.pump();

        STD_INSIST(scene.valueMem()->get() == 2u);
        STD_INSIST(harness.host().presentCount() >= 2u);
    }

    // Gate 7: one input event produces one or two frames, never more.
    STD_TEST(ClickProducesOneOrTwoFrames) {
        CounterHarness harness;
        cx::ViewRoot& root = harness.scene().viewRoot();

        // The harness constructor already painted the initial tree once.
        STD_INSIST(root.frame().frames() == 1u);
        STD_INSIST(!root.frameNeeded());

        const u64 before = root.frame().frames();
        const u64 presentsBefore = harness.host().presentCount();

        harness.clickButton();
        harness.pump();

        const u64 frames = root.frame().frames() - before;

        STD_INSIST(frames >= 1u);
        STD_INSIST(frames <= 2u);
        STD_INSIST(harness.host().presentCount() - presentsBefore == frames);
        STD_INSIST(!root.frameNeeded());
    }

    // Gate 6: after the warm-up paint, waiting with an empty queue executes no
    // frame and no action. The preconditions below make the idle window
    // non-vacuous: no frame work at all can be pending when it starts.
    STD_TEST(IdleWaitRunsNoFramesOrActions) {
        CounterHarness harness;
        cx::ViewRoot& root = harness.scene().viewRoot();

        STD_INSIST(harness.host().pending() == 0);
        STD_INSIST(root.frame().frames() == 1u);

        const u64 frames = root.frame().frames();
        const u64 actions = root.frame().actionsRun();

        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().pending() == 0);
        STD_INSIST(root.frame().nextDeadline() == cx::foreverUs);
        STD_INSIST(!root.dirty());

        // Arm a real, far-future deadline: nextDeadline() is then a real value,
        // not foreverUs, yet it is not due and must not fire during the wait.
        const u64 far = cx::nowUs() + 60'000'000;
        root.frame().schedule(far);
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().nextDeadline() == far);

        const bool ready = harness.idleWait(5000);

        STD_INSIST(!ready);
        STD_INSIST(harness.host().pending() == 0);
        STD_INSIST(root.frame().frames() == frames);
        STD_INSIST(root.frame().actionsRun() == actions);
        STD_INSIST(root.frame().nextDeadline() == far);
        STD_INSIST(!root.frameNeeded());

        // Prove the idle counters are live rather than zero by construction:
        // make the same deadline due and the frame body must count it once,
        // without painting anything.
        root.frame().schedule(cx::nowUs());
        STD_INSIST(root.frameNeeded());

        cx::DrawList list;
        STD_INSIST(!root.paint(list));
        STD_INSIST(list.empty());
        STD_INSIST(root.frame().frames() == frames + 1u);
        STD_INSIST(root.frame().actionsRun() == actions);
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().nextDeadline() == cx::foreverUs);
    }

    // Gate 8: no pool allocation across a click frame or across the idle
    // window. The harness warms up one paint so DrawList and view capacities
    // are stable, and the Mem nodes/subscription exist before the baseline.
    //
    // Measured here: mem-pool allocation requests and the DrawList command
    // count/capacity (clear() keeps capacity, so squeezing in a command would
    // grow the list = a per-frame allocation). Still unmeasured by this gate:
    // the ViewRoot node pool (`stl::ObjPool` exposes no used/allocation
    // counter) and the C++ heap (`new`/`malloc`). Those remain covered by the
    // "allocate from pools created outside the frame" rule and by the ASan
    // gate; see docs/ARCH.md section 14.
    STD_TEST(FramesAllocateNothingFromThePool) {
        CounterHarness harness;
        CounterScene& scene = harness.scene();
        cx::ViewRoot& root = scene.viewRoot();

        const u64 base = scene.memPool().allocations();

        // The counter Mem and its subscription are pool allocations; a zero
        // baseline would make this test vacuous.
        STD_INSIST(base >= 2u);

        const size_t commandsBase = harness.lastFrame().size();
        const size_t capacityBase = harness.lastFrame().capacity();

        STD_INSIST(commandsBase > 0u);
        STD_INSIST(capacityBase >= commandsBase);

        harness.clickButton();
        harness.pump();

        STD_INSIST(scene.value() == 1u);
        STD_INSIST(scene.memPool().allocations() == base);
        STD_INSIST(harness.lastFrame().size() == commandsBase);
        STD_INSIST(harness.lastFrame().capacity() == capacityBase);

        harness.idleWait(5000);

        STD_INSIST(scene.memPool().allocations() == base);
        STD_INSIST(!root.frameNeeded());

        // A second click frame allocates nothing either.
        harness.clickButton();
        harness.pump();

        STD_INSIST(scene.value() == 2u);
        STD_INSIST(scene.memPool().allocations() == base);
        STD_INSIST(harness.lastFrame().size() == commandsBase);
        STD_INSIST(harness.lastFrame().capacity() == capacityBase);
    }

    // Gate 9: painting the same scene twice yields byte-identical dumps.
    STD_TEST(TwoPaintsAreByteIdentical) {
        CounterHarness harness;
        cx::ViewRoot& root = harness.scene().viewRoot();
        cx::DrawList list;
        stl::Buffer first;
        stl::Buffer second;

        // Paint a non-trivial value so the number text is a real command.
        harness.clickButton();
        harness.pump();
        STD_INSIST(harness.scene().value() == 1u);

        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(first);

        list.clear();
        root.invalidate();
        STD_INSIST(root.paint(list));
        list.toText(second);

        STD_INSIST(first.length() > 0u);
        STD_INSIST(first.length() == second.length());
        STD_INSIST(stl::StringView(first) == stl::StringView(second));

        root.invalidate();
        list.clear();
        STD_INSIST(root.paint(list));
        stl::Buffer third;

        list.toText(third);
        STD_INSIST(stl::StringView(first) == stl::StringView(third));
    }

    // Gate 5's negative half: a click that misses the button changes nothing
    // and schedules no frame.
    STD_TEST(ClickOutsideButtonChangesNothing) {
        CounterHarness harness;
        CounterScene& scene = harness.scene();
        cx::ViewRoot& root = scene.viewRoot();

        const u64 frames = root.frame().frames();
        const u64 changes = root.changedCount();

        // Inside the panel, outside the button.
        harness.clickAt(cx::Point{200.0f, 120.0f});
        STD_INSIST(harness.host().pending() == 2u);
        harness.pump();
        STD_INSIST(harness.host().pending() == 0u);

        // Outside the window entirely: hit-test finds nothing.
        harness.clickAt(cx::Point{-5.0f, -5.0f});
        harness.pump();

        STD_INSIST(scene.value() == 0u);
        STD_INSIST(root.changedCount() == changes);
        STD_INSIST(root.frame().frames() == frames);
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().actionsRun() == 0u);
    }

    // A freshly resized canvas must be transparent black. The rasterizer writes
    // only covered pixels and present() copies whole rows, so uninitialized
    // storage would leak straight into the presented image ("no uninitialized
    // bytes in output").
    STD_TEST(FreshCanvasPresentsTransparentZeros) {
        CounterHarness harness;

        // Larger than the warm-up window: the buffer grows and the whole new
        // region must be zeroed, not just the bytes painted before.
        harness.resizeCanvasTo(cx::Size{640.0f, 300.0f});

        cx::Canvas canvas = harness.canvas();

        STD_INSIST(canvas.width == 640);
        STD_INSIST(canvas.height == 300);
        STD_INSIST(canvas.stride == 640 * 4);
        STD_INSIST(!canvas.empty());

        bool allZero = true;

        for (i32 y = 0; y < canvas.height; ++y) {
            const u8* row = canvas.row(y);

            for (i32 byte = 0; byte < canvas.stride; ++byte) {
                allZero = allZero && row[byte] == 0;
            }
        }
        STD_INSIST(allZero);

        // No commands: rasterize is a no-op and present copies the untouched
        // but initialized rows.
        cx::DrawList none;
        cx::rasterize(none, canvas);
        harness.host().present(canvas);

        const cx::Canvas presented = harness.host().presentedCanvas();

        STD_INSIST(presented.width == canvas.width);
        STD_INSIST(presented.height == canvas.height);

        for (i32 y = 0; y < presented.height; ++y) {
            for (i32 x = 0; x < presented.width; ++x) {
                const cx::Color pixel = harness.host().presentedPixel(x, y);

                allZero = allZero && pixel.r == 0 && pixel.g == 0 && pixel.b == 0 && pixel.a == 0;
            }
        }
        STD_INSIST(allZero);
    }
}
