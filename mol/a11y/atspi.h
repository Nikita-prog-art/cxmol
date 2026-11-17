#pragma once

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
#include <mol/view/view.h>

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
    // every node; Action is on buttons, Text on text fields, Application on the
    // synthetic application root.
    enum class AtspiInterfaces : u32 {
        None = 0,
        Accessible = 1u << 0,
        Component = 1u << 1,
        Action = 1u << 2,
        Text = 1u << 3,
        Application = 1u << 4,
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

    AtspiState atspiStateOf(A11yRole role, bool focused) noexcept;

    inline constexpr u32 a11yNoNode = 0xFFFFFFFFu;

    // One snapshot node: a copy of everything a platform adapter needs, so the
    // provider thread never reads the live tree. `bounds` is in window
    // coordinates (every ancestor's scroll offset subtracted, the same
    // translation paintTree() applies); `name` indexes A11ySnapshot::text.
    struct A11ySnapshotNode {
        View const* view = nullptr;
        Rect bounds{};
        u32 parent = a11yNoNode;
        u32 childCount = 0;
        u32 firstChild = 0;
        u32 nameOffset = 0;
        u32 nameLength = 0;
        A11yRole role = A11yRole::Unknown;
        bool focused = false;
        bool enabled = true;
    };

    // Fixed capacities: no platform adapter allocates per node. A tree larger
    // than the capacity is truncated deterministically in pre-order (the same
    // order dumpA11yTree prints).
    inline constexpr u32 a11ySnapshotMaxNodes = 512;
    inline constexpr u32 a11ySnapshotMaxLinks = 511;
    inline constexpr u32 a11ySnapshotMaxText = 16384;

    struct A11ySnapshot {
        A11ySnapshotNode nodes[a11ySnapshotMaxNodes];
        u32 childLinks[a11ySnapshotMaxLinks];
        char text[a11ySnapshotMaxText];
        // Index 0 is the arranged root (the Page brick). The synthetic
        // application root is not part of the snapshot; the provider adds it.
        u32 nodeCount = 0;
        u32 linkCount = 0;
        u32 textUsed = 0;

        stl::StringView nameOf(u32 index) const noexcept {
            if (index >= nodeCount) {
                return stl::StringView();
            }

            const A11ySnapshotNode& node = nodes[index];

            return stl::StringView(
                static_cast<const u8*>(static_cast<const void*>(text + node.nameOffset)),
                node.nameLength
            );
        }

        // Child `slot` of `index`, or a11yNoNode.
        u32 childAt(u32 index, u32 slot) const noexcept {
            if (index >= nodeCount || slot >= nodes[index].childCount) {
                return a11yNoNode;
            }

            return childLinks[nodes[index].firstChild + slot];
        }

        // Index of `node` inside its parent's child list, or a11yNoNode.
        u32 indexInParent(u32 node) const noexcept {
            if (node >= nodeCount || nodes[node].parent == a11yNoNode) {
                return a11yNoNode;
            }

            const A11ySnapshotNode& parent = nodes[nodes[node].parent];

            for (u32 slot = 0; slot < parent.childCount; ++slot) {
                if (childLinks[parent.firstChild + slot] == node) {
                    return slot;
                }
            }

            return a11yNoNode;
        }

        // Deepest node whose bounds contain `point`, a11yNoNode on a miss.
        u32 nodeAt(Point point) const noexcept {
            for (u32 i = 0; i < nodeCount; ++i) {
                if (nodes[i].bounds.contains(point)) {
                    // Pre-order: keep looking for a deeper hit.
                    u32 deeper = a11yNoNode;

                    for (u32 slot = 0; slot < nodes[i].childCount; ++slot) {
                        const u32 child = childAt(i, slot);

                        if (child != a11yNoNode && nodes[child].bounds.contains(point)) {
                            deeper = child;
                            break;
                        }
                    }

                    if (deeper != a11yNoNode) {
                        return deeper;
                    }

                    return i;
                }
            }

            return a11yNoNode;
        }
    };

    // Copies the arranged tree into `out` in pre-order. `out` must outlive the
    // provider thread's reads; the provider owns two of them internally.
    // Deterministic and allocation-free (the name scratch buffer is warm after
    // the first call).
    void buildA11ySnapshot(View const& root, A11ySnapshot& out) noexcept;

    // True when the tree walk fits the snapshot capacities, i.e. when a
    // truncated name/child list cannot be mistaken for real data.
    bool a11ySnapshotComplete(View const& root) noexcept;

#if defined(CX_WITH_ATSPI)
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

        // Number of D-Bus messages handled so far (tests, diagnostics).
        u64 handledMessages() const noexcept;

        // The accessibility bus address start() resolved; empty before start.
        stl::StringView busAddress() const noexcept;

    private:
        struct Impl;

        Impl* impl_ = nullptr;
    };
#endif
}
