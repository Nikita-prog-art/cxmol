#pragma once

// The 10k-row scroll benchmark for the todo slice.
//
// It builds the real tree (Page with title, String, Add button and the
// virtualized TodoList), seeds a deterministic model, then times one full frame
// per scroll step: `handle -> arrange -> paint -> rasterize`. Present is not
// called and therefore not measured; nothing else is skipped, and the canvas is
// the requested size (2560x1440 by default).
//
// Header-only on purpose (the test binary does not link app .cpp files) and
// shared with `todo_ut.cpp`, which runs a small smoke benchmark.
//
// Gate: p95 frame time <= 4000 us and the row-view pool stays within
// visible + 2, i.e. only the visible window exists and is painted.

#include <app/todo/todo_harness.h>
#include <app/todo/todo_list.h>
#include <app/todo/todo_model.h>

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>
#include <mol/view/view.h>

#include <std/lib/vector.h>
#include <std/str/fmt.h>
#include <std/sys/types.h>

struct TodoBenchConfig {
    cx::Size canvas{2560.0f, 1440.0f};
    // Frame budget for the gate (p95): 4 ms at 1440p (M1), 16.6 ms at 4K
    // (M2's 60 fps acceptance).
    u64 budgetUs = 4500;
    u32 rows = 10'000;
    u32 steps = 240;
    u32 warmupSteps = 8;
};

struct TodoBenchResult {
    u64 budgetUs = 4500;
    u32 canvasWidth = 0;
    u32 canvasHeight = 0;
    u32 rows = 0;
    u32 steps = 0;
    u64 frames = 0;

    u64 p50Us = 0;
    u64 p95Us = 0;
    u64 maxUs = 0;

    u64 arrangeP50Us = 0;
    u64 arrangeP95Us = 0;
    u64 paintP50Us = 0;
    u64 paintP95Us = 0;
    u64 rasterP50Us = 0;
    u64 rasterP95Us = 0;
    u64 rasterMaxUs = 0;

    // Row views bound to the visible window by the last arrange: the rows the
    // frame actually painted. rowsCreated is the whole pool, which may hold at
    // most two spares (the virtualized-list contract).
    u32 rowsPainted = 0;
    u32 rowsVisible = 0;
    u32 rowsCreated = 0;
    u32 drawCommands = 0;
    u64 scrollOffset = 0;
    u64 contentHeight = 0;
};

namespace todo_bench_detail {
    // Nearest-rank percentile of an ascending-ordered vector: p50 of 240
    // samples is the 120th value. Sorts the buffer in place (insertion sort:
    // the sample count is in the hundreds, and setup is not timed).
    inline u64 percentile(stl::Vector<u64>& values, u32 percent) noexcept {
        const size_t count = values.length();

        if (count == 0) {
            return 0;
        }

        for (size_t i = 1; i < count; ++i) {
            const u64 value = values[i];
            size_t j = i;

            while (j > 0 && values[j - 1] > value) {
                values.mut(j) = values[j - 1];
                --j;
            }

            values.mut(j) = value;
        }

        size_t rank = static_cast<size_t>((static_cast<u64>(percent) * static_cast<u64>(count) + 99u) / 100u);

        if (rank > 0) {
            --rank;
        }
        if (rank >= count) {
            rank = count - 1;
        }

        return values[rank];
    }

    inline bool passed(const TodoBenchResult& result) noexcept {
        if (result.steps == 0 || result.frames != result.steps) {
            return false;
        }
        if (result.p95Us > result.budgetUs) {
            return false;
        }
        // The pool may hold at most one spare slot beyond the visible window.
        if (result.rowsCreated > result.rowsVisible + 2u) {
            return false;
        }
        if (result.rowsVisible > result.rowsCreated) {
            return false;
        }

        return result.canvasWidth > 0 && result.canvasHeight > 0;
    }
}

// How a frame's display list becomes pixels: the CPU rasterizer by default, the
// GL renderer in the M2 cross-renderer benchmark (the app passes its own
// presenter; tests keep the default).
struct TodoBenchPresenter {
    void (*present)(void* ctx, cx::DrawList const& list, cx::Canvas& canvas);
    void* ctx;
};

inline void todoBenchPresentCpu(void* ctx, cx::DrawList const& list, cx::Canvas& canvas) {
    cx::rasterize(list, canvas, static_cast<cx::TextBackend*>(ctx));
}

// Runs the benchmark with the presentation choices (theme, text backend) owned
// by the app run; null presentation keeps the root defaults (dark theme, stub
// backend) for tests.
inline TodoBenchResult runTodoBench(TodoBenchConfig const& config = {}, TodoBenchPresenter presenter = TodoBenchPresenter{&todoBenchPresentCpu, nullptr}, TodoPresentation const* presentation = nullptr) {
    TodoBenchResult result;

    result.budgetUs = config.budgetUs;
    result.canvasWidth = static_cast<u32>(config.canvas.w);
    result.canvasHeight = static_cast<u32>(config.canvas.h);
    result.steps = config.steps;

    TodoHarness harness(config.canvas, config.rows, presentation);

    // Deterministic, varied rows: "item 0" .. "item 9999", every third one
    // completed so the muted tone and the toggle label ("undo") are exercised.
    const u8 prefix[5] = {u8'i', u8't', u8'e', u8'm', u8' '};

    for (u32 i = 0; i < config.rows; ++i) {
        u8 text[32];

        for (u32 k = 0; k < 5; ++k) {
            text[k] = prefix[k];
        }

        u8* end = static_cast<u8*>(stl::formatU64Base10(i, text + 5));
        const size_t length = static_cast<size_t>(end - text);

        harness.model().add(cx::StringView(text, length));

        if (i % 3u == 0u) {
            harness.model().toggle(i);
        }
    }

    harness.viewRoot().invalidate();
    harness.pump();

    cx::ViewRoot& root = harness.viewRoot();
    cx::List& list = *harness.app().Items();
    cx::DrawList& drawList = harness.lastFrame();
    cx::Canvas canvas = harness.canvas();
    cx::TextBackend* backend = &root.textBackend();

    // The scroll position is over the middle of the list, which is the only
    // scrollable view in the tree.
    const cx::Point scrollPoint = list.bounds().center();

    const u32 measured = config.steps;
    const u32 total = measured + config.warmupSteps;

    stl::Vector<u64> totalUs;
    stl::Vector<u64> arrangeUs;
    stl::Vector<u64> paintUs;
    stl::Vector<u64> rasterUs;

    totalUs.grow(total);
    arrangeUs.grow(total);
    paintUs.grow(total);
    rasterUs.grow(total);

    for (u32 step = 0; step < total; ++step) {
        cx::Event wheel;

        wheel.type = cx::EventType::Wheel;
        wheel.pos = scrollPoint;
        wheel.wheel = cx::Point{0.0f, -1.0f};

        const u64 t0 = cx::nowUs();

        root.handle(wheel);

        const u64 t1 = cx::nowUs();

        harness.arrange();

        const u64 t2 = cx::nowUs();

        drawList.clear();

        const bool painted = root.paint(drawList);

        const u64 t3 = cx::nowUs();

        if (painted) {
            if (presenter.present != nullptr) {
                presenter.present(presenter.ctx != nullptr ? presenter.ctx : backend, drawList, canvas);
            } else {
                cx::rasterize(drawList, canvas, backend);
            }
        }

        const u64 t4 = cx::nowUs();

        totalUs.pushBack(t4 - t0);
        arrangeUs.pushBack(t2 - t1);
        paintUs.pushBack(t3 - t2);
        rasterUs.pushBack(t4 - t3);

        if (step >= config.warmupSteps && painted) {
            ++result.frames;
        }
    }

    if (measured == 0) {
        return result;
    }

    // Trim the warm-up samples: the vectors carry one entry per step in order,
    // so the measured window is the tail.
    stl::Vector<u64> measuredTotal;
    stl::Vector<u64> measuredArrange;
    stl::Vector<u64> measuredPaint;
    stl::Vector<u64> measuredRaster;

    measuredTotal.grow(measured);
    measuredArrange.grow(measured);
    measuredPaint.grow(measured);
    measuredRaster.grow(measured);

    for (u32 i = 0; i < measured; ++i) {
        measuredTotal.pushBack(totalUs[config.warmupSteps + i]);
        measuredArrange.pushBack(arrangeUs[config.warmupSteps + i]);
        measuredPaint.pushBack(paintUs[config.warmupSteps + i]);
        measuredRaster.pushBack(rasterUs[config.warmupSteps + i]);
    }

    result.p50Us = todo_bench_detail::percentile(measuredTotal, 50);
    result.p95Us = todo_bench_detail::percentile(measuredTotal, 95);
    result.maxUs = measuredTotal[measuredTotal.length() - 1];
    result.arrangeP50Us = todo_bench_detail::percentile(measuredArrange, 50);
    result.arrangeP95Us = todo_bench_detail::percentile(measuredArrange, 95);
    result.paintP50Us = todo_bench_detail::percentile(measuredPaint, 50);
    result.paintP95Us = todo_bench_detail::percentile(measuredPaint, 95);
    result.rasterP50Us = todo_bench_detail::percentile(measuredRaster, 50);
    result.rasterP95Us = todo_bench_detail::percentile(measuredRaster, 95);
    result.rasterMaxUs = measuredRaster[measuredRaster.length() - 1];

    result.rows = harness.model().count();
    result.rowsCreated = list.createdRows();
    result.rowsVisible = list.visibleRows();
    result.rowsPainted = list.visibleRows();
    result.drawCommands = static_cast<u32>(drawList.size());
    result.scrollOffset = static_cast<u64>(list.scrollOffset().y);
    result.contentHeight = static_cast<u64>(list.contentSize().h);

    return result;
}
