#pragma once

// Platform-free accessible snapshot: the copy of the arranged tree that every
// platform adapter (AT-SPI2, UI Automation) serves. A provider thread must never
// read the live View tree, so buildA11ySnapshot() copies everything a client can
// ask for (roles, names, window-space rects, focus, parent/child links) into a
// caller-owned buffer. Deterministic, allocation-free after the first call, and
// truncated deterministically at the fixed capacities below.

#include <mol/a11y/a11y.h>
#include <mol/view/view.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // UTF-8 helpers shared with the platform adapters: malformed bytes count as
    // one byte, the same rule the text backends use.
    constexpr bool isContinuationByte(u8 byte) noexcept {
        return (byte & 0xC0u) == 0x80u;
    }

    inline u32 sequenceLength(u8 const* bytes, u32 length, u32 index) noexcept {
        if (index >= length) {
            return 0u;
        }

        const u8 lead = bytes[index];
        u32 want = 1u;

        if ((lead & 0xE0u) == 0xC0u) {
            want = 2u;
        } else if ((lead & 0xF0u) == 0xE0u) {
            want = 3u;
        } else if ((lead & 0xF8u) == 0xF0u) {
            want = 4u;
        }

        for (u32 i = 1u; i < want; ++i) {
            if (index + i >= length || !isContinuationByte(bytes[index + i])) {
                return 1u;
            }
        }

        return want;
    }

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
        u32 valueOffset = 0;
        u32 valueLength = 0;
        // Accessible text geometry, copied from View::a11y*Offset() as UTF-8
        // byte offsets into `value`; a11yNoOffset means "no caret/selection".
        // The adapters convert to their wire unit (AT-SPI characters, UIA
        // UTF-16 units) after reading the snapshot, never from the live view.
        u32 caret = a11yNoOffset;
        u32 selectionStart = a11yNoOffset;
        u32 selectionEnd = a11yNoOffset;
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
        // application root some adapters add is not part of the snapshot.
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

        // The mutable value channel (an entry's text); empty for containers.
        // Name and value share the text arena but never overlap.
        stl::StringView valueOf(u32 index) const noexcept {
            if (index >= nodeCount) {
                return stl::StringView();
            }

            const A11ySnapshotNode& node = nodes[index];

            return stl::StringView(
                static_cast<const u8*>(static_cast<const void*>(text + node.valueOffset)),
                node.valueLength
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

    // Copies the arranged tree into `out` in pre-order. Deterministic and
    // allocation-free (one name scratch buffer per thread, warm after the first
    // call).
    void buildA11ySnapshot(View const& root, A11ySnapshot& out) noexcept;

    // Same, with a caller-owned name scratch buffer, so a provider that keeps
    // one buffer alive never touches the thread-local version.
    void buildA11ySnapshot(View const& root, A11ySnapshot& out, stl::Buffer& scratch) noexcept;

    // True when the tree walk fits the snapshot capacities, i.e. when a
    // truncated name/child list cannot be mistaken for real data.
    bool a11ySnapshotComplete(View const& root) noexcept;
}
