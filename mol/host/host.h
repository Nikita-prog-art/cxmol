#pragma once

#include <mol/paint/canvas.h>
#include <mol/paint/damage.h>
#include <mol/paint/geom.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    class Clipboard;
    namespace gl {
        class GlSurface;
    }

    // Logical keys. The enum is deliberately small: M0 input is a button, a
    // number and a keyboard cursor. Unknown keys still produce an event with
    // Key::Unknown, so an app never loses the fact that a key went down.
    // A-Z and Digit0-Digit9 are contiguous because the SDL3 host maps ASCII
    // keycodes by offset. Printable punctuation is listed by physical US key
    // (SDL3 scancode spelling); keyAscii() turns a key plus modifiers into the
    // character it produces, so a host only maps a key code once.
    enum class Key : u16 {
        Unknown = 0,
        A,
        B,
        C,
        D,
        E,
        F,
        G,
        H,
        I,
        J,
        K,
        L,
        M,
        N,
        O,
        P,
        Q,
        R,
        S,
        T,
        U,
        V,
        W,
        X,
        Y,
        Z,
        Digit0,
        Digit1,
        Digit2,
        Digit3,
        Digit4,
        Digit5,
        Digit6,
        Digit7,
        Digit8,
        Digit9,
        // Printable punctuation keys of a US layout, in SDL3 scancode order.
        Semicolon,
        Equal,
        Comma,
        Minus,
        Period,
        Slash,
        Grave,
        LeftBracket,
        Backslash,
        RightBracket,
        Apostrophe,
        Escape,
        Enter,
        Tab,
        Backspace,
        Space,
        Delete,
        Insert,
        Left,
        Right,
        Up,
        Down,
        Home,
        End,
        PageUp,
        PageDown,
        F1,
        F2,
        F3,
        F4,
        F5,
        F6,
        F7,
        F8,
        F9,
        F10,
        F11,
        F12,
        ShiftLeft,
        ShiftRight,
        CtrlLeft,
        CtrlRight,
        AltLeft,
        AltRight,
        Count,
    };

    // Keyboard modifiers at the time of the event. A bit mask so a future
    // shortcut can test combinations; kept typed, not stringly.
    enum class Mods : u8 {
        None = 0,
        Shift = 1u << 0,
        Ctrl = 1u << 1,
        Alt = 1u << 2,
        Super = 1u << 3,
    };

    constexpr Mods operator|(Mods l, Mods r) noexcept {
        return static_cast<Mods>(static_cast<u8>(l) | static_cast<u8>(r));
    }

    constexpr Mods operator&(Mods l, Mods r) noexcept {
        return static_cast<Mods>(static_cast<u8>(l) & static_cast<u8>(r));
    }

    constexpr bool hasMod(Mods mods, Mods bit) noexcept {
        return (mods & bit) != Mods::None;
    }

    // Mouse cursor shape a view asks the host to show while the view is
    // hovered. ViewRoot::cursor() reports the first non-Arrow request of the
    // hover chain; the app loop forwards it to Host::setCursor(), which is the
    // only place that touches a window. Arrow is a real request (the default
    // shape), not "no request".
    enum class Cursor : u8 {
        Arrow,
        Text,
        Hand,
        // Splitter/sash resize affordances: left-right and up-down double
        // arrows, matching col-resize and row-resize in VS Code.
        ResizeHorizontal,
        ResizeVertical,
    };

    enum class MouseButton : u8 {
        None = 0,
        Left,
        Middle,
        Right,
        X1,
        X2,
    };

    enum class EventType : u8 {
        None = 0,
        MouseMove,
        MouseDown,
        MouseUp,
        Wheel,
        KeyDown,
        KeyUp,
        Resize,
        Quit,
        // IME composition on the focused String (text carries the preview or
        // committed bytes; empty previews are ignored by the view).
        CompositionStart,
        CompositionUpdate,
        CompositionCommit,
        CompositionCancel,
    };

    // Event::textCaret value for "the toolkit did not say where its IME cursor
    // is". String then draws and publishes the composition caret at the end of
    // the preview, which is the pre-B16 behaviour and what a toolkit without a
    // preedit cursor reports.
    inline constexpr u32 noTextCaret = 0xffffffffu;

    // One input event. `pos` is in logical pixels (window points, not physical
    // pixels) with the origin at the window's top-left corner and y growing
    // down, matching the frozen geometry. `size` is only meaningful for Resize
    // and holds the new logical window size. `wheel` holds one event's scroll
    // delta in notches: positive x scrolls right, positive y scrolls away from
    // the user (the SDL3 convention). A failed Host::poll never writes to the
    // event, so the caller can reuse a scratch Event.
    struct Event {
        EventType type = EventType::None;
        Point pos{};
        Point wheel{};
        Size size{};
        MouseButton button = MouseButton::None;
        Key key = Key::Unknown;
        Mods mods = Mods::None;
        // IME preview / committed bytes for the Composition* events. Borrowed:
        // valid until the next host call, like every other event field.
        stl::StringView text{};
        // Where the IME cursor sits inside `text` on a CompositionStart/Update:
        // a UTF-8 byte offset, and `noTextCaret` when the toolkit did not report
        // one. It is a byte offset like String::caret(), not a character or
        // UTF-16 index; the adapter converts from its toolkit's unit. String
        // rounds it down to an editing-cluster boundary and clamps it to the
        // preview, so a hostile or stale offset can never split a glyph.
        u32 textCaret = noTextCaret;

        constexpr bool isMouse() const noexcept {
            return type == EventType::MouseMove || type == EventType::MouseDown || type == EventType::MouseUp || type == EventType::Wheel;
        }

        constexpr bool isKey() const noexcept {
            return type == EventType::KeyDown || type == EventType::KeyUp;
        }
    };

    // Stable, allocation-free name for logs and test failure messages.
    stl::StringView eventTypeName(EventType type) noexcept;
    stl::StringView keyName(Key key) noexcept;

    // ASCII byte a printable key produces with the given modifiers, or 0 when
    // the key is not printable. Letters are lowercase unless Shift is held;
    // digits and punctuation give the shifted symbol of the same physical key
    // (1 -> !, ; -> :). Ctrl and Alt are not consulted here: a chord is a
    // shortcut even when it carries a printable key, so the widget decides
    // whether a modified key is text.
    u8 keyAscii(Key key, Mods mods) noexcept;

    // Logical key for an ASCII code point, or Key::Unknown when the character
    // is not printable. The inverse of keyAscii() up to Shift: a shifted symbol
    // maps to the physical key that produces it (':' -> Semicolon). Hosts whose
    // key codes are ASCII (SDL3 keycodes, Qt keys, GDK keyvals) map through this
    // instead of repeating the table.
    Key keyFromAscii(u32 code) noexcept;

    // Title and initial logical size of the window. The title is only read
    // while the host is constructed (SDL copies it), so it need not outlive the
    // call. `dpiScale` is a hint for the headless host; a real window reports
    // the display's scale. `gl` asks a window backend for a window its own GL
    // context can render into (SDL3: SDL_WINDOW_OPENGL); the offscreen SDL
    // driver accepts a plain window, a real Wayland/X11 display does not, which
    // is why an interactive GL window must be requested at construction time.
    // Hosts without a GL window ignore it.
    // Native decorations (the OS title bar and border) or app-drawn chrome.
    // A host that cannot honour Custom falls back to Native and reports
    // customChrome() == false, so the app can draw an in-client menu bar under
    // the native title bar instead of dead window buttons.
    enum class WindowChrome : u8 {
        Native = 0,
        Custom,
    };

    // Client-coordinate hit-test regions for Custom chrome. `caption` is the
    // draggable title-bar rectangle; rectangles in `interactive` are carved out
    // of it for menus and window buttons, so the host reports them as client
    // areas and the app receives their clicks. Fixed capacity: setting this is
    // called on layout changes, never from the paint hot path, and allocates
    // nothing.
    struct ChromeRegions {
        Rect caption{};
        Rect interactive[16]{};
        u32 interactiveCount = 0;

        void addInteractive(Rect rect) noexcept {
            if (interactiveCount < 16u) {
                interactive[interactiveCount++] = rect;
            }
        }

        bool interactiveAt(Point point) const noexcept {
            for (u32 i = 0; i < interactiveCount && i < 16u; ++i) {
                if (interactive[i].contains(point)) {
                    return true;
                }
            }
            return false;
        }

        bool captionAt(Point point) const noexcept {
            return caption.contains(point) && !interactiveAt(point);
        }
    };

    struct HostConfig {
        stl::StringView title = u8"cxmol";
        Size size{1024.0f, 768.0f};
        f32 dpiScale = 1.0f;
        bool gl = false;
        // Optional app-owned clipboard. A host with a system clipboard installs
        // its hooks on this seam and uninstalls from the same one; nullptr
        // leaves clipboard integration off (headless tests, embedded hosts).
        Clipboard* clipboard = nullptr;
        // App-drawn title bar (Windows/Linux custom chrome) when the backend
        // supports it; see WindowChrome.
        WindowChrome chrome = WindowChrome::Native;
    };

    // Window/event/present surface shared by every backend. One instance is one
    // window; destroying the host tears the window down. A Host owns no frame
    // loop and starts no threads: the app pumps poll/wait, and every call is
    // non-blocking except wait's documented timeout.
    class Host {
    public:
        virtual ~Host();

        Host(Host const&) = delete;
        Host& operator=(Host const&) = delete;

        // Current logical window size. Updated from resize events.
        virtual Size size() const noexcept = 0;

        // Physical pixels per logical pixel (1.0 on a classic display).
        virtual f32 dpiScale() const noexcept = 0;

        // Client area in physical pixels. A host that can report it overrides
        // this; the default is a 100% window, where logical and physical agree.
        virtual Size pixelSize() const noexcept {
            return size();
        }

        // False when the backend could not make a window (no display, no video
        // driver, window creation failed). Every other call degrades instead of
        // crashing, so an unavailable host is inert rather than fatal.
        virtual bool available() const noexcept {
            return true;
        }

        // Makes the window visible. A backend that creates it hidden (Win32)
        // overrides this; one that creates it visible has nothing to do.
        virtual void show() noexcept {
        }

        // Pops the next pending event. Returns false when the queue is empty
        // and leaves `event` untouched.
        virtual bool poll(Event& event) = 0;

        // Blocks until an event is ready or the deadline passes on the shared
        // cx::nowUs() clock. cx::noWaitUs never blocks; cx::foreverUs blocks
        // until an event. Returns whether the caller should come back: an event
        // is ready (still queued for poll, wait never consumes it) or the wait
        // hook ran work. Never spins and never requests a frame.
        //
        // The block is sliced, so a host that is waiting still gives its owner a
        // chance to run work that is not an event -- a fiber executor whose
        // continuations arrived while the window idled. See setWaitHook.
        virtual bool wait(u64 deadlineUs) = 0;

        // Work a host runs while it is blocked on the platform wait. `run` returns
        // true when it did something worth waking the caller for. The hook never
        // paints and never polls events: the host calls it between wait slices,
        // on the thread that owns the window.
        struct WaitHook {
            bool (*run)(void *context) = nullptr;
            void *context = nullptr;
        };

        void setWaitHook(WaitHook hook) noexcept {
            waitHook_ = hook;
        }

        // Interactive GL (M3): hosts that own a window with a GL context expose
        // it here; the default host has none, so the app keeps the CPU path.
        virtual bool enableGl() noexcept {
            return false;
        }

        virtual gl::GlSurface* glSurface() noexcept {
            return nullptr;
        }

        virtual bool glReady() const noexcept {
            return false;
        }

        // Shows the frozen RGBA8 canvas. The canvas is a view: the host must
        // copy what it needs before present returns.
        virtual void present(Canvas const& canvas) = 0;

        // Damage-limited present: shows only the pixels covered by `damage`
        // (see pixelDamage() for the exact pixel set). Pixels outside it are
        // left as they were on the target, so a supporting host never copies
        // them. The default implementation forwards to present(canvas) — a
        // backend that cannot blit partially keeps working and simply presents
        // the whole frame.
        virtual void present(Canvas const& canvas, Damage const& damage);

        // Applies the cursor shape the view tree asks for (ViewRoot::cursor()).
        // The app loop forwards the request after it handles events, so a host
        // must make a repeated identical request free: no window call, no
        // allocation, no frame. The default implementation does nothing, which
        // keeps a host without a pointer (embedding, a test double) working.
        virtual void setCursor(Cursor cursor);

        // Custom window chrome. A backend that supports HostConfig::chrome ==
        // Custom reports true here once its frameless window is live. The app
        // then owns the title bar, menu bar and window buttons; it publishes
        // the caption/interactive regions below and calls the window actions.
        virtual bool customChrome() const noexcept {
            return false;
        }

        virtual void setChromeRegions(ChromeRegions const& regions) noexcept {
            (void)regions;
        }

        virtual void minimizeWindow() noexcept {
        }

        virtual void toggleMaximizeWindow() noexcept {
        }

        virtual void closeWindow() noexcept {
        }

        virtual bool windowMaximized() const noexcept {
            return false;
        }

        // Sets the window/taskbar icon from a top-down RGBA8 image. The host
        // copies the pixels before returning; an empty or invalid image is
        // ignored. The default is inert (headless/embedded hosts).
        virtual void setWindowIcon(u32 width, u32 height, u8 const* rgba) noexcept {
            (void)width;
            (void)height;
            (void)rgba;
        }

        // Changes the native window title used by the OS taskbar, Alt+Tab and
        // window switchers. Custom-chrome apps draw their own caption; the
        // native title still feeds the shell hover/tooltip. The default is
        // inert (headless/embedded hosts).
        virtual void setWindowTitle(stl::StringView title) noexcept {
            (void)title;
        }

    protected:
        Host() noexcept = default;

        // Runs the hook between platform waits; true when the caller must return
        // from wait() so its loop can act on what the hook did.
        bool runWaitHook() noexcept {
            return waitHook_.run != nullptr && waitHook_.run(waitHook_.context);
        }

    private:
        WaitHook waitHook_{};
    };

    // Creates the platform's window backend, owned by `pool`: the window lives
    // exactly as long as the pool, and the caller holds a pointer, not a stack
    // object. The backend is chosen here so the app does not name platforms.
    Host* createHost(stl::ObjPool* pool, HostConfig const& config = {});
}
