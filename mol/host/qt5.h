#pragma once

#include <std/mem/obj_pool.h>

#include <mol/host/embed.h>

#include <std/sys/types.h>

// The toolkit types below are only ever used as opaque handles here: including
// the real Qt headers from this header would leak them into every mol TU.
// mol/host/qt5.cpp includes the definitions.
class QWidget;

// build.py defines CX_WITH_QT5=1 only when pkg-config resolves Qt5Widgets, and
// only then compiles mol/host/qt5.cpp. This header never includes Qt, so it
// parses in every build; without the toolkit the classes below degrade to inert
// stubs and available() reports false.
//
// Qt5 and Qt6 keep their headers under the same <QtCore/...>, <QtGui/...> names,
// so their pkg-config include paths cannot both be global: whichever root comes
// first would win in both adapters. build.py therefore compiles this adapter and
// its tests into their own archive with Qt5-only flags (see build.py), and only
// the test binary links that archive.
#if defined(CX_WITH_QT5) && CX_WITH_QT5 && __has_include(<QtWidgets/QApplication>)
    #define CX_HOST_HAS_QT5 1
#else
    #define CX_HOST_HAS_QT5 0
#endif

namespace cx {
    struct Qt5SurfaceImpl;

    // Pure translation from Qt's event vocabulary to cx::Event values.
    //
    // Qt::Key, Qt::KeyboardModifier and Qt::MouseButton numbers are part of Qt's
    // stable ABI (unchanged since Qt 4, identical in Qt 5 and 6), so the mapping
    // takes plain integers and is tested without Qt headers. mol/host/qt5.cpp
    // static_asserts every constant below against the installed Qt enum, so the
    // copy in this header can never drift from the toolkit.
    namespace qt5 {
        inline constexpr u32 keySpace = 0x20;
        inline constexpr u32 keyEscape = 0x01000000;
        inline constexpr u32 keyTab = 0x01000001;
        inline constexpr u32 keyBackspace = 0x01000003;
        inline constexpr u32 keyReturn = 0x01000004;
        inline constexpr u32 keyEnter = 0x01000005;
        inline constexpr u32 keyInsert = 0x01000006;
        inline constexpr u32 keyDelete = 0x01000007;
        inline constexpr u32 keyHome = 0x01000010;
        inline constexpr u32 keyEnd = 0x01000011;
        inline constexpr u32 keyLeft = 0x01000012;
        inline constexpr u32 keyUp = 0x01000013;
        inline constexpr u32 keyRight = 0x01000014;
        inline constexpr u32 keyDown = 0x01000015;
        inline constexpr u32 keyPageUp = 0x01000016;
        inline constexpr u32 keyPageDown = 0x01000017;
        inline constexpr u32 keyShift = 0x01000020;
        inline constexpr u32 keyControl = 0x01000021;
        inline constexpr u32 keyMeta = 0x01000022;
        inline constexpr u32 keyAlt = 0x01000023;
        inline constexpr u32 keyF1 = 0x01000030;
        inline constexpr u32 keyF12 = 0x0100003b;

        inline constexpr u32 shiftModifier = 0x02000000;
        inline constexpr u32 controlModifier = 0x04000000;
        inline constexpr u32 altModifier = 0x08000000;
        inline constexpr u32 metaModifier = 0x10000000;

        inline constexpr u32 leftButton = 0x1;
        inline constexpr u32 rightButton = 0x2;
        inline constexpr u32 middleButton = 0x4;
        inline constexpr u32 backButton = 0x8;
        inline constexpr u32 forwardButton = 0x10;

        // One wheel notch is 120 eighths of a degree in QWheelEvent::angleDelta().
        inline constexpr i32 angleDeltaPerNotch = 120;

        // Maps one Qt::Key. Qt reports both shift keys as Key_Shift (and likewise
        // for control/alt), so the logical left variant is reported. Qt::Key
        // values for printable characters are their ASCII code points (Key_Comma
        // == ','), so letters, digits and punctuation come from the shared table.
        inline Key keyFromKeyCode(u32 code) noexcept {
            const Key printable = keyFromAscii(code);

            if (printable != Key::Unknown) {
                return printable;
            }
            if (code >= keyF1 && code <= keyF12) {
                return static_cast<Key>(static_cast<u16>(Key::F1) + static_cast<u16>(code - keyF1));
            }

            switch (code) {
                case keySpace:
                    return Key::Space;
                case keyEscape:
                    return Key::Escape;
                case keyTab:
                    return Key::Tab;
                case keyBackspace:
                    return Key::Backspace;
                case keyReturn:
                case keyEnter:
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
                case keyShift:
                    return Key::ShiftLeft;
                case keyControl:
                    return Key::CtrlLeft;
                case keyAlt:
                    return Key::AltLeft;
                default:
                    return Key::Unknown;
            }
        }

        // Maps Qt::KeyboardModifier bits. Meta (the Windows key on X11) becomes
        // cx::Mods::Super; the keypad and group-switch bits are ignored.
        inline Mods modsFromModifierBits(u32 bits) noexcept {
            Mods mods = Mods::None;

            if (bits & shiftModifier) {
                mods = mods | Mods::Shift;
            }
            if (bits & controlModifier) {
                mods = mods | Mods::Ctrl;
            }
            if (bits & altModifier) {
                mods = mods | Mods::Alt;
            }
            if (bits & metaModifier) {
                mods = mods | Mods::Super;
            }

            return mods;
        }

        // Maps one Qt::MouseButton (a single bit of the button mask).
        inline MouseButton buttonFromButtonCode(u32 button) noexcept {
            switch (button) {
                case leftButton:
                    return MouseButton::Left;
                case rightButton:
                    return MouseButton::Right;
                case middleButton:
                    return MouseButton::Middle;
                case backButton:
                    return MouseButton::X1;
                case forwardButton:
                    return MouseButton::X2;
                default:
                    return MouseButton::None;
            }
        }

        // QWheelEvent::angleDelta() is in eighths of a degree; cx carries notches.
        inline f32 wheelNotches(i32 angleDelta) noexcept {
            return static_cast<f32>(angleDelta) / static_cast<f32>(angleDeltaPerNotch);
        }

        // UTF-16 code-unit index of a UTF-8 byte offset: Qt's ImCursorPosition is
        // a QString index, not a byte offset (a BMP code point counts 1, an astral
        // one 2). Clamps to the text and rounds a byte offset inside a sequence
        // down to the sequence start.
        inline i32 utf16Position(stl::StringView text, u32 byteOffset) noexcept {
            const size_t limit = byteOffset < text.length() ? static_cast<size_t>(byteOffset) : text.length();
            size_t at = 0;
            u32 units = 0;

            while (at < limit) {
                const u8 lead = static_cast<u8>(text[at]);
                size_t width = 1;

                if (lead >= 0xf0u) {
                    width = 4;
                } else if (lead >= 0xe0u) {
                    width = 3;
                } else if (lead >= 0xc0u) {
                    width = 2;
                }

                if (at + width > limit) {
                    break;
                }

                // Four-byte sequences are exactly the astral code points, which
                // UTF-16 spells as a surrogate pair.
                units += width == 4 ? 2u : 1u;
                at += width;
            }

            return static_cast<i32>(units);
        }

        // Inverse of utf16Position: the UTF-8 byte offset of a QString index.
        // Qt's QInputMethodEvent::Cursor attribute start is a QChar index, and a
        // position inside a surrogate pair rounds down to the code point start,
        // exactly like utf16Position rounds a byte offset inside a sequence.
        inline u32 utf8Offset(stl::StringView text, u32 utf16Index) noexcept {
            size_t at = 0;
            u32 units = 0;

            while (at < text.length() && units < utf16Index) {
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

                const u32 add = width == 4 ? 2u : 1u;

                if (units + add > utf16Index) {
                    break;
                }

                units += add;
                at += width;
            }

            return static_cast<u32>(at);
        }

        // Physical canvas size for a logical size at `dpiScale` (round to the
        // nearest pixel, halved at the .5 boundary; a non-positive scale is 1).
        inline Size canvasSize(Size logical, f32 dpiScale) noexcept {
            const f32 scale = dpiScale > 0.0f ? dpiScale : 1.0f;
            const f32 width = logical.w > 0.0f ? logical.w * scale : 0.0f;
            const f32 height = logical.h > 0.0f ? logical.h * scale : 0.0f;

            return Size{static_cast<f32>(static_cast<i32>(width + 0.5f)), static_cast<f32>(static_cast<i32>(height + 0.5f))};
        }
    }

    // A QWidget-backed embed surface.
    //
    // Owns one top-level QWidget subclass (defined in mol/host/qt5.cpp; it has
    // no Q_OBJECT, no signals and therefore needs no moc step) that paints an
    // RGBA8 Canvas through a QImage wrapping the surface's own pixels, and
    // translates Qt input events into cx::Event values for an EmbedHost. The
    // widget is an input-method client too: QInputMethodEvent becomes a
    // Composition* event on the queue and inputMethodQuery reports the caret and
    // surrounding text published with setImeState().
    //
    // Qt5 spells the same event API as Qt6 with three differences the adapter
    // hides: QMouseEvent carries localPos() instead of position(),
    // QWheelEvent::position() exists but QString indices are plain int (no
    // qsizetype), and QImage::Format_RGBA8888 is the non-premultiplied layout
    // Canvas uses.
    //
    // The embedder creates the QApplication (this class never does), parents or
    // shows widget() as needed, and feeds frames through present(): the surface
    // forwards them to the attached host, which copies the damaged pixels into
    // canvas(), and then requests exactly one widget update(). No timer, no poll
    // loop: with no event and no damage the surface is completely idle.
    class Qt5Surface final {
    public:
        // Creates the widget when a QApplication (or QGuiApplication) already
        // exists; otherwise the surface stays unavailable and every call is a
        // no-op, exactly like SDL3Host without a display.
        Qt5Surface();
        // `pool` owns the surface's state; the default form makes a pool of its
        // own, so an embedder can keep one on the stack.
        explicit Qt5Surface(stl::ObjPool* pool);
        ~Qt5Surface();

        Qt5Surface(Qt5Surface const&) = delete;
        Qt5Surface& operator=(Qt5Surface const&) = delete;

        // True when this translation unit was compiled with Qt5.
        static constexpr bool hasQt5() noexcept {
            return CX_HOST_HAS_QT5 != 0;
        }

        // True when Qt5 is compiled in, a QApplication exists and the widget was
        // created.
        bool available() const noexcept;

        // The widget the embedder parents. Null when !available().
        QWidget* widget() const noexcept;

        // Points the host at this surface: canvas(), size() and dpiScale() are
        // installed and every translated event is pushed into `host`'s queue.
        // Passing an already attached host replaces it.
        void attach(EmbedHost& host) noexcept;
        void detach() noexcept;

        // The surface's own RGBA8 pixels; valid until the next resize().
        Canvas canvas() const noexcept;

        Size size() const noexcept;
        f32 dpiScale() const noexcept;

        // Shows the widget (a no-op offscreen) and sets its logical size. A size
        // change reallocates the canvas and tells the attached host.
        void show();
        void resize(Size logicalSize);

        // Presents a host frame: forwards to the attached EmbedHost (a
        // damage-limited present copies only the damaged pixels into canvas())
        // and requests one update(). Empty damage presents nothing.
        void present(Canvas const& canvas);
        void present(Canvas const& canvas, Damage const& damage);

        // Processes pending Qt events once (QCoreApplication::processEvents).
        // The surface itself never spins a loop.
        void pump();

        // Number of paint events the widget has served, and number of update()
        // requests the surface has made. Idle means neither grows.
        u64 paints() const noexcept;
        u64 updates() const noexcept;

        // Focus is tracked, not queued: cx::Event has no focus event type and
        // this adapter does not add one (EmbedHost semantics stay frozen).
        bool focused() const noexcept;

        // IME caret and surrounding text, published by the app thread — normally
        // straight from the focused String:
        //
        //     surface.setImeState({field.caretRect(), field.Value(), field.caret()});
        //
        // The bytes are copied. The widget answers inputMethodQuery for
        // ImCursorRectangle, ImSurroundingText, ImCursorPosition and
        // ImAnchorPosition from this snapshot; Qt's QInputMethodEvent arrives
        // through the widget's inputMethodEvent() and is queued as
        // Composition* events (never applied to the tree here). The adapter does
        // not call QGuiApplication::inputMethod()->update(); an embedder that
        // wants the platform input context to re-query calls it after this.
        void setImeState(ImeState const& state) noexcept;

    private:
        // Defined in mol/host/qt5.cpp; opaque so this header stays toolkit-free.
        struct OwnPool {};

        Qt5Surface(OwnPool);
        void init();

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        [[maybe_unused]] Qt5SurfaceImpl* impl_ = nullptr;
    };

    // A Host whose backend is the Qt5 surface above: it owns an EmbedHost plus a
    // Qt5Surface, forwards poll/wait/size/dpi to the embed host, and presents
    // into the surface (which copies into its canvas and requests one repaint).
    //
    // The embedder constructs a QApplication first, then Qt5Embed, then uses it
    // wherever a Host is expected; available() is false (and the host inert but
    // still safe to poll/present) when Qt5 is absent or no QApplication exists.
    class Qt5Embed final: public Host {
    public:
        Qt5Embed();
        ~Qt5Embed() override;

        Qt5Embed(Qt5Embed const&) = delete;
        Qt5Embed& operator=(Qt5Embed const&) = delete;

        static constexpr bool hasQt5() noexcept {
            return CX_HOST_HAS_QT5 != 0;
        }

        bool available() const noexcept;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;
        void present(Canvas const& canvas, Damage const& damage) override;

        Qt5Surface& surface() noexcept;
        Qt5Surface const& surface() const noexcept;

        // Processes pending Qt events once; forwards to surface().pump().
        void pump();

        // The embedded event queue, for embedders that need to inject events
        // from another source (a test, a remote driver).
        EmbedHost& embedHost() noexcept;

    private:
        Qt5Surface surface_;
        EmbedHost host_{};
    };
}

// ---- inert stubs (no Qt5 at build time, or no QApplication) ----------------
//
// Same pattern as SDL3Host without SDL3: the classes exist and compile, report
// available() == false, create nothing and never crash. The EmbedHost inside
// Qt5Embed keeps working, so an app can still poll/present without a toolkit.

#if !CX_HOST_HAS_QT5
namespace cx {
    inline Qt5Surface::Qt5Surface() = default;
    inline Qt5Surface::~Qt5Surface() = default;

    inline bool Qt5Surface::available() const noexcept {
        return false;
    }

    inline QWidget* Qt5Surface::widget() const noexcept {
        return nullptr;
    }

    inline void Qt5Surface::attach(EmbedHost&) noexcept {
    }

    inline void Qt5Surface::detach() noexcept {
    }

    inline Canvas Qt5Surface::canvas() const noexcept {
        return Canvas{0, 0, 0, nullptr};
    }

    inline Size Qt5Surface::size() const noexcept {
        return Size{0.0f, 0.0f};
    }

    inline f32 Qt5Surface::dpiScale() const noexcept {
        return 1.0f;
    }

    inline void Qt5Surface::show() {
    }

    inline void Qt5Surface::resize(Size) {
    }

    inline void Qt5Surface::present(Canvas const&) {
    }

    inline void Qt5Surface::present(Canvas const&, Damage const&) {
    }

    inline void Qt5Surface::pump() {
    }

    inline u64 Qt5Surface::paints() const noexcept {
        return 0;
    }

    inline u64 Qt5Surface::updates() const noexcept {
        return 0;
    }

    inline bool Qt5Surface::focused() const noexcept {
        return false;
    }

    inline void Qt5Surface::setImeState(ImeState const&) noexcept {
    }

    inline Qt5Embed::Qt5Embed()
        : surface_()
        , host_() {
    }

    inline Qt5Embed::~Qt5Embed() = default;

    inline bool Qt5Embed::available() const noexcept {
        return false;
    }

    inline Size Qt5Embed::size() const noexcept {
        return host_.size();
    }

    inline f32 Qt5Embed::dpiScale() const noexcept {
        return host_.dpiScale();
    }

    inline bool Qt5Embed::poll(Event& event) {
        return host_.poll(event);
    }

    inline bool Qt5Embed::wait(u64 deadlineUs) {
        return host_.wait(deadlineUs);
    }

    inline void Qt5Embed::present(Canvas const& canvas) {
        host_.present(canvas);
    }

    inline void Qt5Embed::present(Canvas const& canvas, Damage const& damage) {
        host_.present(canvas, damage);
    }

    inline Qt5Surface& Qt5Embed::surface() noexcept {
        return surface_;
    }

    inline Qt5Surface const& Qt5Embed::surface() const noexcept {
        return surface_;
    }

    inline void Qt5Embed::pump() {
    }

    inline EmbedHost& Qt5Embed::embedHost() noexcept {
        return host_;
    }
}
#endif
