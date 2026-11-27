// The M0 counter app: a button and a number, side by side. Clicking the button
// increments the number through a `cx::Mem<u32>`.
//
// Mode selection:
//   ./counter              headless self-check by default; when a real window
//                          can be created (SDL3 elsewhere, the native Win32
//                          host on Windows), an interactive window runs
//                          instead;
//   ./counter --headless   always the headless self-check, no display needed.
//
// The self-check builds the UI, injects one synthetic click into a
// `cx::HeadlessHost`, pumps handle/paint/rasterize/present until the tree is
// settled, measures the idle window, prints one machine-readable summary line
// and exits 0. Any gate violation prints a message to stderr and exits 1.

#include <mol/host/headless.h>
#include <mol/host/host.h>
#include <mol/host/sdl3.h>

#if defined(_WIN32)
#include <mol/host/win32.h>
#endif
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/time/clock.h>

#include <app/counter/counter_scene.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>

#include <stdio.h>

namespace {
    constexpr u64 selfCheckIdleMicros = 5000;

    void printSummary(u32 value, u64 frames, u64 presents, u64 clickFrames, u64 clickActions, u64 clickAllocDelta, u64 idleFrames, u64 idleActions, u64 idleAllocDelta) {
        printf(
            "counter headless ok value=%u frames=%llu presents=%llu click_frames=%llu click_actions=%llu click_pool_alloc_delta=%llu idle_frames=%llu "
            "idle_actions=%llu idle_pool_alloc_delta=%llu\n",
            value,
            static_cast<unsigned long long>(frames),
            static_cast<unsigned long long>(presents),
            static_cast<unsigned long long>(clickFrames),
            static_cast<unsigned long long>(clickActions),
            static_cast<unsigned long long>(clickAllocDelta),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idleAllocDelta)
        );
    }

    // Window-less gate: one click must increment the number in 1..2 frames
    // without a single pool allocation, the painted dump must show the new
    // value, and the idle window must run zero frames and zero actions.
    int runHeadlessCheck() {
        CounterHarness harness;
        CounterScene& scene = harness.scene();
        cx::ViewRoot& root = scene.viewRoot();
        cx::HeadlessHost& host = harness.host();

        if (root.frameNeeded() || root.dirty()) {
            fprintf(stderr, "counter: warm-up paint left the tree unsettled\n");
            return 1;
        }

        const u64 framesBase = root.frame().frames();
        const u64 actionsBase = root.frame().actionsRun();
        const u64 allocBase = scene.memPool().allocations();
        const u64 presentsBase = host.presentCount();

        harness.clickButton();
        harness.pump();

        const u32 value = scene.value();
        const u64 clickFrames = root.frame().frames() - framesBase;
        const u64 clickActions = root.frame().actionsRun() - actionsBase;
        const u64 clickAllocDelta = scene.memPool().allocations() - allocBase;
        const u64 clickPresents = host.presentCount() - presentsBase;

        stl::Buffer dump;
        harness.lastFrame().toText(dump);
        const bool dumpHasValue = stl::StringView(dump).search(u8"\"1\"") != nullptr;

        // The idle window only means something when nothing is pending. A
        // vacuously idle host (work already latched) would measure that work,
        // not the idle path, so fail loudly on any leftover frame activity.
        if (root.frameNeeded() || root.dirty()) {
            fprintf(stderr, "counter: idle gate precondition failed: frame work is still pending\n");
            return 1;
        }
        if (root.frame().pending() != 0u) {
            fprintf(stderr, "counter: idle gate precondition failed: %llu actions still queued\n", static_cast<unsigned long long>(root.frame().pending()));
            return 1;
        }
        if (root.frame().nextDeadline() != cx::foreverUs) {
            fprintf(stderr, "counter: idle gate precondition failed: next deadline is not cx::foreverUs\n");
            return 1;
        }

        const u64 idleFramesBase = root.frame().frames();
        const u64 idleActionsBase = root.frame().actionsRun();
        const u64 idleAllocBase = scene.memPool().allocations();
        const bool idleReady = harness.idleWait(selfCheckIdleMicros);
        const u64 idleFrames = root.frame().frames() - idleFramesBase;
        const u64 idleActions = root.frame().actionsRun() - idleActionsBase;
        const u64 idleAllocDelta = scene.memPool().allocations() - idleAllocBase;

        const u64 frames = root.frame().frames();
        const u64 presents = host.presentCount();

        if (value != 1u) {
            fprintf(stderr, "counter: click did not increment the number (value=%u)\n", value);
            return 1;
        }
        if (clickFrames < 1u || clickFrames > 2u) {
            fprintf(stderr, "counter: click produced %llu frames, expected 1..2\n", static_cast<unsigned long long>(clickFrames));
            return 1;
        }
        if (clickPresents != clickFrames) {
            fprintf(stderr, "counter: click presented %llu frames, expected one present per painted frame\n", static_cast<unsigned long long>(clickPresents));
            return 1;
        }
        if (clickAllocDelta != 0u) {
            fprintf(stderr, "counter: click frame allocated %llu pool blocks, expected 0\n", static_cast<unsigned long long>(clickAllocDelta));
            return 1;
        }
        if (!dumpHasValue) {
            fprintf(stderr, "counter: painted dump does not contain the new number\n");
            return 1;
        }
        if (idleReady) {
            fprintf(stderr, "counter: idle wait reported a queued event\n");
            return 1;
        }
        if (idleFrames != 0u) {
            fprintf(stderr, "counter: idle window ran %llu frames, expected 0\n", static_cast<unsigned long long>(idleFrames));
            return 1;
        }
        if (idleActions != 0u) {
            fprintf(stderr, "counter: idle window ran %llu actions, expected 0\n", static_cast<unsigned long long>(idleActions));
            return 1;
        }
        if (idleAllocDelta != 0u) {
            fprintf(stderr, "counter: idle window allocated %llu pool blocks, expected 0\n", static_cast<unsigned long long>(idleAllocDelta));
            return 1;
        }

        printSummary(value, frames, presents, clickFrames, clickActions, clickAllocDelta, idleFrames, idleActions, idleAllocDelta);
        return 0;
    }

    // Interactive window: the same scene and the same Mem wiring as the
    // headless check. Events go through `ViewRoot::handle`, frames through
    // paint/rasterize/present, and an idle loop sleeps in Host::wait instead of
    // spinning.
    int runInteractive(cx::Host& host) {
        CounterScene scene{host.size()};
        cx::DrawList drawList;
        stl::Buffer pixels;
        cx::Canvas canvas{0, 0, 0, nullptr};

        auto resizeCanvas = [&](cx::Size size) {
            const i32 width = static_cast<i32>(size.w);
            const i32 height = static_cast<i32>(size.h);
            const i32 stride = width > 0 ? width * 4 : 0;
            const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(height > 0 ? height : 0);

            if (bytes == 0) {
                canvas = cx::Canvas{0, 0, 0, nullptr};
                return;
            }

            // Zero the whole buffer: the rasterizer writes only covered pixels
            // and present() copies whole rows, so uninitialized heap bytes would
            // reach the window.
            pixels.zero(bytes);
            u8* data = static_cast<u8*>(pixels.mutData());

            canvas = cx::Canvas{width, height, stride, data};
        };

        resizeCanvas(host.size());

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
                    scene.layout(event.size);
                    scene.viewRoot().invalidate();
                    continue;
                }

                scene.handle(event);
            }

            if (quit) {
                break;
            }

            // Apply the cursor the hover chain asks for (a button shows Hand).
            host.setCursor(scene.viewRoot().cursor());

            if (scene.viewRoot().frameNeeded()) {
                drawList.clear();

                if (scene.viewRoot().paint(drawList)) {
                    cx::rasterize(drawList, canvas);
                    host.present(canvas);
                } else {
                    // Only a pending action or deadline can get here; run it
                    // so the loop cannot spin.
                    scene.viewRoot().frame().run();
                }
            } else {
                // Idle: sleep until an event or the next frame deadline. No
                // polling loop, no requested frame.
                host.wait(scene.viewRoot().frame().nextDeadline());
            }
        }

        return 0;
    }
}

int main(int argc, char** argv) {
    bool forceHeadless = false;

    for (int i = 1; i < argc; ++i) {
        const stl::StringView arg(argv[i]);

        if (arg == u8"--headless") {
            forceHeadless = true;
            continue;
        }

        fprintf(stderr, "counter: unknown argument (only --headless is supported)\n");
        return 2;
    }

    if (!forceHeadless) {
#if defined(_WIN32)
        // On Windows the interactive window is the native Win32 host; SDL3 is
        // not part of the cross build.
        cx::Win32Host host(cx::HostConfig{u8"cxmol counter", counterDefaultWindow, 1.0f});

        if (host.available()) {
            host.show();
            return runInteractive(host);
        }
#else
        if (cx::sdl3Compiled) {
            cx::SDL3Host host(cx::HostConfig{u8"cxmol counter", counterDefaultWindow, 1.0f});

            if (host.available()) {
                return runInteractive(host);
            }
        }
#endif
    }

    return runHeadlessCheck();
}
