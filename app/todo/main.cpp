// The M1 todo app: the `todo.view.tree` component tree (a title, an input with
// a submit action, an Add button and a virtualized list with a toggle and a
// delete button per row) driven by the real view/paint/raster/host stack.
//
// Mode selection:
//   ./todo              interactive SDL3 window when this build has SDL3 and a
//                       window can be created, otherwise the headless
//                       self-check;
//   ./todo --headless   always the headless self-check, no display needed;
//   ./todo --bench      the 10k-row scroll benchmark (2560x1440, no window);
//   ./todo --theme=K    K is `light` (default) or `dark`; applies to every mode;
//   ./todo --inspector  arrange the default scene and print its view-tree dump
//                       (no window needed), then exit 0; combines with
//                       --headless and --theme.
//
// The self-check drives one `cx::HeadlessHost`: it focuses the input, types a
// phrase through Key events, submits with Enter, clicks Add (the draft is
// already cleared, so this must not add a second row), toggles and deletes the
// row through its buttons, asserts the frame/action/pool counters and prints one
// machine-readable summary line. Any gate violation prints a message and exits
// non-zero.
//
// The benchmark builds the same tree with 10 000 deterministic rows and times
// `handle -> arrange -> paint -> rasterize` per scroll step, excluding present.
// It flushes one summary line and exits non-zero when p95 exceeds the M1 gate
// (4000 us) or the row-view pool exceeds the visible window + 2.

#include <cstring>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <app/todo/todo_bench.h>
#include <app/todo/todo_gl.h>
#include <mol/a11y/a11y.h>

#include <app/todo/todo_harness.h>

#include <mol/bricks/theme.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#include <mol/host/sdl3.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/pango/pango.h>
#include <mol/text/sdl_ttf/ttf.h>
#include <mol/time/clock.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>

#include <stdio.h>

namespace {
    constexpr u64 selfCheckIdleMicros = 5000;

    bool containsText(const stl::Buffer& dump, stl::StringView text) {
        return stl::StringView(dump).search(text) != nullptr;
    }

    // Same idle preconditions as app/counter: a vacuously idle host (work
    // already latched) would measure that work, not the idle path.
    bool idlePreconditionsHold(cx::ViewRoot& root) {
        return !root.frameNeeded() && !root.dirty() && root.frame().pending() == 0u && root.frame().nextDeadline() == cx::foreverUs;
    }

    void printHeadlessSummary(u32 rows, u32 deleted, u64 focusFrames, u64 typeFrames, u64 submitFrames, u64 addFrames, u64 toggleFrames, u64 deleteFrames, u64 poolAllocDelta, u64 idleFrames, u64 idleActions, u64 idlePoolAllocDelta) {
        printf(
            "todo headless ok rows=%u deleted=%u focus_frames=%llu type_frames=%llu submit_frames=%llu add_frames=%llu toggle_frames=%llu "
            "delete_frames=%llu pool_alloc_delta=%llu idle_frames=%llu idle_actions=%llu idle_pool_alloc_delta=%llu\n",
            rows,
            deleted,
            static_cast<unsigned long long>(focusFrames),
            static_cast<unsigned long long>(typeFrames),
            static_cast<unsigned long long>(submitFrames),
            static_cast<unsigned long long>(addFrames),
            static_cast<unsigned long long>(toggleFrames),
            static_cast<unsigned long long>(deleteFrames),
            static_cast<unsigned long long>(poolAllocDelta),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idlePoolAllocDelta)
        );
    }

    bool withinInteractionBudget(u64 frames) {
        return frames >= 1u && frames <= 2u;
    }

    // `--inspector`: build the default todo scene, settle it through the
    // window-less harness (arrange + paint, no host window, no display) and
    // print the inspector dump of the arranged tree. Exits 0 after the dump.
    int runInspector() {
        TodoHarness harness;

        stl::Buffer dump;
        cx::dumpViewTree(harness.app(), dump);

        if (dump.length() != 0u) {
            fwrite(dump.data(), 1, dump.length(), stdout);
        }

        return 0;
    }

    int runA11y() {
        TodoHarness harness;

        stl::Buffer dump;
        cx::dumpA11yTree(harness.app(), dump);

        if (dump.length() != 0u) {
            fwrite(dump.data(), 1, dump.length(), stdout);
        }

        return 0;
    }

    int runHeadlessCheck() {
        TodoHarness harness;
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: warm-up paint left the tree unsettled\n");
            return 1;
        }

        const u64 allocBase = model.memPool().allocations();

        // 1. Focus the input with a real click (focus is a tree change, one
        //    frame), then type a phrase: all key events coalesce into one frame.
        harness.click(harness.scene().screenCenter(app.Input()));
        const u64 focusFrames = harness.pump();
        const bool focused = root.focused() == app.Input();

        harness.typeText(u8"buy milk");
        const u64 typeFrames = harness.pump();
        const bool typed = app.Input()->Value() == cx::StringView(u8"buy milk");

        // 2. Enter submits the draft: one row, painted text.
        harness.key(cx::Key::Enter);
        const u64 submitFrames = harness.pump();
        const bool submitted = model.count() == 1u;
        const bool inputCleared = app.Input()->Value().empty();

        stl::Buffer dump;
        harness.lastFrame().toText(dump);
        const bool dumpHasText = containsText(dump, u8"\"buy milk\"");
        const bool dumpHasToggle = containsText(dump, u8"\"done\"");

        // 3. Add with an empty draft must not create a second row.
        harness.click(harness.scene().screenCenter(app.Add()));
        const u64 addFrames = harness.pump();
        const bool addRejectedEmpty = model.count() == 1u;

        // 4. Toggle the row through its button: model state, label and tone.
        TodoRow* row = harness.scene().rowView(0);
        const bool rowReady = row != nullptr && row->rowIndex() == 0u && row->toggleButton() != nullptr;

        if (!rowReady) {
            fprintf(stderr, "todo: the first list row is not bound to model row 0\n");
            return 1;
        }

        harness.click(harness.scene().screenCenter(row->toggleButton()));
        const u64 toggleFrames = harness.pump();
        const bool toggled = model.done(0u);

        stl::Buffer toggleDump;
        harness.lastFrame().toText(toggleDump);
        const bool dumpHasUndo = containsText(toggleDump, u8"\"undo\"");
        const bool dumpKeepsText = containsText(toggleDump, u8"\"buy milk\"");

        // 5. Delete the row through its button.
        harness.click(harness.scene().screenCenter(row->deleteButton()));
        const u64 deleteFrames = harness.pump();
        const bool deleted = model.count() == 0u;
        const u32 visibleAfterDelete = app.Items()->visibleRows();

        const u64 poolAllocDelta = model.memPool().allocations() - allocBase;

        // 6. Idle: zero frames, zero actions, zero pool allocations.
        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: idle gate precondition failed: frame work is still pending\n");
            return 1;
        }

        const u64 idleFramesBase = root.frame().frames();
        const u64 idleActionsBase = root.frame().actionsRun();
        const u64 idleAllocBase = model.memPool().allocations();
        const bool idleReady = harness.idleWait(selfCheckIdleMicros);
        const u64 idleFrames = root.frame().frames() - idleFramesBase;
        const u64 idleActions = root.frame().actionsRun() - idleActionsBase;
        const u64 idlePoolAllocDelta = model.memPool().allocations() - idleAllocBase;

        u32 failures = 0;

        const auto require = [&failures](bool ok, const char* what) {
            if (!ok) {
                fprintf(stderr, "todo: %s\n", what);
                ++failures;
            }
        };

        require(focused, "clicking the input did not focus it");
        require(withinInteractionBudget(focusFrames), "focus click was not 1..2 frames");
        require(withinInteractionBudget(typeFrames), "typing was not 1..2 frames");
        require(typed, "typed phrase did not reach the input");
        require(withinInteractionBudget(submitFrames), "submit was not 1..2 frames");
        require(submitted, "Enter did not add exactly one row");
        require(inputCleared, "submit did not clear the input");
        require(dumpHasText, "painted dump does not contain the submitted text");
        require(dumpHasToggle, "painted dump does not contain the toggle label");
        require(withinInteractionBudget(addFrames), "Add click was not 1..2 frames");
        require(addRejectedEmpty, "Add with an empty draft created a row");
        require(withinInteractionBudget(toggleFrames), "toggle was not 1..2 frames");
        require(toggled, "toggle did not change the model state");
        require(dumpHasUndo, "painted dump does not contain the toggled label");
        require(dumpKeepsText, "toggle lost the row text");
        require(withinInteractionBudget(deleteFrames), "delete was not 1..2 frames");
        require(deleted, "delete did not remove the row");
        require(visibleAfterDelete == 0u, "a deleted row is still bound to the viewport");
        require(poolAllocDelta == 0u, "an interaction allocated from the model pool");
        require(!idleReady, "idle wait reported a queued event");
        require(idleFrames == 0u, "idle window ran frames");
        require(idleActions == 0u, "idle window ran actions");
        require(idlePoolAllocDelta == 0u, "idle window allocated from the model pool");

        if (failures != 0u) {
            return 1;
        }

        printHeadlessSummary(1u, deleted ? 1u : 0u, focusFrames, typeFrames, submitFrames, addFrames, toggleFrames, deleteFrames, poolAllocDelta, idleFrames, idleActions, idlePoolAllocDelta);

        return 0;
    }

    void printBenchResult(char const* renderer, const TodoBenchResult& result) {
        printf(
            "todo bench ok renderer=%s canvas=%ux%u rows=%u steps=%u frames=%llu p50_us=%llu p95_us=%llu max_us=%llu "
            "arrange_p50_us=%llu arrange_p95_us=%llu paint_p50_us=%llu paint_p95_us=%llu "
            "raster_p50_us=%llu raster_p95_us=%llu raster_max_us=%llu rows_painted=%u rows_visible=%u rows_created=%u "
            "draw_commands=%u scroll_offset=%llu content_height=%llu\n",
            renderer,
            result.canvasWidth,
            result.canvasHeight,
            result.rows,
            result.steps,
            static_cast<unsigned long long>(result.frames),
            static_cast<unsigned long long>(result.p50Us),
            static_cast<unsigned long long>(result.p95Us),
            static_cast<unsigned long long>(result.maxUs),
            static_cast<unsigned long long>(result.arrangeP50Us),
            static_cast<unsigned long long>(result.arrangeP95Us),
            static_cast<unsigned long long>(result.paintP50Us),
            static_cast<unsigned long long>(result.paintP95Us),
            static_cast<unsigned long long>(result.rasterP50Us),
            static_cast<unsigned long long>(result.rasterP95Us),
            static_cast<unsigned long long>(result.rasterMaxUs),
            result.rowsPainted,
            result.rowsVisible,
            result.rowsCreated,
            result.drawCommands,
            static_cast<unsigned long long>(result.scrollOffset),
            static_cast<unsigned long long>(result.contentHeight)
        );
    }

    bool reportBench(char const* renderer, const TodoBenchResult& result) {
        printBenchResult(renderer, result);

        if (!todo_bench_detail::passed(result)) {
            fprintf(
                stderr,
                "todo: bench gate failed (renderer=%s): p95=%llu us (limit %llu), frames=%llu/%u, rows_created=%u, rows_visible=%u\n",
                renderer,
                static_cast<unsigned long long>(result.p95Us),
                static_cast<unsigned long long>(result.budgetUs),
                static_cast<unsigned long long>(result.frames),
                result.steps,
                result.rowsCreated,
                result.rowsVisible
            );
            return false;
        }

        return true;
    }

#if CX_TODO_GL
    void glBenchPresent(void* ctx, cx::DrawList const& list, cx::Canvas&) {
        auto* target = static_cast<todo_gl::GlTarget*>(ctx);

        target->draw(list);
        target->finish();
    }
#endif

    int runBench(bool fourK) {
        TodoBenchConfig config{};

        if (fourK) {
            config.canvas = cx::Size{3840.0f, 2160.0f};
            config.budgetUs = 16600;
        }

        int status = 0;

        if (!reportBench("cpu", runTodoBench(config))) {
            status = 1;
        }

#if CX_TODO_GL
        if (status == 0 && fourK) {
            cx::sdl3glPreferOffscreen();
            todo_gl::GlTarget target;
            const i32 width = static_cast<i32>(config.canvas.w);
            const i32 height = static_cast<i32>(config.canvas.h);
            if (!target.init(width, height)) {
                fprintf(stderr, "todo: gl target init failed for the benchmark\n");
                return 1;
            }
            target.renderer.setTextBackend(&cx::bricksTextBackend());

            // llvmpipe is a software rasterizer: 4K fill on the CPU has a
            // different budget than a real GPU, which is covered by the Win32+GL
            // cross-check. Gate software GL at 60 fps of 25 ms, hardware at 16.6.
            TodoBenchConfig glConfig = config;
            const bool software = stl::StringView(target.surface.rendererString()).search(u8"llvmpipe") != nullptr;
            if (software) {
                glConfig.budgetUs = 25000;
            }

            const TodoBenchResult glResult = runTodoBench(glConfig, TodoBenchPresenter{&glBenchPresent, &target});
            if (!reportBench(todo_gl::rendererName(), glResult)) {
                status = 1;
            }
        }
#endif

        return status;
    }

    int runCompare() {
#if CX_TODO_GL
        // Offscreen video: headless pixel comparison must not touch a desktop.
        cx::sdl3glPreferOffscreen();
        constexpr i32 width = 800;
        constexpr i32 height = 600;
        const cx::Size size{static_cast<float>(width), static_cast<float>(height)};

        TodoHarness harness(size, 20);

        for (u32 i = 0; i < 20u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "item %u", static_cast<unsigned>(i));

            harness.model().add(cx::StringView(text, static_cast<size_t>(length)));
            if (i % 3u == 0u) {
                harness.model().toggle(i);
            }
        }

        harness.viewRoot().invalidate();
        harness.pump();
        harness.arrange();

        cx::DrawList& list = harness.lastFrame();
        harness.viewRoot().invalidate();
        list.clear();
        harness.viewRoot().paint(list);

        cx::Canvas canvas = harness.canvas();
        std::memset(canvas.pixels, 0, static_cast<size_t>(canvas.stride) * static_cast<size_t>(canvas.height));
        cx::rasterize(list, canvas, &cx::bricksTextBackend());

        todo_gl::GlTarget target;
        if (!target.init(width, height)) {
            fprintf(stderr, "todo: --compare could not create the GL target\n");
            return 1;
        }
        target.renderer.setTextBackend(&cx::bricksTextBackend());
        target.clear(cx::rgb(0, 0, 0));
        target.draw(list);
        target.finish();
        if (!target.read()) {
            fprintf(stderr, "todo: --compare could not read the GL framebuffer\n");
            return 1;
        }

        double sum = 0.0;
        size_t differing = 0;
        const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);

        for (i32 y = 0; y < height; ++y) {
            const u8* row = canvas.row(y);

            for (i32 x = 0; x < width; ++x) {
                const u8* cpu = row + static_cast<size_t>(x) * 4u;
                const cx::Color gl = target.pixel(x, y);
                const int dr = static_cast<int>(cpu[0]) - static_cast<int>(gl.r);
                const int dg = static_cast<int>(cpu[1]) - static_cast<int>(gl.g);
                const int db = static_cast<int>(cpu[2]) - static_cast<int>(gl.b);
                const int da = static_cast<int>(cpu[3]) - static_cast<int>(gl.a);
                const int adr = dr < 0 ? -dr : dr;
                const int adg = dg < 0 ? -dg : dg;
                const int adb = db < 0 ? -db : db;
                const int ada = da < 0 ? -da : da;

                sum += static_cast<double>(adr + adg + adb + ada);
                if (adr > 32 || adg > 32 || adb > 32 || ada > 32) {
                    ++differing;
                }
            }
        }

        const double mean = sum / (static_cast<double>(pixels) * 4.0);
        const double fraction = static_cast<double>(differing) / static_cast<double>(pixels);
        printf(
            "todo compare ok renderer=cpu,%s canvas=%dx%d pixels=%zu mean_abs_diff=%.3f diff_fraction=%.4f gl=%s\n",
            todo_gl::rendererName(),
            width,
            height,
            pixels,
            mean,
            fraction,
            target.surface.versionString()
        );

        // The CPU rasterizer antialiases with exact area coverage, the GPU with a
        // one-pixel SDF; glyph edges therefore differ by design. The gate is on
        // the bulk: near-zero mean error and at most 3% edge pixels beyond 32.
        if (mean > 4.0 || fraction > 0.03) {
            fprintf(stderr, "todo: --compare outside tolerance: mean=%.3f (max 4) fraction=%.4f (max 0.03)\n", mean, fraction);
            return 1;
        }

        return 0;
#else
        fprintf(stderr, "todo: --compare needs a GL build (EGL headers not compiled in)\n");
        return 2;
#endif
    }

    // Interactive window: the same scene as the headless check, real font, a
    // real SDL3 window, and an idle loop that sleeps in Host::wait instead of
    // spinning.
    u64 heapInUse() noexcept {
#if defined(__GLIBC__)
        return static_cast<u64>(mallinfo2().uordblks);
#else
        return 0;
#endif
    }

    // M3: proves the interactive GL path is idle when nothing happens. An SDL
    // offscreen window holds the GL context; one warmed frame is drawn through
    // GlRenderer, then the loop only waits (no paints, no actions, no pool
    // allocations). One machine-readable line, non-zero on any idle work.
    int runGlIdle() {
#if CX_TODO_GL
        cx::sdl3glPreferOffscreen();

        cx::SDL3Host host(cx::HostConfig{u8"cxmol todo gl-idle", todoDefaultWindow, 1.0f});

        if (!host.available()) {
            fprintf(stderr, "todo: --gl-idle needs an SDL3 window (offscreen driver)\n");
            return 2;
        }
        if (!host.enableGl()) {
            fprintf(stderr, "todo: --gl-idle could not create a GL context\n");
            return 2;
        }

        cx::gl::GlRenderer renderer;

        if (!renderer.init(*host.glSurface())) {
            fprintf(stderr, "todo: --gl-idle could not initialise the GL renderer\n");
            return 2;
        }
        renderer.setTextBackend(&cx::bricksTextBackend());

        TodoHarness harness(host.size(), 16);

        for (u32 i = 0; i < 16u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "gl item %u", static_cast<unsigned>(i));

            harness.model().add(cx::StringView(text, static_cast<size_t>(length)));
        }

        cx::ViewRoot& root = harness.viewRoot();
        cx::DrawList& list = harness.lastFrame();

        root.invalidate();
        harness.pump();

        u64 frames = 0;
        u64 presentedRects = 0;

        for (u32 i = 0; i < 3u; ++i) {
            harness.arrange();
            root.invalidate();
            list.clear();
            if (!root.paint(list)) {
                break;
            }

            cx::Damage taken{};
            root.takeDamage(taken);
            presentedRects += static_cast<u64>(taken.count());
            renderer.draw(list, taken.rects(), taken.count());
            host.glSurface()->swap();
            ++frames;
        }

        const u64 allocBase = heapInUse();
        u64 idleFrames = 0;
        u64 idleActions = 0;

        for (u32 i = 0; i < 50u; ++i) {
            cx::Event event;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    continue;
                }

                ++idleActions;
                root.handle(event);
            }

            if (root.frameNeeded()) {
                ++idleFrames;
                list.clear();
                if (root.paint(list)) {
                    renderer.draw(list);
                    host.glSurface()->swap();
                } else {
                    root.frame().run();
                }
            }

            host.wait(cx::nowUs() + 2000u);
        }

        const u64 idleAllocDelta = heapInUse() - allocBase;

        printf(
            "todo gl-idle ok frames=%llu idle_frames=%llu idle_actions=%llu idle_pool_alloc_delta=%llu presented_rects=%llu renderer=%s\n",
            static_cast<unsigned long long>(frames),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idleAllocDelta),
            static_cast<unsigned long long>(presentedRects),
            todo_gl::rendererName()
        );

        return (frames > 0u && idleFrames == 0u && idleActions == 0u && idleAllocDelta == 0u) ? 0 : 1;
#else
        fprintf(stderr, "todo: --gl-idle needs a GL build\n");
        return 2;
#endif
    }

    int runInteractive(cx::Host& host, bool useGl) {
        TodoScene scene;
        cx::ViewRoot& root = scene.viewRoot();
        cx::DrawList drawList;
        stl::Buffer pixels;
        cx::Canvas canvas{0, 0, 0, nullptr};

        const auto resizeCanvas = [&pixels, &canvas](cx::Size size) {
            const i32 width = static_cast<i32>(size.w);
            const i32 height = static_cast<i32>(size.h);
            const i32 stride = width > 0 ? width * 4 : 0;
            const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(height > 0 ? height : 0);

            if (bytes == 0) {
                canvas = cx::Canvas{0, 0, 0, nullptr};
                return;
            }

            pixels.zero(bytes);
            u8* data = static_cast<u8*>(pixels.mutData());

            canvas = cx::Canvas{width, height, stride, data};
        };

        cx::gl::GlRenderer glRenderer;
        bool glReady = false;

        if (useGl) {
            if (!host.enableGl() || !glRenderer.init(*host.glSurface())) {
                fprintf(stderr, "todo: --gl needs a GL context on this host\n");
                return 2;
            }

            glRenderer.setTextBackend(&cx::bricksTextBackend());
            glReady = true;
        }

        resizeCanvas(host.size());
        scene.arrange(host.size());

        for (;;) {
            cx::Event event;
            bool quit = false;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    quit = true;
                    break;
                }
                if (event.type == cx::EventType::Resize) {
                    resizeCanvas(event.size);
                    if (glReady) {
                        glRenderer.resize(static_cast<i32>(event.size.w), static_cast<i32>(event.size.h));
                    }
                    scene.arrange(event.size);
                    root.invalidate();
                    continue;
                }

                root.handle(event);
            }

            if (quit) {
                break;
            }

            if (root.frameNeeded()) {
                // Arrange after handling input: the list rebinds its visible row
                // window to the new scroll offset / row count here.
                scene.arrange(host.size());
                drawList.clear();

                if (root.paint(drawList)) {
                    if (glReady) {
                        cx::Damage taken{};
                        root.takeDamage(taken);
                        glRenderer.draw(drawList, taken.rects(), taken.count());
                        host.glSurface()->swap();
                    } else {
                        cx::rasterize(drawList, canvas, &cx::bricksTextBackend());
                        host.present(canvas);
                    }
                } else {
                    // Only a pending action or deadline can get here; run it so
                    // the loop cannot spin.
                    root.frame().run();
                }
            } else {
                // Idle: sleep until an event or the next frame deadline. No
                // polling loop, no requested frame.
                host.wait(root.frame().nextDeadline());
            }
        }

        return 0;
    }
}

int main(int argc, char** argv) {
    bool forceHeadless = false;
    bool inspector = false;
    bool bench = false;
    bool bench4k = false;
    bool compare = false;
    bool glIdle = false;
    bool gl = false;
    bool a11y = false;
    bool haveTextOption = false;
    stl::StringView textOption;
    cx::ThemeKind theme = cx::ThemeKind::Light;

    for (int i = 1; i < argc; ++i) {
        const stl::StringView arg(argv[i]);

        if (arg == u8"--headless") {
            forceHeadless = true;
            continue;
        }
        if (arg == u8"--inspector") {
            inspector = true;
            continue;
        }
        const stl::StringView themePrefix(u8"--theme=");

        if (arg.startsWith(themePrefix)) {
            // suffix(n) is the last n bytes, so take everything after the prefix.
            const stl::StringView value = arg.suffix(arg.length() - themePrefix.length());

            if (value == u8"light") {
                theme = cx::ThemeKind::Light;
            } else if (value == u8"dark") {
                theme = cx::ThemeKind::Dark;
            } else {
                fprintf(stderr, "todo: --theme must be light or dark\n");
                return 2;
            }
            continue;
        }
        if (arg == u8"--bench") {
            bench = true;
            continue;
        }
        if (arg == u8"--bench4k") {
            bench4k = true;
            continue;
        }
        if (arg == u8"--compare") {
            compare = true;
            continue;
        }
        if (arg == u8"--gl-idle") {
            glIdle = true;
            continue;
        }
        if (arg == u8"--gl") {
            gl = true;
            continue;
        }
        if (arg == u8"--a11y") {
            a11y = true;
            continue;
        }
        if (arg.startsWith(u8"--text=")) {
            haveTextOption = true;
            textOption = arg.suffix(arg.length() - 7u);
            continue;
        }

        fprintf(stderr, "todo: unknown argument (supported: --headless, --inspector, --theme=light|dark, --text=ttf|pango|stub, --bench, --bench4k, --compare, --gl-idle, --gl, --a11y)\n");
        return 2;
    }

    // The theme before any tree is built: bricks read the tokens (padding, gap,
    // text style, colors) while constructing and painting.
    cx::setTheme(theme);

    // The real font when this build and host have SDL_ttf; the deterministic
    // stub otherwise (a missing font file also keeps the stub). This must happen
    // before any tree is built: the list reads the line height while it is
    // constructed.
    cx::SdlTtfBackend ttf;
#if CX_PANGO_COMPILED_IN
    cx::PangoTextBackend pango;
#endif

    if (haveTextOption && textOption == u8"pango") {
#if CX_PANGO_COMPILED_IN
        if (!pango.valid()) {
            fprintf(stderr, "todo: --text=pango is unavailable (Pango/font not found)\n");
            return 2;
        }
        cx::setBricksTextBackend(&pango);
#else
        fprintf(stderr, "todo: --text=pango is unavailable in this build\n");
        return 2;
#endif
    } else if (haveTextOption && textOption == u8"stub") {
        // The deterministic stub stays installed.
    } else if (!haveTextOption || textOption == u8"ttf") {
        if (ttf.valid()) {
            cx::setBricksTextBackend(&ttf);
        } else if (haveTextOption) {
            fprintf(stderr, "todo: --text=ttf is unavailable (SDL_ttf/font not found)\n");
            return 2;
        }
    } else {
        fprintf(stderr, "todo: --text must be ttf, pango or stub\n");
        return 2;
    }

    if (inspector) {
        return runInspector();
    }

    if (a11y) {
        return runA11y();
    }

    if (glIdle) {
        return runGlIdle();
    }

    if (compare) {
        return runCompare();
    }

    if (bench || bench4k) {
        return runBench(bench4k);
    }

    if (!forceHeadless && cx::sdl3Compiled) {
        cx::SDL3Host host(cx::HostConfig{u8"cxmol todo", todoDefaultWindow, 1.0f});

        if (host.available()) {
            return runInteractive(host, gl);
        }
    }

    return runHeadlessCheck();
}
