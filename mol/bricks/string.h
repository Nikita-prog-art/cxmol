#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>

#include <std/sys/types.h>

namespace cx {
    // A single-line editable text field.
    //
    // The value lives in a fixed, preallocated buffer (valueCapacity bytes), so
    // typing allocates nothing and a frame never grows the view. `setValue()`
    // truncates longer text to the capacity and a typed character beyond it is
    // consumed without changing anything (and without a frame); `Value()` always
    // returns at most valueCapacity bytes. That is the documented truncation
    // rule — there is no overflow allocation. Truncation is cluster safe: the
    // stored prefix ends on an editing-cluster boundary and an incomplete
    // trailing sequence is dropped, so `Value()` never ends with half a code
    // point.
    //
    // Editing is byte-offset based but cluster aware: the caret always sits on
    // an editing-cluster boundary (a code point plus any combining marks), so
    // Backspace never leaves a dangling UTF-8 continuation byte and Left/Right
    // never step inside a multi-byte code point. Left/Right follow the visual
    // direction: in LTR text Right moves to the next cluster, in RTL text Right
    // moves to the previous cluster (the caret's visual x still grows to the
    // right). A neutral value (digits/punctuation only) edits left to right.
    //
    // Keys: printable keys (letters, digits, space and the punctuation keys of
    // a US layout, with their Shift variants) insert at the caret — from the
    // character a host attaches to the event when it has one (Qt6/GTK4), else
    // from cx::keyAscii(); Left/Right move by cluster in visual order,
    // Home/End jump to the logical edges of the line, Backspace and Delete
    // remove the cluster before/after the caret, Enter invokes Submit, Escape
    // blurs. Shift+arrows and Shift+Home/End extend a selection, Ctrl+A selects
    // all and Ctrl+C/X/V copy, cut and paste through the clipboard seam. A
    // printable key, a paste and an IME commit replace the selection; a
    // Backspace/Delete over a selection removes it. Ctrl/Alt chords that are not
    // shortcuts are not text. Key codes still produce ASCII; arbitrary UTF-8
    // arrives through setValue(), a paste or the IME composition events (which
    // commit at the caret).
    class String: public View {
    public:
        static constexpr u32 valueCapacity = 64;

        String() noexcept;
        ~String() override;

        String(const String&) = delete;
        String& operator=(const String&) = delete;

        void propChanged() {
            invalidate();
        }

        // CX_PROP_TEXT(Value) spelled by hand: the macro owns an stl::Buffer,
        // which would allocate while typing past its capacity.
        void setValue(cx::StringView value);
        cx::StringView Value() const noexcept;

        // Caret byte offset inside the value, always a cluster boundary.
        u32 caret() const noexcept;

        // Selection: the caret and an anchor bound the selected range, both on
        // cluster boundaries. They are equal when nothing is selected. The
        // accessors report the logical [begin, end) span, so paint and deletion
        // never depend on which end of the range the caret sits on.
        u32 anchor() const noexcept;
        u32 selectionBegin() const noexcept;
        u32 selectionEnd() const noexcept;
        bool hasSelection() const noexcept;
        cx::StringView selection() const noexcept;

        // Clipboard shortcuts go through the process-wide in-process seam
        // (mol/host/clipboard.h); a host with a system clipboard writes and
        // refreshes through it. Exposed so an app can wire a menu item to the
        // same operations the Ctrl+A/C/X/V keys use.
        void selectAll();
        void copySelection();
        void cutSelection();
        void paste();

        CX_PROP_TEXT(Hint)
        CX_PROP_ACTION(Submit)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;
        void a11yValue(stl::Buffer& out) const override;
        bool a11ySetValue(stl::StringView text) override;

        // Accessible granular edits (AT-SPI EditableText/Text, UIA text
        // provider). Offsets are UTF-8 byte offsets into Value(); the provider
        // adapters convert their own character/UTF-16 offsets at the wire
        // boundary. Each call is one state change and at most one frame, and
        // every offset clamps to a cluster boundary: an insert before the
        // cluster, a caret on the cluster's start, a delete or a selection
        // covering whole clusters. See View's a11y text seam.
        u32 a11yCaretOffset() const noexcept override;
        u32 a11ySelectionStart() const noexcept override;
        u32 a11ySelectionEnd() const noexcept override;
        bool a11yInsertText(u32 offset, cx::StringView text) override;
        bool a11yDeleteText(u32 start, u32 end) override;
        bool a11ySetCaretOffset(u32 offset) override;
        bool a11ySetSelection(u32 start, u32 end) override;

        Cursor cursor() const override;
        bool onKeyDown(Event const& event) override;
        bool onEvent(Event const& event) override;

        // IME composition: a preview shown instead of the value; commit folds it
        // into the value, cancel drops it. Both are one frame and clamp to
        // valueCapacity on a cluster boundary, like typed text.
        void startComposition(cx::StringView preview);
        void updateComposition(cx::StringView preview);
        void commitComposition();
        void cancelComposition();
        cx::StringView composition() const noexcept;
        bool composing() const noexcept;
        void paint(DrawList& out) const override;

    protected:
        Size measureContent(Constraints constraints) const override;

    private:
        bool hoveredNow() const noexcept;
        bool insert(u32 offset, cx::StringView text);
        // Removes [begin, end) and collapses caret and anchor onto `begin`.
        // Requests one frame; the caller never has to invalidate again.
        bool deleteRange(u32 begin, u32 end);
        void moveCaret(u32 offset, bool extend);

        u8 value_[valueCapacity]{};
        u32 valueLength_ = 0;
        u32 caret_ = 0;
        u32 anchor_ = 0;
        u8 composition_[valueCapacity]{};
        u32 compositionLength_ = 0;
        bool composing_ = false;
    };
}
