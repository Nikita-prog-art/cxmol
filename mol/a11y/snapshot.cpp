#include <mol/a11y/snapshot.h>

#include <std/lib/buffer.h>

#include <string.h>

namespace cx {
    namespace {
        // ---- snapshot -----------------------------------------------------

        // Window-space rectangle: arranged bounds minus every ancestor's scroll
        // offset, exactly the translation paintTree() applies while painting.
        Rect windowBoundsOf(View const& view) noexcept {
            Rect result = view.bounds();

            for (View const* ancestor = view.parent(); ancestor != nullptr; ancestor = ancestor->parent()) {
                const Point scroll = ancestor->scrollOffset();

                result.x -= scroll.x;
                result.y -= scroll.y;
            }

            return result;
        }

        bool isContinuationByte(u8 byte) noexcept {
            return (byte & 0xC0u) == 0x80u;
        }

        // Length of the UTF-8 sequence starting at `index`, clamped to `length`.
        // Malformed bytes count as one byte, like the text backends.
        u32 sequenceLength(u8 const* bytes, u32 length, u32 index) noexcept {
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

        // Copies `text` into the snapshot's text arena, truncating on a code
        // point boundary when the arena is full. Returns true when it fit.
        bool appendText(A11ySnapshot& out, stl::StringView text, bool value) noexcept {
            const u32 available = a11ySnapshotMaxText - out.textUsed;
            u32 length = static_cast<u32>(text.length() < available ? text.length() : available);
            const u8* bytes = text.data();
            const bool fit = length == text.length();

            if (!fit) {
                while (length > 0u && isContinuationByte(bytes[length])) {
                    --length;
                }
            }

            A11ySnapshotNode& node = out.nodes[out.nodeCount - 1u];

            if (value) {
                node.valueOffset = out.textUsed;
                node.valueLength = length;
            } else {
                node.nameOffset = out.textUsed;
                node.nameLength = length;
            }

            if (length != 0u) {
                memcpy(out.text + out.textUsed, bytes, length);
            }

            out.textUsed += length;

            return fit;
        }

        struct WalkState {
            A11ySnapshot& out;
            stl::Buffer& scratch;
            bool complete = true;
        };

        void walkSnapshot(WalkState& state, View const& view, u32 parent) noexcept {
            A11ySnapshot& out = state.out;

            // Virtualized spare slots are parked outside the viewport and are
            // not rendered objects; a deleted row's label and buttons stay out
            // of the mirror entirely.
            if (view.a11yIgnored()) {
                return;
            }

            if (out.nodeCount >= a11ySnapshotMaxNodes) {
                state.complete = false;

                return;
            }

            const u32 index = out.nodeCount++;
            A11ySnapshotNode& node = out.nodes[index];

            node.view = &view;
            node.role = a11yRoleOf(view);
            node.bounds = windowBoundsOf(view);
            node.parent = parent;
            node.focused = view.focused();
            node.enabled = view.a11yEnabled();
            node.caret = view.a11yCaretOffset();
            node.selectionStart = view.a11ySelectionStart();
            node.selectionEnd = view.a11ySelectionEnd();

            state.scratch.reset();
            view.a11yName(state.scratch);

            if (!appendText(out, stl::StringView(static_cast<const u8*>(state.scratch.data()), state.scratch.length()), false)) {
                state.complete = false;
            }

            state.scratch.reset();
            view.a11yValue(state.scratch);

            if (!appendText(out, stl::StringView(static_cast<const u8*>(state.scratch.data()), state.scratch.length()), true)) {
                state.complete = false;
            }

            for (size_t slot = 0; slot < view.childCount(); ++slot) {
                View* child = view.child(slot);

                if (child != nullptr) {
                    walkSnapshot(state, *child, index);
                }
            }
        }

        bool buildSnapshot(View const& root, A11ySnapshot& out, stl::Buffer& scratch) noexcept {
            out.nodeCount = 0;
            out.linkCount = 0;
            out.textUsed = 0;

            WalkState state{out, scratch};

            walkSnapshot(state, root, a11yNoNode);

            const u32 nodeCount = out.nodeCount;
            u32 childCounts[a11ySnapshotMaxNodes]{};

            for (u32 i = 1u; i < nodeCount; ++i) {
                const u32 parent = out.nodes[i].parent;

                if (parent < nodeCount) {
                    ++childCounts[parent];
                }
            }

            u32 next = 0;
            for (u32 i = 0; i < nodeCount; ++i) {
                out.nodes[i].firstChild = next;
                out.nodes[i].childCount = childCounts[i];
                next += childCounts[i];
            }

            if (next > a11ySnapshotMaxLinks) {
                state.complete = false;
            }

            u32 filled[a11ySnapshotMaxNodes]{};
            for (u32 i = 1u; i < nodeCount; ++i) {
                const u32 parent = out.nodes[i].parent;

                if (parent >= nodeCount) {
                    continue;
                }

                const u32 slot = out.nodes[parent].firstChild + filled[parent];
                ++filled[parent];

                if (slot >= a11ySnapshotMaxLinks) {
                    state.complete = false;
                    continue;
                }

                out.childLinks[slot] = i;

                if (slot + 1u > out.linkCount) {
                    out.linkCount = slot + 1u;
                }
            }

            return state.complete;
        }

        // Names need a Buffer; one reused per thread keeps buildA11ySnapshot()
        // allocation-free after the first call while staying reentrant across
        // the app/provider threads.
        stl::Buffer& nameScratch() noexcept {
            static thread_local stl::Buffer buffer;

            return buffer;
        }
    }

    void buildA11ySnapshot(View const& root, A11ySnapshot& out) noexcept {
        buildSnapshot(root, out, nameScratch());
    }

    void buildA11ySnapshot(View const& root, A11ySnapshot& out, stl::Buffer& scratch) noexcept {
        buildSnapshot(root, out, scratch);
    }

    bool a11ySnapshotComplete(View const& root) noexcept {
        // The walk reports completeness through its return value; the public API
        // has no out-parameter, so rebuild into a thread-local probe.
        A11ySnapshot& probe = []() -> A11ySnapshot& {
            static thread_local A11ySnapshot snapshot;

            return snapshot;
        }();

        return buildSnapshot(root, probe, nameScratch());
    }
}
