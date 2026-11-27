#pragma once

// org.a11y.atspi.Cache items: the bulk snapshot of every accessible object,
// built on the app thread from the same A11ySnapshot the per-property methods
// serve. Cache.GetItems is then a straight serialization of this list, so a
// client's bulk query never walks the live View tree and never rebuilds the
// snapshot; the fixed capacities match the snapshot's, so a publish allocates
// nothing.
//
// The item list is platform-free data: the role/interface/state mapping is the
// same pure mapping mol/a11y/atspi uses for GetRole/GetInterfaces/GetState, so
// the AT-SPI cache is unit-testable without a bus and compiles on Windows.
//
// Layout: item 0 is the synthetic application root, item i+1 is snapshot node i
// in pre-order. An item's object path is therefore exactly the path the
// per-property methods already serve (the application root path, or the node
// index). Paths are pre-order indices, so a structural change can shift the
// paths of the nodes after it; diffAtspiCaches compares object identity per path
// and reports a Remove+Add pair for every path whose occupant changed, which is
// the truthful answer for a path-keyed cache.

#include <mol/a11y/atspi.h>
#include <mol/a11y/snapshot.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // Synthetic application root + every snapshot node. The snapshot node
    // capacity is the hard bound, so the cache never truncates the object set.
    inline constexpr u32 atspiCacheMaxItems = a11ySnapshotMaxNodes + 1u;
    // Names only (the snapshot arena also carries values), plus the application
    // name. The snapshot's own name budget plus one short app name always fits.
    inline constexpr u32 atspiCacheMaxText = a11ySnapshotMaxText + 64u;

    struct AtspiCacheItem {
        // Diff identity; never part of the wire item. The same view at the same
        // path is the same accessible object. The synthetic application root
        // has no view and is always the same object.
        View const* view = nullptr;
        // Snapshot index, or a11yNoNode for the synthetic application root.
        u32 node = a11yNoNode;
        // Snapshot index of the parent, or a11yNoNode when the parent is the
        // application root (and for the root item itself).
        u32 parent = a11yNoNode;
        // -1 only for the application root: an index in parent is what the
        // client needs to place a child in its parent's cached child array.
        i32 indexInParent = -1;
        i32 childCount = 0;
        AtspiRole role = AtspiRole::Unknown;
        AtspiInterfaces interfaces = AtspiInterfaces::None;
        AtspiState states = AtspiState::Visible;
        u32 nameOffset = 0;
        u32 nameLength = 0;
    };

    struct AtspiCache {
        AtspiCacheItem items[atspiCacheMaxItems];
        char text[atspiCacheMaxText];
        u32 count = 0;
        u32 textUsed = 0;
        // False only when a name did not fit the arena (a huge application
        // name); the object set itself never truncates.
        bool complete = true;

        stl::StringView nameOfItem(u32 item) const noexcept;
    };

    // Copies `snapshot` plus the synthetic application root into `out`:
    // deterministic, allocation-free, and the only place the cache reads the
    // snapshot. Runs on the app thread inside publish().
    void buildAtspiCache(A11ySnapshot const& snapshot, stl::StringView appName, AtspiCache& out) noexcept;

    // One AddAccessible/RemoveAccessible. `item` is the index in the after cache
    // for an add and in the before cache for a remove; the object path is
    // derived from it (0 = application root, i = snapshot node i-1).
    struct AtspiCacheChange {
        bool added = false;
        u32 item = 0;
    };

    // Two changes per item at worst (every path loses its occupant and gains a
    // new one), so a diff can never truncate a snapshot-bounded cache.
    inline constexpr u32 atspiCacheMaxChanges = 2u * atspiCacheMaxItems;

    struct AtspiCacheChanges {
        AtspiCacheChange items[atspiCacheMaxChanges];
        u32 count = 0;
        bool truncated = false;
    };

    // Stable order: ascending item index, a remove before the add of the same
    // path (the client must drop the old object before the new one occupies the
    // path). Runs on the app thread before the events are emitted, never under
    // the snapshot mutex.
    void diffAtspiCaches(AtspiCache const& before, AtspiCache const& after, AtspiCacheChanges& out) noexcept;
}
