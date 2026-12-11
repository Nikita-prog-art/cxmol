#pragma once

#include <std/mem/obj_pool.h>

// AT-SPI2 adapter: the accessibility bus provider that exposes the runtime
// a11y mirror (mol/a11y) to screen readers on Linux.
//
// Two layers live here, deliberately separated:
//
//   * a platform-free snapshot: buildA11ySnapshot() copies the arranged tree
//     into a caller-owned, fixed-capacity buffer (roles, names, rects, focus,
//     parent/child links) so a provider thread can serve D-Bus queries without
//     touching the live view tree, and publishing it never allocates after the
//     first call. The role/interface mapping is pure data and compiles on every
//     platform, including mingw, so it stays unit-testable everywhere;
//
//   * the D-Bus provider itself (AtspiProvider), compiled only when the build
//     found libdbus (`CX_WITH_ATSPI`, set by build.py when pkg-config resolves
//     dbus-1). It owns a private connection to the accessibility bus, embeds the
//     application root into the AT-SPI registry and answers the Accessible,
//     Component, Action, Text and Application interfaces.
//
// The provider never runs inside paint(): the host loop calls pump() as an idle
// step (or runThread() when a client shares the process), and the app republishes
// the snapshot from the tree walk it already does, not per frame.
//
// Registration path (the one at-spi2-core documents and registryd implements):
//   1. org.a11y.Bus.GetAddress on the session bus gives the accessibility bus
//      address (D-Bus activation starts at-spi-bus-launcher, which starts
//      dbus-daemon + at-spi2-registryd on that bus);
//   2. connect privately to that address, dbus_bus_register() for a unique
//      name;
//   3. call org.a11y.atspi.Socket.Embed((unique name, root path)) on the
//      registry root /org/a11y/atspi/accessible/root; the reply is the socket's
//      accessible reference, which becomes our application root's Parent.

#include <mol/a11y/a11y.h>
#include <mol/a11y/snapshot.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // AT-SPI2 wire role numbers (org.a11y.atspi.Accessible.GetRole). The values
    // are the AtspiRole enum indices of at-spi2-core's atspi-constants.h;
    // tst/ the live client test cross-checks them against the installed header
    // instead of trusting these literals.
    enum class AtspiRole : u32 {
        Invalid = 0,
        Filler = 20,
        Frame = 23,
        Label = 29,
        List = 31,
        ListItem = 32,
        Panel = 39,
        Button = 43,
        ScrollPane = 49,
        Text = 61,
        Unknown = 67,
        Application = 75,
        Entry = 79,
    };

    // The AT-SPI interface set a node exposes. Accessible and Component are on
    // every node; Action is on buttons, Text and EditableText on text fields,
    // Application on the synthetic application root.
    enum class AtspiInterfaces : u32 {
        None = 0,
        Accessible = 1u << 0,
        Component = 1u << 1,
        Action = 1u << 2,
        Text = 1u << 3,
        Application = 1u << 4,
        EditableText = 1u << 5,
    };

    constexpr AtspiInterfaces operator|(AtspiInterfaces a, AtspiInterfaces b) noexcept {
        return static_cast<AtspiInterfaces>(static_cast<u32>(a) | static_cast<u32>(b));
    }

    constexpr bool hasInterface(AtspiInterfaces set, AtspiInterfaces bit) noexcept {
        return (static_cast<u32>(set) & static_cast<u32>(bit)) != 0u;
    }

    // Wire role and the role name a client reads back. The names are the AT-SPI
    // spellings ("push button", "list item", ...), never localized here.
    AtspiRole atspiRoleOf(A11yRole role) noexcept;
    char const* atspiRoleName(AtspiRole role) noexcept;

    // Interfaces for a mirror role. Application is the synthetic root only, so
    // it is not reachable from atspiInterfacesOf(); pass true for the root.
    AtspiInterfaces atspiInterfacesOf(A11yRole role, bool applicationRoot = false) noexcept;

    // AT-SPI state bits (org.a11y.atspi.Accessible.GetState), as a bit mask over
    // AtspiStateType indices. The provider sends them as two u32 words.
    enum class AtspiState : u32 {
        Editable = 1u << 7,
        Enabled = 1u << 8,
        Focusable = 1u << 11,
        Focused = 1u << 12,
        Sensitive = 1u << 24,
        Showing = 1u << 25,
        SingleLine = 1u << 26,
        Visible = 1u << 30,
    };

    constexpr AtspiState operator|(AtspiState a, AtspiState b) noexcept {
        return static_cast<AtspiState>(static_cast<u32>(a) | static_cast<u32>(b));
    }

    // `enabled` false drops ENABLED and SENSITIVE; the node still reports
    // SHOWING/VISIBLE so a reader can announce the disabled control.
    AtspiState atspiStateOf(A11yRole role, bool focused, bool enabled = true) noexcept;

    // The reply of org.a11y.atspi.Application.GetApplicationBusAddress.
    // Deliberately empty: a non-empty address makes libatspi open it as a
    // peer-to-peer connection, that connection never sends Hello, and the
    // accessibility daemon drops its calls (sender=:not.active.yet). With no
    // address the client stays on the accessibility bus it already found, which
    // is the only bus this provider serves. Adding a real peer-to-peer bus would
    // be the switch that changes this; until then an app must not advertise one.
    // See docs/BACKLOG.md B21 and AtspiProvider's Application dispatch.
    inline constexpr char const* atspiApplicationBusAddress = "";


#if defined(CX_WITH_ATSPI)
    // One queued accessible text write, applied on the app thread through the
    // View::a11y* text seam. Offsets are UTF-8 byte offsets into the target's
    // value: the adapter converts AT-SPI's character offsets when it queues
    // (at-spi2-core counts code points), so the app loop never has to decode.
    enum class A11yTextEditKind : u32 {
        SetValue,
        Insert,
        Delete,
        SetCaret,
        SetSelection,
    };

    struct A11yTextEdit {
        A11yTextEditKind kind = A11yTextEditKind::SetValue;
        u32 start = 0;
        u32 end = 0;
    };

    // D-Bus AT-SPI2 provider for one application instance.
    //
    // Threading: start()/stop()/publish()/takeAction() run on the app thread;
    // pump() runs on whichever thread drives the host loop (it must be the only
    // thread pumping), or runThread() starts a dispatcher for it. publish()
    // swaps a snapshot under a mutex, so a reply never observes a half-built
    // tree and the app thread never blocks on D-Bus.
    class AtspiProvider final {
    public:
        struct Config {
            // Name of the synthetic application root (desktop child).
            char const* appName = "cxmol";
            char const* toolkitName = "cxmol";
            char const* toolkitVersion = "0.1";
            // How long start() waits for the registry's Embed reply.
            i32 startTimeoutMs = 5000;
        };

        AtspiProvider() noexcept;
        // `pool` owns the backend's state, so the object lives in the arena like
        // every other cxmol object. The default form makes a pool of its own so a
        // test (or the demo app) can keep one on the stack.
        explicit AtspiProvider(stl::ObjPool* pool) noexcept;

        ~AtspiProvider();

        AtspiProvider(AtspiProvider const&) = delete;
        AtspiProvider& operator=(AtspiProvider const&) = delete;

        // True when this build can talk AT-SPI at all (libdbus compiled in) and
        // a session bus with the accessibility bus can be reached. Cheap enough
        // for an app to probe before offering --atspi.
        static bool available() noexcept;

        // Connects to the session bus, resolves the accessibility bus, embeds
        // the application root into the registry and publishes `root`. False
        // when any step fails (no session bus, no registry, Embed rejected); the
        // provider then stays inert and running() is false.
        bool start(View const& root) noexcept {
            return start(root, Config{});
        }

        bool start(View const& root, Config const& config) noexcept;

        // Stops the dispatcher thread (if any), unembeds and closes the
        // connection. Idempotent.
        void stop() noexcept;

        bool running() const noexcept;

        // Serves pending traffic: at most `maxMessages` dispatched messages, and
        // it waits up to waitMs for the first one (0 = non-blocking). This is
        // the idle step a host loop calls, never paint().
        u32 pump(u32 maxMessages = 16, i32 waitMs = 0) noexcept;

        // Starts a dispatcher thread that pumps until stop(). Use it when the
        // AT-SPI client lives in the same process (test/demo modes); otherwise
        // pump() from the host loop.
        bool runThread() noexcept;

        // App thread: rebuilds the published snapshot from `root`. The app calls
        // it after a tree change (never per frame); it is allocation-free after
        // the first call and takes the snapshot mutex only for the copy.
        void publish(View const& root) noexcept;

        // App thread: one queued accessible action (DoAction on a button). The
        // caller validates `target` against the live tree before acting. The
        // queue is deliberately tiny and coalesces: a screen reader double-click
        // cannot pile up unbounded work.
        bool takeAction(View const*& target) noexcept;

        // App thread: one queued Component.GrabFocus target, or null. The
        // caller validates the view against the live tree, then calls focus().
        bool takeFocus(View const*& target) noexcept;

        // App thread: one queued EditableText/Text write. `target` receives the
        // view, `edit` the kind and its byte offsets, and `text` (for
        // SetValue/Insert) a copy of the requested UTF-8 value truncated on a
        // code point boundary. The caller validates the view against the live
        // tree, then applies it through View::a11ySetValue()/a11yInsertText()/
        // a11yDeleteText()/a11ySetCaretOffset()/a11ySetSelection(), so the
        // write is an ordinary one-frame state change, never a snapshot poke.
        bool takeEdit(View const*& target, A11yTextEdit& edit, stl::Buffer& text) noexcept;

        // Number of D-Bus messages handled so far (tests, diagnostics).
        u64 handledMessages() const noexcept;

        // Number of publishes that rebuilt the snapshot and the Cache item list
        // (app thread), and number of Cache.GetItems replies served from that
        // list. A GetItems reply never bumps the first counter: it serializes
        // the published cache, it does not walk the tree or the snapshot again.
        u64 cacheBuilds() const noexcept;
        u64 cacheGets() const noexcept;

        // The accessibility bus address start() resolved; empty before start.
        stl::StringView busAddress() const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        AtspiProvider(OwnPool) noexcept;
        void init() noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_ = nullptr;
    };
#endif
}
