#include <mol/a11y/events.h>

#include <std/str/view.h>

#include <string.h>

namespace cx {
    namespace {
        u32 indexOfView(A11ySnapshot const& snapshot, View const* view) noexcept {
            if (view == nullptr) {
                return a11yNoNode;
            }

            for (u32 i = 0; i < snapshot.nodeCount; ++i) {
                if (snapshot.nodes[i].view == view) {
                    return i;
                }
            }

            return a11yNoNode;
        }

        u32 focusedView(A11ySnapshot const& snapshot) noexcept {
            for (u32 i = 0; i < snapshot.nodeCount; ++i) {
                if (snapshot.nodes[i].focused) {
                    return i;
                }
            }

            return a11yNoNode;
        }

        View const* viewAt(A11ySnapshot const& snapshot, u32 parent, u32 slot) noexcept {
            const u32 child = snapshot.childAt(parent, slot);

            return child == a11yNoNode ? nullptr : snapshot.nodes[child].view;
        }

        u32 charCount(stl::StringView text) noexcept {
            u32 count = 0;
            const u8* bytes = text.data();

            for (size_t i = 0; i < text.length(); ++i) {
                if (!isContinuationByte(bytes[i])) {
                    ++count;
                }
            }

            return count;
        }

        // Byte offset of character `index`; clamped to the text length.
        u32 byteOfChar(stl::StringView text, u32 index) noexcept {
            const u8* bytes = text.data();
            u32 at = 0;
            u32 seen = 0;

            while (at < text.length() && seen < index) {
                at += sequenceLength(bytes, static_cast<u32>(text.length()), at);
                ++seen;
            }

            return at;
        }

        // Character offset of byte offset `byte`; a byte inside a sequence is
        // pulled back to the character that starts at or before it.
        u32 charOfByte(stl::StringView text, u32 byte) noexcept {
            const u32 limit = byte > text.length() ? static_cast<u32>(text.length()) : byte;
            const u8* bytes = text.data();
            u32 count = 0;

            for (u32 i = 0; i < limit; ++i) {
                if (!isContinuationByte(bytes[i])) {
                    ++count;
                }
            }

            return count;
        }

        // First byte that differs, pulled back onto a code point boundary of
        // `before` so a UTF-8 sequence is never split across an inserted and a
        // deleted span.
        u32 commonPrefix(stl::StringView before, stl::StringView after) noexcept {
            const u32 limit = static_cast<u32>(before.length() < after.length() ? before.length() : after.length());
            u32 prefix = 0;

            while (prefix < limit && before.data()[prefix] == after.data()[prefix]) {
                ++prefix;
            }

            while (prefix > 0u && prefix < before.length() && isContinuationByte(before.data()[prefix])) {
                --prefix;
            }

            return prefix;
        }

        // Bytes at the end that are identical after `prefix`. Trimming them is
        // what turns "insert at 4" into a 5-character TextChanged span instead
        // of a span over the whole moved suffix ("cold milk"): atk-adaptor's
        // text-changed (start, length) reports the edited range, and a screen
        // reader announces exactly that. Never starts inside a UTF-8 sequence.
        u32 commonSuffix(stl::StringView before, stl::StringView after, u32 prefix) noexcept {
            const u32 beforeRoom = static_cast<u32>(before.length()) - prefix;
            const u32 afterRoom = static_cast<u32>(after.length()) - prefix;
            const u32 limit = beforeRoom < afterRoom ? beforeRoom : afterRoom;
            u32 suffix = 0;

            while (suffix < limit
                   && before.data()[before.length() - 1u - suffix] == after.data()[after.length() - 1u - suffix]) {
                ++suffix;
            }

            while (suffix > 0u && isContinuationByte(after.data()[after.length() - suffix])) {
                --suffix;
            }

            return suffix;
        }

        struct DiffState {
            A11ySnapshot const& before;
            A11ySnapshot const& after;
            A11yEventList& out;

            void add(A11yEventKind kind, u32 node, u32 child = a11yNoNode, u32 offset = 0, u32 length = 0) noexcept {
                if (out.count >= a11yMaxEvents) {
                    out.truncated = true;

                    return;
                }

                A11yEvent& event = out.items[out.count++];
                event.kind = kind;
                event.node = node;
                event.child = child;
                event.offset = offset;
                event.length = length;
            }

            void textChange(u32 node, u32 oldIndex) noexcept {
                const stl::StringView oldText = before.valueOf(oldIndex);
                const stl::StringView newText = after.valueOf(node);
                const u32 prefix = commonPrefix(oldText, newText);
                const u32 suffix = commonSuffix(oldText, newText, prefix);
                const u32 oldChangedBytes = static_cast<u32>(oldText.length()) - prefix - suffix;
                const u32 newChangedBytes = static_cast<u32>(newText.length()) - prefix - suffix;
                const u32 oldChars = charCount(stl::StringView(oldText.data() + prefix, oldChangedBytes));
                const u32 newChars = charCount(stl::StringView(newText.data() + prefix, newChangedBytes));
                const u32 start = charCount(stl::StringView(newText.data(), prefix));

                if (oldChars != 0u) {
                    add(A11yEventKind::TextDeleted, node, oldIndex, start, oldChars);
                }

                if (newChars != 0u) {
                    add(A11yEventKind::TextInserted, node, oldIndex, start, newChars);
                }
            }

            void childrenChanged(u32 node, u32 oldIndex) noexcept {
                const A11ySnapshotNode& oldParent = before.nodes[oldIndex];
                const A11ySnapshotNode& newParent = after.nodes[node];
                u32 slot = 0;

                while (slot < oldParent.childCount && slot < newParent.childCount
                       && viewAt(before, oldIndex, slot) == viewAt(after, node, slot)) {
                    ++slot;
                }

                if (newParent.childCount > oldParent.childCount) {
                    const u32 child = after.childAt(node, slot);

                    add(A11yEventKind::ChildAdded, node, child, slot);
                } else if (newParent.childCount < oldParent.childCount) {
                    add(A11yEventKind::ChildRemoved, node, a11yNoNode, slot);
                }
            }
        };
    }

    void diffA11ySnapshots(A11ySnapshot const& before, A11ySnapshot const& after, A11yEventList& out) noexcept {
        out.count = 0;
        out.truncated = false;

        DiffState state{before, after, out};

        const u32 oldFocus = focusedView(before);
        const u32 newFocus = focusedView(after);
        const View* oldFocusView = oldFocus == a11yNoNode ? nullptr : before.nodes[oldFocus].view;
        const View* newFocusView = newFocus == a11yNoNode ? nullptr : after.nodes[newFocus].view;

        if (oldFocusView != newFocusView) {
            const u32 stillThere = indexOfView(after, oldFocusView);

            if (stillThere != a11yNoNode) {
                state.add(A11yEventKind::FocusLost, stillThere);
            }

            if (newFocusView != nullptr) {
                state.add(A11yEventKind::FocusGained, newFocus);
            }
        }

        for (u32 i = 0; i < after.nodeCount; ++i) {
            const A11ySnapshotNode& node = after.nodes[i];
            const u32 oldIndex = indexOfView(before, node.view);

            if (oldIndex == a11yNoNode) {
                continue;
            }

            const A11ySnapshotNode& old = before.nodes[oldIndex];

            if (!(before.nameOf(oldIndex) == after.nameOf(i))) {
                state.add(A11yEventKind::NameChanged, i);
            }

            if (!(before.valueOf(oldIndex) == after.valueOf(i))) {
                state.add(A11yEventKind::ValueChanged, i);

                if (node.role == A11yRole::TextField) {
                    state.textChange(i, oldIndex);
                }
            }

            if (old.enabled != node.enabled) {
                state.add(node.enabled ? A11yEventKind::EnabledChanged : A11yEventKind::DisabledChanged, i);
            }

            if (old.caret != node.caret) {
                state.add(A11yEventKind::TextCaretMoved, i, a11yNoNode, charOfByte(after.valueOf(i), node.caret));
            }

            const bool oldSelected = old.selectionStart != a11yNoOffset && old.selectionEnd != a11yNoOffset
                && old.selectionEnd > old.selectionStart;
            const bool newSelected = node.selectionStart != a11yNoOffset && node.selectionEnd != a11yNoOffset
                && node.selectionEnd > node.selectionStart;

            if (oldSelected != newSelected
                || (newSelected && (old.selectionStart != node.selectionStart || old.selectionEnd != node.selectionEnd))) {
                const u32 start = newSelected ? charOfByte(after.valueOf(i), node.selectionStart) : 0;
                const u32 end = newSelected ? charOfByte(after.valueOf(i), node.selectionEnd) : 0;

                state.add(A11yEventKind::TextSelectionChanged, i, a11yNoNode, start, end > start ? end - start : 0);
            }

            if (old.childCount != node.childCount) {
                state.childrenChanged(i, oldIndex);
            }
        }
    }
}
