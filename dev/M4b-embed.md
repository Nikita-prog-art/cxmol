# M4b — Qt6 and GTK4 embedding adapters

Track: embedding adapters. Branch `wt-4b-embed`. Builds on the platform-free
`cx::EmbedHost` from M3c §9 without changing a single `EmbedHost` semantic.

## 1. What was added

| File | Role |
| --- | --- |
| `mol/host/qt6.h` / `qt6.cpp` | `cx::Qt6Surface` (a `QWidget` subclass) and `cx::Qt6Embed` (a `Host`) |
| `mol/host/gtk4.h` / `gtk4.cpp` | `cx::Gtk4Surface` (a `GtkDrawingArea` plus event controllers) and `cx::Gtk4Embed` (a `Host`) |
| `mol/host/qt6_ut.cpp` | pure mapping tests (always compiled) + live Qt6 tests |
| `mol/host/gtk4_ut.cpp` | pure mapping tests (always compiled) + live GTK4 tests |
| `build.py` | optional `pkg_config("Qt6Widgets")` / `pkg_config("gtk4")`, toolkit defines, source filtering |

The headers never include toolkit headers. They forward-declare `QWidget`,
`GtkWidget` and `cairo_t` and keep the implementation behind an opaque
`Qt6SurfaceImpl` / `Gtk4SurfaceImpl`, so every mol TU that includes them stays
toolkit-free. The adapters are compiled only when pkg-config found the toolkit;
without it the same header degrades the classes to inert stubs (`available() ==
false`, every call a no-op), exactly like `SDL3Host` without SDL3.

## 2. API

### Qt6 (`mol/host/qt6.h`)

```cpp
namespace cx {
    struct Qt6SurfaceImpl;                        // opaque, defined in qt6.cpp

    class Qt6Surface final {
        Qt6Surface();                             // needs a QApplication; embedder owns it
        static constexpr bool hasQt6();
        bool available() const;                   // compiled + QApplication + widget
        QWidget* widget() const;                  // what the embedder parents
        void attach(EmbedHost&);  void detach();
        Canvas canvas() const;  Size size() const;  f32 dpiScale() const;
        void show();  void resize(Size logicalSize);
        void present(Canvas const&);              // forwards to the host, one update()
        void present(Canvas const&, Damage const&);
        void pump();                              // processEvents once; never spins
        u64 paints() const;  u64 updates() const; // idle test hooks
        bool focused() const;                     // see deviations
    };

    class Qt6Embed final: public Host {           // EmbedHost + Qt6Surface facade
        Qt6Embed();  bool available() const;
        Size size() const override;  f32 dpiScale() const override;
        bool poll(Event&) override;  bool wait(u64) override;
        void present(Canvas const&) override;  void present(Canvas const&, Damage const&) override;
        Qt6Surface& surface();  EmbedHost& embedHost();  void pump();
    };
}
```

The widget (`cx::Qt6Widget`, defined only in `qt6.cpp`) has **no `Q_OBJECT`,
no signals and no slots**: it overrides `paintEvent`, `resizeEvent`,
`mousePress/Release/MoveEvent`, `wheelEvent`, `keyPress/ReleaseEvent` and
`focusIn/OutEvent`, so no moc step is needed. It paints its own RGBA8 buffer
through a `QImage` with `QImage::Format_RGBA8888` (same byte order as
`cx::Canvas`, no conversion), which is why Qt's present path is a pure copy.

### GTK4 (`mol/host/gtk4.h`)

```cpp
namespace cx {
    struct Gtk4SurfaceImpl;

    class Gtk4Surface final {
        Gtk4Surface();                            // calls gtk_init_check() when GTK is not initialized
        static constexpr bool hasGtk4();
        bool available() const;                   // compiled + GTK initialized + drawing area
        GtkWidget* widget() const;
        void attach(EmbedHost&);  void detach();
        Canvas canvas() const;  Size size() const;  f32 dpiScale() const;
        void resize(Size logicalSize);
        void present(Canvas const&);  void present(Canvas const&, Damage const&);
        void pump();                              // one g_main_context_iteration, non-blocking
        u64 paints() const;  u64 queues() const;
        bool focused() const;
        bool paintToCairo(cairo_t*, i32 width, i32 height);   // the draw func's body
        // the entry points the GDK controllers call (also usable by an embedder)
        void dispatchPointerMotion(Point pos, u32 state);
        void dispatchButton(u32 gdkButton, bool down, Point pos, u32 state);
        void dispatchScroll(Point delta, Point pos, u32 state);
        void dispatchKey(bool down, u32 keyval, u32 state);
        void dispatchFocus(bool focused);
    };

    class Gtk4Embed final: public Host { /* same facade as Qt6Embed */ };
}
```

The drawing area is created with `gtk_drawing_area_set_draw_func`; GTK4 event
controllers are installed on it: `GtkEventControllerMotion` (motion),
`GtkEventControllerKey` (key pressed/released), `GtkEventControllerLegacy`
(button press/release), `GtkEventControllerScroll` (both axes) and
`GtkEventControllerFocus` (enter/leave). Each translates its raw GDK vocabulary
straight into `cx::Event` and pushes it into the attached host.

`paintToCairo` is the draw func's body exposed as a method: it draws the current
canvas into any cairo context, so a host (or the suite) can verify pixels without
a mapped window. GTK has no offscreen backend, so the suite never maps a window.

### Pure mapping (tested without the toolkit)

Both headers carry the mapping as integer functions plus the toolkit's stable
constants, so translation is testable in *any* build:

- `cx::qt6::keyFromKeyCode(u32)`, `modsFromModifierBits(u32)`,
  `buttonFromButtonCode(u32)`, `wheelNotches(i32)`, `canvasSize(Size, f32)`
  (`Qt::Key`, `Qt::KeyboardModifier`, `Qt::MouseButton` values).
- `cx::gtk4::keyFromKeyval(u32)`, `modsFromState(u32)`,
  `buttonFromGdkButton(u32)`, `wheelFromDeltas(f32, f32)`, `canvasSize(...)`
  (GDK keysyms, `GdkModifierType` bits, X11 button numbers).

`qt6.cpp` / `gtk4.cpp` `static_assert` every copied constant against the
installed toolkit enum, so the untoolkitted copy cannot drift from reality.

## 3. Build wiring

`build.py` (native branch only) adds the optional dependency and a public define:

```python
qt6 = pkg_config("Qt6Widgets", required=False)
gtk4 = pkg_config("gtk4", required=False)
...
if qt6:
    system_deps.append(dependency(cflags=["-DCX_WITH_QT6=1"]))
if gtk4:
    system_deps.append(dependency(cflags=["-DCX_WITH_GTK4=1"]))
```

`system_deps` are dependencies of `libmol`. The runner propagates interface
targets transitively through `deps`, so:

- the pkg-config include flags reach `mol/host/qt6.cpp` / `gtk4.cpp`;
- the `-DCX_WITH_*` defines are *public* compile flags, so they reach the
  adapter TU **and** `mol/host/*_ut.cpp` inside the `test` program;
- the pkg-config `--libs` reach the `test` link line through the same walk
  (`_link_flags`), which is required because `libmol.a` is a static archive and
  the linker must resolve `QApplication`/`gtk_init_check` when it pulls the
  adapter object out of it.

Verified: with a pkg-config wrapper that hides `Qt6Widgets` and `gtk4`
(`PKG_CONFIG=.tmp/pkg-nostub.sh ./build -B .tmp/build-notk`), the build succeeds,
the adapter TUs are not compiled, no define is emitted, and the suite runs the
stub path (293 tests instead of 304: the 11 live Qt/GTK tests are compiled out by
their guards). The Windows cross build does not consult pkg-config at all
(`qt6 = gtk4 = None`), so `qt6.cpp`/`gtk4.cpp` are absent from `libmol` there and
the wait/quit path is inert.

## 4. Tests

New: 23 tests (11 Qt, 12 GTK), suite total 304.

**Compiled and run everywhere (no toolkit, no display):**

- `HostQt6Map::*` (6) — letters/digits/F1–F12 by range, every special key,
  modifier bits → `cx::Mods`, five mouse buttons, angleDelta → notches,
  logical→physical canvas rounding (1.0/1.5/2.0, non-positive scale and size).
- `HostGtk4Map::*` (6) — keysym ranges including the left/right shift, control
  and alt variants, modifier state → mask (Super and Meta both → Super), X11
  button numbers (wheel buttons 4/5 → `None`), scroll sign flip to cx's notch
  convention, the same canvas rounding.

**Live Qt6 (offscreen platform, no window on screen):**

- `HostQt6*` (5). `QT_QPA_PLATFORM=offscreen` is set only around the one
  process-wide `QApplication` construction and unset immediately after; Qt does
  not support a second `QApplication`, so the suite keeps the only instance
  alive. Tests:
  - availability, default/sized canvas, `dpiScale() == 1`;
  - a scripted `QMouseEvent`/`QWheelEvent`/`QKeyEvent`/`QFocusEvent` sequence is
    pushed through `QApplication::sendEvent(widget, …)`, translated by the real
    widget hooks, polled back from the `EmbedHost` and asserted field by field
    (positions, buttons, wheel notches, key A, Shift+Ctrl, UTF-8 text `"a"`,
    focus state);
  - a real `ViewRoot` scene (`ClickView` + `DrawList` + `rasterize`): the
    damage-limited `present` copies only damaged pixels into the surface canvas
    (checked pixel by pixel), a second 8×8 damage leaves every other pixel of the
    previous frame intact; the clicked event drives `viewRoot.handle()` and
    produces view damage;
  - `widget->grab()` proves the paint pass really rendered the canvas (center
    pixel is `rgb(0,200,0)`); two idle `pump()` calls add no paint, no update and
    no present (no timer spin);
  - resize to 128×96 updates `Host::size()`, the canvas extent/stride and a
    following full present counts `128*96` pixels.

**Live GTK4 (WSLg Wayland here, no window ever mapped):**

- `HostGtk4*` (6). `Gtk4Surface` is created, `available()` is true in this
  environment, `GtkDrawingArea` + the five controllers are created, canvas is
  attached to the `EmbedHost`. Tests: availability and size contract (both the
  live and the no-display branch are asserted; see deviations), damage-limited
  present pixel checks plus one `queue_draw` per present, cairo paint verified by
  rendering into a `cairo_image_surface_create(CAIRO_FORMAT_ARGB32)` and checking
  the premultiplied B,G,R,A bytes, the scripted input sequence through the
  `dispatch*` entry points (same assertions as Qt plus a real `ViewRoot` click),
  idle (no paint, no queue, no frame) and resize.
- **What is *not* exercised live:** GTK4's `GdkEvent` constructors are private
  (`gdk_event_new` is not in the public headers), so the suite cannot deliver a
  synthetic event through a `GtkEventController`. The controllers are installed
  and wired to the public `dispatch*` methods, and those methods — the whole
  translation and host-push path — are driven directly. The untested remainder is
  the ~10 lines per controller that read fields off a `GdkEvent`
  (`gdk_button_event_get_button`, `gdk_event_get_position`,
  `gtk_event_controller_get_current_event_state`, …). Drawing likewise cannot go
  through a mapped surface headlessly, which is why the draw func's body is
  exposed as `paintToCairo` and tested against a cairo image surface. No window is
  shown or presented at any point.

## 5. Numbers

- Suite: `OK: 304` (281 before this track), 0 ERR, byte-identical over 3 runs.
- Live GTK4 available on this host via WSLg Wayland (`gdk_display_get_name() ==
  "wayland-0"`); `DISPLAY=:0` (X11) is unreliable here without a socket symlink,
  and GTK's `GTK_QPA`/`GDK_BACKEND` alternatives were not needed.
- Qt6 6.8.2 / GTK4 4.18.6 from pkg-config; offscreen Qt never touches a display.
- Adapter cost per present: Qt — one `memcpy` per damaged row inside `EmbedHost`
  plus one `update()`; GTK — the same copy plus one RGBA→premultiplied-BGRA
  conversion per damaged pixel and one `gtk_widget_queue_draw()`. Both allocate
  nothing per frame (buffers are (re)allocated only in `resize`/`applySize`).

## 6. Deviations

- **Focus is state, not an event.** `cx::EventType` has no focus member and this
  track deliberately does not add one (the enum is shared with every host and
  app). `Qt6Surface::focused()` / `Gtk4Surface::focused()` report the toolkit's
  focus instead; the Qt widget and the GTK focus controller are wired to it.
- **No text/composition events.** Key presses carry their UTF-8 text in
  `Event::text` (copied into a fixed per-surface buffer, no allocation), but Qt
  `QInputMethodEvent` and GTK's `GtkIMContext` are not bridged to
  `Composition*` events. That is a separate track.
- **Wheel sign conventions differ per toolkit.** Qt's `angleDelta()` already
  matches cx (positive = away from the user), so it is only divided by 120. GTK
  scroll deltas grow toward the user, so y is negated (x keeps its sign);
  documented and unit-tested, but not verifiable against a real wheel here.
- **`available()` calls `gtk_init_check()`.** A GTK adapter cannot know about a
  display without trying; the constructor initializes GTK only when the process
  has not done so (`gtk_is_initialized()`), so a real GTK app is unaffected and a
  bare environment degrades to the inert branch. Qt never creates its
  `QApplication`: the embedder owns it, and `qobject_cast<QApplication*>`
  distinguishes the required application type from a bare `QCoreApplication`.
- **No demo app.** `app/todo/main.cpp` is owned by another track and is untouched;
  an `app/embed_host` example was not added, so nothing outside `mol/host`,
  `build.py` and this document changed.

## 7. Gotchas

- **`stl::Buffer::grow()` keeps `used()`, not `length()`.** Raw pixel storage in a
  `Buffer` must be guarded with `capacity()`, never `length()`; using `length()`
  made the GTK cairo conversion silently skip every present (one test caught it).
- **cairo has no RGBA8888 format.** `CAIRO_FORMAT_ARGB32` is premultiplied,
  native-endian (B,G,R,A on this host), so the GTK path converts every damaged
  pixel (premultiply + channel swap) into a second buffer; the Qt path needs no
  conversion because `QImage::Format_RGBA8888` matches `cx::Canvas`.
- **Trait:** a `QWidget` subclass without `Q_OBJECT` works fine for virtual event
  overrides, but `qobject_cast` on it returns null and no signals are possible —
  that is exactly why the adapter exposes plain methods instead.
- **The `test` program needs the toolkit libs at link time** even though the app
  binaries do not pull the adapter objects out of `libmol.a`. The interface
  deps reach the link line automatically (`_link_flags` walks transitive deps);
  `--as-needed` drops them for apps that never use the adapters.
- **One `QApplication` per process.** The suite creates it once and never
  destroys it; creating a second after destruction is unsupported by Qt.
- **GTK4 is not thread-safe and has no offscreen backend**: the live test creates
  widgets on the test thread and never maps them. A bare environment makes every
  GTK test take the asserted inert branch (no display, no fake pass).
- Bench note: `todo --bench` was run under a loaded host during this track
  (p95 4.6–6.4 ms vs the 4.5 ms gate; the unmodified main-worktree binary showed
  the same 5.3–6.4 ms), so the gate was re-run when the machine was quiet.
