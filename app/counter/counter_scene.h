#pragma once

// The M0 counter scene: a button and a number side by side. Clicking the
// button increments a `cx::Mem<u32>`, the number view reads it, and a Mem
// subscription invalidates the view tree so the click produces exactly one
// frame.
//
// The scene is header-only on purpose: the build discovers `app/*/main.cpp`
// as the program sources and `app/*/*_ut.cpp` for the test binary, so a
// separate `counter_scene.cpp` would not be linked into the tests. Every
// function here is a class member (implicitly inline) or `inline`.
//
// Views are wired by hand in `bind()`; there is no `.view.tree` and no
// codegen. All Mem nodes, subscriptions and view nodes are created while the
// tree is built, never inside a frame.

#include <mol/frame/frame.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#include <mol/mem/mem.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/fmt.h>
#include <std/str/view.h>
#include <std/sys/types.h>

// ---- typed layout tokens (no CSS-like string maps) -------------------------

inline constexpr cx::Size counterDefaultWindow{480.0f, 240.0f};

inline constexpr cx::f32 counterPanelPadding = 16.0f;
inline constexpr cx::f32 counterGap = 12.0f;
inline constexpr cx::f32 counterInsetX = 12.0f;
inline constexpr cx::f32 counterInsetY = 8.0f;
inline constexpr cx::f32 counterRadius = 4.0f;

inline constexpr cx::TextStyle counterTextStyle{16.0f};

inline constexpr cx::Color counterBackground = cx::rgb(18, 20, 26);
inline constexpr cx::Color counterButtonSurface = cx::rgb(64, 110, 210);
inline constexpr cx::Color counterButtonText = cx::rgb(245, 245, 250);
inline constexpr cx::Color counterNumberSurface = cx::rgb(32, 36, 46);
inline constexpr cx::Color counterNumberText = cx::rgb(235, 240, 255);

// Initial value compute of the counter Mem. The button writes later values
// with Mem::set; the compute function only seeds the node (and would run again
// only if something explicitly invalidated it).
inline u32 counterInitialValue(void* ctx) {
    (void)ctx;
    return 0;
}

// A label button: paints a rounded surface and its text, and on a left mouse
// button press writes `value + 1` into the counter Mem.
class CounterButton final: public cx::View {
public:
    CounterButton(cx::Mem<u32>* value, cx::StubTextBackend* backend, stl::StringView label)
        : value_(value)
        , backend_(backend)
        , label_(label) {
    }

    cx::Size measureContent(cx::Constraints constraints) const override {
        const cx::f32 labelWidth = backend_->measure(label_, counterTextStyle);
        const cx::TextMetrics metrics = backend_->metrics(counterTextStyle);
        const cx::Size desired{labelWidth + 2.0f * counterInsetX, metrics.lineHeight + 2.0f * counterInsetY};

        return cx::clampSize(desired, constraints);
    }

    void paint(cx::DrawList& out) const override {
        const cx::Rect box = bounds();
        const cx::TextMetrics metrics = backend_->metrics(counterTextStyle);

        out.round(box, counterRadius, counterButtonSurface);
        out.text(cx::Point{box.x + counterInsetX, box.y + counterInsetY + metrics.ascent}, label_, counterButtonText);
    }

    bool onEvent(cx::Event const& event) override {
        if (event.type != cx::EventType::MouseDown || event.button != cx::MouseButton::Left) {
            return false;
        }

        value_->set(value_->get() + 1u);
        return true;
    }

private:
    cx::Mem<u32>* value_;
    cx::StubTextBackend* backend_;
    stl::StringView label_;
};

// The number readout: paints a rounded surface and the current Mem value.
//
// The text is formatted into a member buffer because `DrawList::text` stores a
// non-owning view; the buffer is `mutable` so the const `paint()` can refill
// it. The bytes stay valid until the next paint, which is enough for the dump
// and the rasterizer.
class CounterNumber final: public cx::View {
public:
    CounterNumber(cx::Mem<u32>* value, cx::StubTextBackend* backend)
        : value_(value)
        , backend_(backend) {
    }

    ~CounterNumber() override {
        // The subscription is dropped explicitly on destruction; the Mem pool
        // also drops it if the pool dies first (unlisten is safe on a dead
        // node).
        if (subscription_ != cx::noSubscription) {
            value_->unlisten(subscription_);
        }
    }

    cx::Size measureContent(cx::Constraints constraints) const override {
        // Reserve room for the widest value the scene expects (four digits);
        // the readout therefore does not change width while counting and
        // measure stays independent of the live value.
        const cx::f32 digitsWidth = backend_->measure(u8"0000", counterTextStyle);
        const cx::TextMetrics metrics = backend_->metrics(counterTextStyle);
        const cx::Size desired{digitsWidth + 2.0f * counterInsetX, metrics.lineHeight + 2.0f * counterInsetY};

        return cx::clampSize(desired, constraints);
    }

    void paint(cx::DrawList& out) const override {
        const cx::Rect box = bounds();
        const cx::TextMetrics metrics = backend_->metrics(counterTextStyle);

        out.round(box, counterRadius, counterNumberSurface);

        u8* end = static_cast<u8*>(stl::formatU64Base10(value_->get(), digits_));
        text_ = stl::StringView(digits_, static_cast<size_t>(end - digits_));
        out.text(cx::Point{box.x + counterInsetX, box.y + counterInsetY + metrics.ascent}, text_, counterNumberText);
    }

    // Manual bind: one subscription on the Mem read by this view. The listener
    // invalidates the view root, which is the mem -> view -> frame path.
    void bind() override {
        if (subscription_ != cx::noSubscription) {
            return;
        }

        subscription_ = value_->listen(&CounterNumber::onValueChanged, this);
    }

    // The live value, for tests and for the app's summary.
    u32 value() {
        return value_->get();
    }

private:
    static void onValueChanged(void* ctx) {
        auto* self = static_cast<CounterNumber*>(ctx);
        cx::ViewRoot* owner = self->root();

        if (owner) {
            owner->invalidate();
        }
    }

    cx::Mem<u32>* value_;
    cx::StubTextBackend* backend_;
    cx::MemSubscription subscription_ = cx::noSubscription;
    mutable u8 digits_[24]{};
    mutable stl::StringView text_{};
};

// Horizontal container: children left to right at their measured size, with
// `counterGap` between them. Deterministic and independent of the window size
// (children keep their measured width; extra space stays unused on the right).
class CounterPanel final: public cx::View {
public:
    // The panel paints the window background; children draw on top of it in
    // insertion order.
    void paint(cx::DrawList& out) const override {
        out.rect(bounds(), counterBackground);
    }

    cx::Size measureContent(cx::Constraints constraints) const override {
        cx::f32 width = 0.0f;
        cx::f32 height = 0.0f;

        for (size_t i = 0; i < childCount(); ++i) {
            const cx::Size size = child(i)->measure(constraints);

            width += size.w;
            if (i + 1 < childCount()) {
                width += counterGap;
            }
            if (size.h > height) {
                height = size.h;
            }
        }

        return cx::clampSize(cx::Size{width, height}, constraints);
    }

    void arrangeContent(cx::Rect content) override {
        cx::f32 x = content.x;

        for (size_t i = 0; i < childCount(); ++i) {
            const cx::f32 remaining = content.right() > x ? content.right() - x : 0.0f;
            const cx::Size size = child(i)->measure(cx::Constraints{remaining, content.h});

            child(i)->arrange(cx::Rect{x, content.y, size.w, size.h});
            x += size.w + counterGap;
        }
    }
};

// Owns the counter Mem, the view pool/root and the scene nodes. Build it once,
// then drive a host loop with `viewRoot()`.
class CounterScene {
public:
    explicit CounterScene(cx::Size windowSize) {
        // The counter value: a Mem<u32> seeded by a compute function; the
        // button rewrites it with Mem::set.
        value_ = mem_.make<u32>(&counterInitialValue, nullptr);

        button_ = root_.make<CounterButton>(value_, &backend_, u8"count");
        number_ = root_.make<CounterNumber>(value_, &backend_);
        panel_ = root_.make<CounterPanel>();

        panel_->setPadding(counterPanelPadding);
        panel_->addChild(button_);
        panel_->addChild(number_);

        // Attaches the tree, points every node at the root and runs bindTree(),
        // which installs the Mem subscription.
        root_.setRoot(panel_);
        layout(windowSize);
    }

    CounterScene(const CounterScene&) = delete;
    CounterScene& operator=(const CounterScene&) = delete;

    // Arranges the tree to the window. Allocates nothing and is deterministic;
    // call it on resize (outside a frame).
    void layout(cx::Size windowSize) {
        panel_->arrange(cx::Rect{0.0f, 0.0f, windowSize.w, windowSize.h});
    }

    cx::ViewRoot& viewRoot() noexcept {
        return root_;
    }

    const cx::ViewRoot& viewRoot() const noexcept {
        return root_;
    }

    cx::Pool& memPool() noexcept {
        return mem_;
    }

    cx::Mem<u32>* valueMem() noexcept {
        return value_;
    }

    u32 value() {
        return value_->get();
    }

    cx::Rect buttonBounds() const noexcept {
        return button_->bounds();
    }

    bool handle(cx::Event const& event) {
        return root_.handle(event);
    }

private:
    // Declaration order is destruction order (the reverse). backend_ must
    // outlive root_: every view holds a StubTextBackend*. root_ must die before
    // mem_ so a CounterNumber destructor can still unlisten its Mem node
    // (unlisten is also safe on a dead node, but the live order is clearer).
    cx::StubTextBackend backend_{};
    cx::Pool mem_;
    cx::ViewRoot root_;
    cx::Mem<u32>* value_ = nullptr;
    CounterButton* button_ = nullptr;
    CounterNumber* number_ = nullptr;
    CounterPanel* panel_ = nullptr;
};

// A window-less harness: a HeadlessHost plus the scene, the frame DrawList and
// the present canvas. It performs one warm-up paint in its constructor, so
// capacities and the first frame counters are settled before a test or the
// headless self-check takes a baseline.
class CounterHarness {
public:
    explicit CounterHarness(cx::Size windowSize = counterDefaultWindow)
        : host_(cx::HostConfig{u8"counter", windowSize, 1.0f})
        , scene_(windowSize) {
        resizeCanvas(windowSize);
        pump();
    }

    CounterHarness(const CounterHarness&) = delete;
    CounterHarness& operator=(const CounterHarness&) = delete;

    cx::HeadlessHost& host() noexcept {
        return host_;
    }

    CounterScene& scene() noexcept {
        return scene_;
    }

    cx::Point buttonCenter() const {
        return scene_.buttonBounds().center();
    }

    // One full click gesture on the button: move, press, release.
    void clickButton() {
        const cx::Point center = buttonCenter();

        host_.injectMouseMove(center);
        host_.injectMouseDown(cx::MouseButton::Left, center);
        host_.injectMouseUp(cx::MouseButton::Left, center);
    }

    // A press/release pair anywhere else. The release keeps the last mouse
    // position.
    void clickAt(cx::Point point) {
        host_.injectMouseDown(cx::MouseButton::Left, point);
        host_.injectMouseUp(cx::MouseButton::Left);
    }

    // Drains the event queue, handles every event, then paints, rasterizes and
    // presents until the root has no frame left. Returns the number of
    // presents, i.e. painted frames.
    u64 pump() {
        cx::Event event;

        while (host_.poll(event)) {
            if (event.type == cx::EventType::Quit) {
                continue;
            }
            if (event.type == cx::EventType::Resize) {
                resizeCanvas(event.size);
                scene_.layout(event.size);
                scene_.viewRoot().invalidate();
                continue;
            }

            scene_.handle(event);
        }

        u64 presents = 0;

        while (scene_.viewRoot().frameNeeded()) {
            drawList_.clear();

            if (scene_.viewRoot().paint(drawList_)) {
                cx::rasterize(drawList_, canvas_);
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

    // Resizes the present canvas without painting. Exposed so a test can prove
    // that the resize path zero-initializes the whole buffer before any draw
    // command touches it.
    void resizeCanvasTo(cx::Size size) {
        resizeCanvas(size);
    }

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

        // zero() grows to `bytes`, sets the used length and zeroes the whole
        // buffer. A fresh or grown canvas is transparent black: raster writes
        // only covered pixels and present() copies whole rows, so uninitialized
        // storage would leak straight into the presented image.
        pixels_.zero(bytes);
        u8* data = static_cast<u8*>(pixels_.mutData());

        canvas_ = cx::Canvas{width, height, stride, data};
    }

    cx::HeadlessHost host_;
    CounterScene scene_;
    cx::DrawList drawList_;
    stl::Buffer pixels_;
    cx::Canvas canvas_{0, 0, 0, nullptr};
};
