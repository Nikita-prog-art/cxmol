#pragma once

// Platform-free snapshot diff: the list of accessibility events that the two
// providers (AT-SPI2, UI Automation) turn into their own wire events. The diff
// is pure data over two A11ySnapshots, so it is deterministic and unit-testable
// without a bus or a window; the adapters only translate each record.
//
// Nodes are matched by their `View const*` identity, not by index: a list add
// or a pool rebind can shift pre-order indices, while a view pointer stays
// stable for the lifetime of the snapshot. Every `node` is an index into the
// *after* snapshot (the one the adapters publish), except as noted below.

#include <mol/a11y/snapshot.h>

#include <std/sys/types.h>

namespace cx {
    enum class A11yEventKind : u8 {
        // Focus moved. `node` is the index in the after snapshot; the lost
        // event is only emitted when the previously focused node still exists.
        FocusLost,
        FocusGained,
        // Accessible name changed; read the new name from after.nameOf(node).
        NameChanged,
        // Accessible value changed; read the new value from after.valueOf(node).
        ValueChanged,
        // Text edit inside a value: `offset` is a character offset and `length`
        // a character count. The span is the minimal changed range (the bytes
        // between the common prefix and the common suffix), so inserting at a
        // caret in the middle reports the inserted text, not the moved suffix.
        // Inserted text is after.valueOf(node)[offset, offset+length); deleted
        // text is before.valueOf(child)[offset, offset+length) (`child` is the
        // node's index in the before snapshot, which stays valid for it).
        TextInserted,
        TextDeleted,
        // The caret moved inside a text value: `offset` is the caret's new
        // character offset from the start of the value. A caret that only
        // moved because the text around it changed still counts: AT-SPI's
        // object:text-caret-moved is how a reader follows the insertion point.
        TextCaretMoved,
        // The selection bounds changed. `offset` is the character start and
        // `length` the character count (0 when the selection collapsed); the
        // adapters read the authoritative bounds from the published snapshot.
        TextSelectionChanged,
        // Enabled/disabled state changed (separate kinds so an adapter can map
        // them to its own enable/disable event names without re-reading state).
        EnabledChanged,
        DisabledChanged,
        // A child was added or removed on `node` (the parent). `offset` is the
        // slot the change happened at; `child` is the after-snapshot index of
        // the added node, or a11yNoNode on removal.
        ChildAdded,
        ChildRemoved,
    };

    struct A11yEvent {
        A11yEventKind kind = A11yEventKind::FocusGained;
        u32 node = a11yNoNode;
        u32 child = a11yNoNode;
        u32 offset = 0;
        u32 length = 0;
    };

    // Fixed capacity: a publish never allocates. A tree churn larger than this
    // is truncated deterministically and flagged, never silently dropped.
    inline constexpr u32 a11yMaxEvents = 256;

    struct A11yEventList {
        A11yEvent items[a11yMaxEvents];
        u32 count = 0;
        bool truncated = false;
    };

    // Fills `out` with the events that turn `before` into `after`, in a stable
    // order: focus first, then one pre-order pass over the after snapshot
    // (name, value/text, enabled, child-count per node). A node only present in
    // `after` produces no per-node event; its parent reports ChildAdded.
    void diffA11ySnapshots(A11ySnapshot const& before, A11ySnapshot const& after, A11yEventList& out) noexcept;
}
