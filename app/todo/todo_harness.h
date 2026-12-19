#pragma once

// The todo scene and a window-less harness for it.
//
// `TodoScene` owns the model, the generated view tree and the root, and knows
// nothing about a host: the interactive SDL3 loop, the headless self-check and
// the unit tests all build the same scene and drive it with the same
// handle -> arrange -> paint -> rasterize order.
//
// `TodoHarness` adds a `cx::HeadlessHost`, the frame DrawList and the present
// canvas. Tests and `main.cpp --headless` drive the loop through it, so the
// self-check and the unit tests exercise identical code.
//
// Header-only on purpose (the test binary does not link app .cpp files).

#include <app/todo/todo_base.h>
#include <app/todo/todo_list.h>
#include <app/todo/todo_model.h>

#include <mol/bricks/theme.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

inline constexpr cx::Size todoDefaultWindow{1000.0f, 700.0f};

// Presentation choices owned by the app run (one per process invocation),
// installed on every root the run builds. No library-global theme or backend.
struct TodoPresentation {
    cx::ThemeKind kind = cx::ThemeKind::Light;
    cx::TextBackend* backend = nullptr;
};

class TodoScene {
public:
    explicit TodoScene(u32 itemCapacity = TodoModel::defaultItemCapacity, TodoPresentation const* presentation = nullptr)
        : model_(itemCapacity) {
        if (presentation != nullptr) {
            root_.setTheme(presentation->kind);
            root_.setTextBackend(presentation->backend);
        }

        app_ = root_.make<TodoApp>();

        // Before setRoot(): the generated bind() re-binds this same Mem into the
        // list, and the list exists only after that bind().
        app_->setModel(&model_);

        root_.setRoot(app_);

        // Now Items() exists; the row factory closes over the list and captures
        // the model on the first arrange.
        app_->wire();
    }

    TodoScene(const TodoScene&) = delete;
    TodoScene& operator=(const TodoScene&) = delete;

    TodoApp& app() noexcept {
        return *app_;
    }

    const TodoApp& app() const noexcept {
        return *app_;
    }

    TodoModel& model() noexcept {
        return model_;
    }

    const TodoModel& model() const noexcept {
        return model_;
    }

    cx::ViewRoot& viewRoot() noexcept {
        return root_;
    }

    // Arranges the page to the whole window. The List contract requires this
    // after handling input: it rebinds the visible row window to the new scroll
    // offset / row count.
    void arrange(cx::Size window) {
        app_->arrange(cx::Rect{0.0f, 0.0f, window.w, window.h});
    }

    // Window point of a view's centre. Views inside the virtualized list store
    // their bounds in content coordinates, so the list's scroll offset is
    // subtracted; page-level views are used as stored.
    cx::Point screenCenter(const cx::View* view) const {
        const cx::Point stored = view->bounds().center();

        if (!insideList(view)) {
            return stored;
        }

        const cx::Point scroll = app_->Items()->scrollOffset();

        return cx::Point{stored.x - scroll.x, stored.y - scroll.y};
    }

    bool insideList(const cx::View* view) const {
        for (const cx::View* node = view; node != nullptr; node = node->parent()) {
            if (node == app_->Items()) {
                return true;
            }
        }

        return false;
    }

    // The slot-th pooled row view of the list, or null.
    TodoRow* rowView(u32 slot) const {
        if (slot >= app_->Items()->childCount()) {
            return nullptr;
        }

        return static_cast<TodoRow*>(app_->Items()->child(slot));
    }

private:
    // Destruction order (reversed): the tree dies before the model its rows
    // point at.
    TodoModel model_;
    cx::ViewRoot root_;
    TodoApp* app_ = nullptr;
};

class TodoHarness {
public:
    explicit TodoHarness(cx::Size windowSize = todoDefaultWindow, u32 itemCapacity = TodoModel::defaultItemCapacity, TodoPresentation const* presentation = nullptr)
        : host_(cx::HostConfig{u8"cxmol todo", windowSize, 1.0f})
        , scene_(itemCapacity, presentation)
        , window_(windowSize) {
        resizeCanvas(windowSize);
        arrange();
        pump();
    }

    TodoHarness(const TodoHarness&) = delete;
    TodoHarness& operator=(const TodoHarness&) = delete;

    TodoScene& scene() noexcept {
        return scene_;
    }

    const TodoScene& scene() const noexcept {
        return scene_;
    }

    TodoApp& app() noexcept {
        return scene_.app();
    }

    const TodoApp& app() const noexcept {
        return scene_.app();
    }

    TodoModel& model() noexcept {
        return scene_.model();
    }

    const TodoModel& model() const noexcept {
        return scene_.model();
    }

    cx::ViewRoot& viewRoot() noexcept {
        return scene_.viewRoot();
    }

    cx::HeadlessHost& host() noexcept {
        return host_;
    }

    cx::Size window() const noexcept {
        return window_;
    }

    void arrange() {
        scene_.arrange(window_);
    }

    // Drains the event queue, handles every event, then arranges, paints,
    // rasterizes and presents until the root has no frame left. Returns the
    // number of presents, i.e. painted frames.
    u64 pump() {
        cx::Event event;

        while (host_.poll(event)) {
            if (event.type == cx::EventType::Quit) {
                continue;
            }
            if (event.type == cx::EventType::Resize) {
                window_ = event.size;
                resizeCanvas(event.size);
                scene_.viewRoot().invalidate();
                continue;
            }

            scene_.viewRoot().handle(event);
        }

        u64 presents = 0;

        while (scene_.viewRoot().frameNeeded()) {
            arrange();
            drawList_.clear();

            if (scene_.viewRoot().paint(drawList_)) {
                cx::rasterize(drawList_, canvas_, &scene_.viewRoot().textBackend());
                host_.present(canvas_);
                ++presents;
            } else {
                // A pending frame without a dirty tree can only come from a
                // scheduled action or deadline; run it so the loop terminates.
                scene_.viewRoot().frame().run();
            }
        }

        return presents;
    }

    // Waits with an empty event queue for `micros`. A settled scene must not
    // produce a frame: the wait returns false after the timeout.
    bool idleWait(u64 micros) {
        return host_.wait(cx::nowUs() + micros);
    }

    // ---- scripted input ---------------------------------------------------

    void click(cx::Point point) {
        host_.injectMouseMove(point);
        host_.injectMouseDown(cx::MouseButton::Left, point);
        host_.injectMouseUp(cx::MouseButton::Left, point);
    }

    void key(cx::Key code, cx::Mods mods = cx::Mods::None) {
        host_.injectKeyDown(code, mods);
        host_.injectKeyUp(code, mods);
    }

    void wheel(cx::Point point, cx::f32 x, cx::f32 y) {
        host_.injectWheel(point, cx::Point{x, y});
    }

    // Types ASCII letters, digits and spaces through Key events (the M1 Key enum
    // has no punctuation). Uppercase letters are typed with Shift.
    void typeText(stl::StringView text) {
        for (u8 ch : text) {
            if (ch >= u8'a' && ch <= u8'z') {
                key(static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(ch - u8'a')));
            } else if (ch >= u8'A' && ch <= u8'Z') {
                key(static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(ch - u8'A')), cx::Mods::Shift);
            } else if (ch >= u8'0' && ch <= u8'9') {
                key(static_cast<cx::Key>(static_cast<u16>(cx::Key::Digit0) + static_cast<u16>(ch - u8'0')));
            } else if (ch == u8' ') {
                key(cx::Key::Space);
            }
        }
    }

    // ---- frame access -----------------------------------------------------

    // Commands of the most recently painted frame; valid until the next paint.
    cx::DrawList& lastFrame() noexcept {
        return drawList_;
    }

    cx::Canvas canvas() const noexcept {
        return canvas_;
    }

private:
    void resizeCanvas(cx::Size size) {
        const i32 width = static_cast<i32>(size.w);
        const i32 height = static_cast<i32>(size.h);
        const i32 stride = width > 0 ? width * 4 : 0;
        const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(height > 0 ? height : 0);

        if (bytes == 0) {
            canvas_ = cx::Canvas{0, 0, 0, nullptr};
            return;
        }

        // Zero the whole buffer: the rasterizer writes only covered pixels and
        // present() copies whole rows, so uninitialized bytes would show up.
        pixels_.zero(bytes);
        u8* data = static_cast<u8*>(pixels_.mutData());

        canvas_ = cx::Canvas{width, height, stride, data};
    }

    // Declaration order is destruction order (reversed): the scene (and its
    // tree) dies before the canvas and the host.
    cx::HeadlessHost host_;
    TodoScene scene_;
    cx::DrawList drawList_;
    stl::Buffer pixels_;
    cx::Canvas canvas_{0, 0, 0, nullptr};
    cx::Size window_{};
};
