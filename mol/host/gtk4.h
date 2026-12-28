#pragma once

#include <std/mem/obj_pool.h>

#include <mol/host/embed.h>

#include <std/sys/types.h>

// The toolkit types below are only ever used as opaque handles here: including
// <gtk/gtk.h> from this header would leak GTK (and its glib macros) into every
// mol TU. mol/host/gtk4.cpp includes the definitions. Both typedefs match the
// ones GTK and cairo install, and a repeated typedef of the same type is legal
// C++, so a TU may include either header first.
struct _GtkWidget;
typedef struct _GtkWidget GtkWidget;
struct _cairo;
typedef struct _cairo cairo_t;

// build.py defines CX_WITH_GTK4=1 only when pkg-config resolves gtk4, and only
// then compiles mol/host/gtk4.cpp. This header never includes GTK, so it parses
// in every build; without the toolkit the classes below degrade to inert stubs
// whose available() is false.
#if defined(CX_WITH_GTK4) && CX_WITH_GTK4 && __has_include(<gtk/gtk.h>)
    #define CX_HOST_HAS_GTK4 1
#else
    #define CX_HOST_HAS_GTK4 0
#endif

namespace cx {
    struct Gtk4SurfaceImpl;

    // Pure translation from GDK's event vocabulary to cx::Event values.
    //
    // GDK key values are X11 keysyms and the GDK_KEY_* constants have been
    // stable for decades; the GDK modifier bits and button numbers are equally
    // frozen. The mapping therefore takes plain integers and is tested without
    // GTK headers. mol/host/gtk4.cpp static_asserts every constant below
    // against the installed GDK headers, so the copy here cannot drift.
    namespace gtk4 {
        inline constexpr u32 keySpace = 0x20;
        inline constexpr u32 keyEscape = 0xff1b;
        inline constexpr u32 keyTab = 0xff09;
        inline constexpr u32 keyBackspace = 0xff08;
        inline constexpr u32 keyReturn = 0xff0d;
        inline constexpr u32 keyKpEnter = 0xff8d;
        inline constexpr u32 keyInsert = 0xff63;
        inline constexpr u32 keyDelete = 0xffff;
        inline constexpr u32 keyHome = 0xff50;
        inline constexpr u32 keyEnd = 0xff57;
        inline constexpr u32 keyLeft = 0xff51;
        inline constexpr u32 keyUp = 0xff52;
        inline constexpr u32 keyRight = 0xff53;
        inline constexpr u32 keyDown = 0xff54;
        inline constexpr u32 keyPageUp = 0xff55;
        inline constexpr u32 keyPageDown = 0xff56;
        inline constexpr u32 keyF1 = 0xffbe;
        inline constexpr u32 keyF12 = 0xffc9;
        inline constexpr u32 keyShiftLeft = 0xffe1;
        inline constexpr u32 keyShiftRight = 0xffe2;
        inline constexpr u32 keyControlLeft = 0xffe3;
        inline constexpr u32 keyControlRight = 0xffe4;
        inline constexpr u32 keyAltLeft = 0xffe9;
        inline constexpr u32 keyAltRight = 0xffea;
        inline constexpr u32 keySuperLeft = 0xffeb;
        inline constexpr u32 keySuperRight = 0xffec;
        inline constexpr u32 keyMetaLeft = 0xffe7;
        inline constexpr u32 keyMetaRight = 0xffe8;

        // GdkModifierType bits.
        inline constexpr u32 shiftMask = 1u << 0;
        inline constexpr u32 controlMask = 1u << 2;
        inline constexpr u32 altMask = 1u << 3;
        inline constexpr u32 superMask = 1u << 26;
        inline constexpr u32 metaMask = 1u << 28;

        // GDK button numbers (the X11 convention: 1 left, 2 middle, 3 right).
        inline constexpr u32 buttonLeft = 1;
        inline constexpr u32 buttonMiddle = 2;
        inline constexpr u32 buttonRight = 3;
        inline constexpr u32 buttonBack = 8;
        inline constexpr u32 buttonForward = 9;

        // Maps one GDK key value. GTK normally reports letter keys as the
        // lowercase keysym with Shift in the state, but the uppercase range is
        // accepted too. Both physical shift keys report their own keysym, so
        // the left/right distinction survives unlike Qt's single Key_Shift.
        // Printable keysyms are ASCII code points (GDK_KEY_comma == ','), so
        // letters, digits and punctuation come from the shared table.
        inline Key keyFromKeyval(u32 keyval) noexcept {
            const Key printable = keyFromAscii(keyval);

            if (printable != Key::Unknown) {
                return printable;
            }
            if (keyval >= keyF1 && keyval <= keyF12) {
                return static_cast<Key>(static_cast<u16>(Key::F1) + static_cast<u16>(keyval - keyF1));
            }

            switch (keyval) {
                case keySpace:
                    return Key::Space;
                case keyEscape:
                    return Key::Escape;
                case keyTab:
                    return Key::Tab;
                case keyBackspace:
                    return Key::Backspace;
                case keyReturn:
                case keyKpEnter:
                    return Key::Enter;
                case keyInsert:
                    return Key::Insert;
                case keyDelete:
                    return Key::Delete;
                case keyHome:
                    return Key::Home;
                case keyEnd:
                    return Key::End;
                case keyLeft:
                    return Key::Left;
                case keyRight:
                    return Key::Right;
                case keyUp:
                    return Key::Up;
                case keyDown:
                    return Key::Down;
                case keyPageUp:
                    return Key::PageUp;
                case keyPageDown:
                    return Key::PageDown;
                case keyShiftLeft:
                    return Key::ShiftLeft;
                case keyShiftRight:
                    return Key::ShiftRight;
                case keyControlLeft:
                    return Key::CtrlLeft;
                case keyControlRight:
                    return Key::CtrlRight;
                case keyAltLeft:
                    return Key::AltLeft;
                case keyAltRight:
                    return Key::AltRight;
                default:
                    return Key::Unknown;
            }
        }

        // Maps GdkModifierType bits. Super (the "Windows" key on X11) and Meta
        // both become cx::Mods::Super, matching the Qt adapter.
        inline Mods modsFromState(u32 state) noexcept {
            Mods mods = Mods::None;

            if (state & shiftMask) {
                mods = mods | Mods::Shift;
            }
            if (state & controlMask) {
                mods = mods | Mods::Ctrl;
            }
            if (state & altMask) {
                mods = mods | Mods::Alt;
            }
            if (state & (superMask | metaMask)) {
                mods = mods | Mods::Super;
            }

            return mods;
        }

        // Maps one GDK button number.
        inline MouseButton buttonFromGdkButton(u32 button) noexcept {
            switch (button) {
                case buttonLeft:
                    return MouseButton::Left;
                case buttonMiddle:
                    return MouseButton::Middle;
                case buttonRight:
                    return MouseButton::Right;
                case buttonBack:
                    return MouseButton::X1;
                case buttonForward:
                    return MouseButton::X2;
                default:
                    return MouseButton::None;
            }
        }

        // GtkEventControllerScroll deltas are in surface units and grow toward
        // the user (positive dy scrolls down, positive dx scrolls right);
        // cx::Event::wheel carries notches with positive y away from the user,
        // so y is negated and x kept. One GTK "line" delta is one notch.
        inline Point wheelFromDeltas(f32 dx, f32 dy) noexcept {
            return Point{dx, -dy};
        }

        // Physical canvas size for a logical size at `dpiScale` (round to the
        // nearest pixel; a non-positive scale is 1).
        inline Size canvasSize(Size logical, f32 dpiScale) noexcept {
            const f32 scale = dpiScale > 0.0f ? dpiScale : 1.0f;
            const f32 width = logical.w > 0.0f ? logical.w * scale : 0.0f;
            const f32 height = logical.h > 0.0f ? logical.h * scale : 0.0f;

            return Size{static_cast<f32>(static_cast<i32>(width + 0.5f)), static_cast<f32>(static_cast<i32>(height + 0.5f))};
        }

        // UTF-8 byte offset of a character (code point) index. GtkIMContext's
        // preedit cursor is "in characters" (gtk_im_context_get_preedit_string),
        // not bytes and not UTF-16 units, which is a third unit next to Qt's
        // QString index. Clamps to the text; an index inside an invalid sequence
        // rounds down to the sequence start.
        inline u32 utf8OffsetFromChars(stl::StringView text, u32 chars) noexcept {
            size_t at = 0;
            u32 seen = 0;

            while (at < text.length() && seen < chars) {
                const u8 lead = static_cast<u8>(text[at]);
                size_t width = 1;

                if (lead >= 0xf0u) {
                    width = 4;
                } else if (lead >= 0xe0u) {
                    width = 3;
                } else if (lead >= 0xc0u) {
                    width = 2;
                }

                if (at + width > text.length()) {
                    break;
                }

                at += width;
                ++seen;
            }

            return static_cast<u32>(at);
        }
    }

    // A GtkDrawingArea-backed embed surface.
    //
    // Owns one GtkDrawingArea whose draw func blits an RGBA8 Canvas (converted to
    // a cairo image surface), plus the GtkEventControllerMotion/Key/Legacy/
    // Scroll/Focus instances that translate input into cx::Event values for an
    // EmbedHost, plus a GtkIMContext for input methods: its "preedit-changed" and
    // "commit" signals become Composition* events on the same queue, and the
    // drawing area's key controller filters keys through it. The embedder appends
    // widget() to its own container and feeds frames through present(); the
    // surface forwards them to the attached host (damage-limited present copies
    // only damaged pixels into canvas()), then converts the damaged pixels to
    // cairo's byte order and calls gtk_widget_queue_draw(). No timeout, no frame
    // clock: with no event and no damage the surface is idle.
    //
    // GTK has no offscreen backend, so a construction only initializes GTK
    // (gtk_init_check) when the process has not done so already; without a
    // display gtk_init_check fails, available() is false and every call is an
    // inert no-op. Nothing here ever presents a window. The attached EmbedHost
    // keeps working without a widget, which is what lets the IME and input
    // bridges be driven (and tested) without a display.
    class Gtk4Surface final {
    public:
        Gtk4Surface();
        // `pool` owns the surface's state; the default form makes a pool of its
        // own, so an embedder can keep one on the stack.
        explicit Gtk4Surface(stl::ObjPool* pool);
        ~Gtk4Surface();

        Gtk4Surface(Gtk4Surface const&) = delete;
        Gtk4Surface& operator=(Gtk4Surface const&) = delete;

        // True when this translation unit was compiled with GTK4.
        static constexpr bool hasGtk4() noexcept {
            return CX_HOST_HAS_GTK4 != 0;
        }

        // True when GTK4 is compiled in, GTK initialized (a display exists) and
        // the drawing area was created.
        bool available() const noexcept;

        // The drawing area the embedder appends to its container. Null when
        // !available().
        GtkWidget* widget() const noexcept;

        void attach(EmbedHost& host) noexcept;
        void detach() noexcept;

        Canvas canvas() const noexcept;
        Size size() const noexcept;
        f32 dpiScale() const noexcept;

        // Sets the drawing area's requested size and applies it immediately (the
        // widget is not mapped, so no allocation round-trip is needed). A real
        // embedder that lets its container size the area gets the same update
        // from the draw func's width/height.
        void resize(Size logicalSize);

        // Presents a host frame: forwards to the attached EmbedHost (a
        // damage-limited present copies only the damaged pixels into canvas()),
        // converts them to the cairo surface and queues exactly one redraw.
        void present(Canvas const& canvas);
        void present(Canvas const& canvas, Damage const& damage);

        // Runs pending GLib main-context iterations without blocking. The
        // surface itself never spins a loop.
        void pump();

        // Number of draw-func invocations and number of queue_draw requests.
        u64 paints() const noexcept;
        u64 queues() const noexcept;

        // Focus is tracked, not queued: cx::Event has no focus event type and
        // this adapter does not add one (EmbedHost semantics stay frozen).
        bool focused() const noexcept;

        // IME caret and surrounding text, published by the app thread — normally
        // straight from the focused String:
        //
        //     surface.setImeState({field.caretRect(), field.Value(), field.caret()});
        //
        // GTK uses the caret rectangle to place the candidate window
        // (gtk_im_context_set_cursor_location). `surrounding`/`cursor` are
        // accepted so the publish call is identical for both adapters, but are
        // not forwarded to GtkIMContext: the unit of its surrounding-text cursor
        // index cannot be verified without a display here, and guessing it would
        // be worse than the candidate window alone.
        void setImeState(ImeState const& state) noexcept;

        // Renders the current canvas through the same routine the drawing area's
        // draw func uses. Returns false when the surface has no canvas. Exposed
        // so a host (or the unit suite) can verify pixels without a mapped
        // window.
        bool paintToCairo(cairo_t* cr, i32 width, i32 height);

        // Input entry points. The GDK controllers installed on the drawing area
        // call exactly these; an embedder with another event source (a test, an
        // IME bridge, a remote driver) can call them directly. Each translates
        // raw GDK vocabulary with the pure functions above and pushes the
        // result into the attached host's queue.
        void dispatchPointerMotion(Point pos, u32 state);
        void dispatchButton(u32 gdkButton, bool down, Point pos, u32 state);
        void dispatchScroll(Point delta, Point pos, u32 state);
        void dispatchKey(bool down, u32 keyval, u32 state);
        void dispatchFocus(bool focused);

        // IME entry points: the GtkIMContext "preedit-changed" and "commit"
        // signal handlers call exactly these, so an embedder (or the suite) can
        // drive the bridge without a GtkIMContext. `utf8` is the preedit or the
        // committed text GTK reports; the surface queues a Composition* event and
        // never touches the tree. `caret` is GTK's preedit cursor converted to a
        // UTF-8 byte offset with gtk4::utf8OffsetFromChars (noTextCaret when the
        // context reports none). Preedit attributes (underline segments) are not
        // carried: cx::Event holds plain UTF-8 bytes and the field paints an
        // unadorned preview. An empty preedit ends the composition (a Cancel).
        void dispatchImePreedit(stl::StringView utf8, u32 caret = noTextCaret);
        void dispatchImeCommit(stl::StringView utf8);

    private:
        struct OwnPool {};

        Gtk4Surface(OwnPool);
        void init();

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        [[maybe_unused]] Gtk4SurfaceImpl* impl_ = nullptr;
    };

    // A Host whose backend is the GTK4 surface above: it owns an EmbedHost plus a
    // Gtk4Surface, forwards poll/wait/size/dpi to the embed host, and presents
    // into the surface (which converts the damage and queues one redraw). The
    // embed host is attached even when GTK cannot initialize (no display): its
    // queue and the IME bridge keep working while the surface itself stays inert.
    class Gtk4Embed final: public Host {
    public:
        Gtk4Embed();
        ~Gtk4Embed() override;

        Gtk4Embed(Gtk4Embed const&) = delete;
        Gtk4Embed& operator=(Gtk4Embed const&) = delete;

        static constexpr bool hasGtk4() noexcept {
            return CX_HOST_HAS_GTK4 != 0;
        }

        bool available() const noexcept override;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;
        void present(Canvas const& canvas, Damage const& damage) override;

        Gtk4Surface& surface() noexcept;
        Gtk4Surface const& surface() const noexcept;

        void pump();

        EmbedHost& embedHost() noexcept;

    private:
        Gtk4Surface surface_;
        EmbedHost host_{};
    };
}

// ---- inert stubs (no GTK4 at build time, or no display) --------------------

#if !CX_HOST_HAS_GTK4
namespace cx {
    inline Gtk4Surface::Gtk4Surface() = default;
    inline Gtk4Surface::~Gtk4Surface() = default;

    inline bool Gtk4Surface::available() const noexcept {
        return false;
    }

    inline GtkWidget* Gtk4Surface::widget() const noexcept {
        return nullptr;
    }

    inline void Gtk4Surface::attach(EmbedHost&) noexcept {
    }

    inline void Gtk4Surface::detach() noexcept {
    }

    inline Canvas Gtk4Surface::canvas() const noexcept {
        return Canvas{0, 0, 0, nullptr};
    }

    inline Size Gtk4Surface::size() const noexcept {
        return Size{0.0f, 0.0f};
    }

    inline f32 Gtk4Surface::dpiScale() const noexcept {
        return 1.0f;
    }

    inline void Gtk4Surface::resize(Size) {
    }

    inline void Gtk4Surface::present(Canvas const&) {
    }

    inline void Gtk4Surface::present(Canvas const&, Damage const&) {
    }

    inline void Gtk4Surface::pump() {
    }

    inline u64 Gtk4Surface::paints() const noexcept {
        return 0;
    }

    inline u64 Gtk4Surface::queues() const noexcept {
        return 0;
    }

    inline bool Gtk4Surface::focused() const noexcept {
        return false;
    }

    inline void Gtk4Surface::setImeState(ImeState const&) noexcept {
    }

    inline bool Gtk4Surface::paintToCairo(cairo_t*, i32, i32) {
        return false;
    }

    inline void Gtk4Surface::dispatchPointerMotion(Point, u32) {
    }

    inline void Gtk4Surface::dispatchButton(u32, bool, Point, u32) {
    }

    inline void Gtk4Surface::dispatchScroll(Point, Point, u32) {
    }

    inline void Gtk4Surface::dispatchKey(bool, u32, u32) {
    }

    inline void Gtk4Surface::dispatchFocus(bool) {
    }

    inline void Gtk4Surface::dispatchImePreedit(stl::StringView, u32) {
    }

    inline void Gtk4Surface::dispatchImeCommit(stl::StringView) {
    }

    inline Gtk4Embed::Gtk4Embed()
        : surface_()
        , host_() {
    }

    inline Gtk4Embed::~Gtk4Embed() = default;

    inline bool Gtk4Embed::available() const noexcept {
        return false;
    }

    inline Size Gtk4Embed::size() const noexcept {
        return host_.size();
    }

    inline f32 Gtk4Embed::dpiScale() const noexcept {
        return host_.dpiScale();
    }

    inline bool Gtk4Embed::poll(Event& event) {
        return host_.poll(event);
    }

    inline bool Gtk4Embed::wait(u64 deadlineUs) {
        return host_.wait(deadlineUs);
    }

    inline void Gtk4Embed::present(Canvas const& canvas) {
        host_.present(canvas);
    }

    inline void Gtk4Embed::present(Canvas const& canvas, Damage const& damage) {
        host_.present(canvas, damage);
    }

    inline Gtk4Surface& Gtk4Embed::surface() noexcept {
        return surface_;
    }

    inline Gtk4Surface const& Gtk4Embed::surface() const noexcept {
        return surface_;
    }

    inline void Gtk4Embed::pump() {
    }

    inline EmbedHost& Gtk4Embed::embedHost() noexcept {
        return host_;
    }
}
#endif
