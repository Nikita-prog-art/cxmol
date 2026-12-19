#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <mol/text/text.h>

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
    // `Disabled` is the View-level state source (see view.h) and this brick
    // gives it meaning: a disabled field is not a Tab stop (View::canFocus()
    // consults a11yEnabled()), ignores typing, IME composition and accessible
    // writes, asks for the arrow cursor instead of the text cursor, and paints
    // muted with no caret. It stays in the tree, keeps its value and its place,
    // and the a11y snapshot reports enabled=false — a reader can still announce
    // it. Disabling a focused field blurs it.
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

        // Clipboard shortcuts go through the view context's clipboard seam
        // (mol/host/clipboard.h); a host with a system clipboard writes and
        // refreshes through it. Exposed so an app can wire a menu item to the
        // same operations the Ctrl+A/C/X/V keys use.
        void selectAll();
        void copySelection();
        void cutSelection();
        void paste();

        // Caret rectangle in window space (windowBounds() semantics): 1 px wide
        // and as tall as the text line, exactly the rectangle paint() draws.
        // This is what an embedding adapter publishes as the IME caret
        // (Qt::ImCursorRectangle, the GTK candidate-window location), so the
        // candidate window follows the caret instead of a guessed position.
        // Empty when the field is not focused or not arranged.
        Rect caretRect() const;

        CX_PROP_TEXT(Hint)
        // Horizontal placement of the value (and the hint) inside the field.
        // The default Start follows the value's paragraph direction: an RTL
        // value or hint starts at the right inner edge, an LTR/neutral one at
        // the left, exactly the pre-B6 behaviour. End and Center are the other
        // two places; the caret and the selection follow the same origin.
        CX_PROP(TextAlign, Align)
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
        // valueCapacity like typed text. `caret` is the IME cursor inside the
        // preview as a UTF-8 byte offset (Event::textCaret); noTextCaret puts it
        // at the end of the preview, the pre-B16 behaviour. The offset is
        // rounded down to an editing cluster and clamped, so the preview never
        // draws a caret inside a glyph. The committed text is inserted whole at
        // the value caret: the preview cursor only places the caret and the
        // candidate window, it does not split the commit.
        void startComposition(cx::StringView preview, u32 caret = noTextCaret);
        void updateComposition(cx::StringView preview, u32 caret = noTextCaret);
        void commitComposition();
        void cancelComposition();
        cx::StringView composition() const noexcept;
        // IME cursor inside the preview, already clamped and on a cluster
        // boundary; the preview length when the toolkit reported none and 0
        // when nothing is composing.
        u32 compositionCaret() const noexcept;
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

        // Caret geometry for an already inset outer rectangle and the run that
        // rectangle holds (`display` and its measured width, both already known
        // by the caller). Shared by paint() and caretRect() so the painted caret
        // and the published one never drift. The caret's x comes from the shaped
        // glyph positions (see caretXInRun), not from measure(prefix): in a mixed
        // run the logical prefix and the visual prefix are different lengths.
        Rect caretRectIn(Rect inner, cx::StringView display, f32 displayWidth) const;

        // Left edge of the displayed run inside `inner`: the paragraph's
        // Align resolved against the run direction. The text box is `inner`
        // inset by the theme's horizontal inset.
        f32 runOriginX(Rect inner, cx::StringView display, f32 displayWidth) const;

        // Visual x of logical byte offset `offset` inside `display`, relative to
        // the run origin, from the shaped glyphs (their x and their UAX#9
        // level). In an RTL cluster the caret sits at the cluster's right edge,
        // at its left edge in LTR; at the logical end it is the end edge of the
        // last logical cluster. Returns false when the fixed caret scratch
        // could not hold the whole run, so the caller can fall back to the
        // historical measure(prefix) position.
        bool caretXInRun(cx::StringView display, u32 offset, f32& x) const;

        u8 value_[valueCapacity]{};
        u32 valueLength_ = 0;
        u32 caret_ = 0;
        u32 anchor_ = 0;
        u8 composition_[valueCapacity]{};
        u32 compositionLength_ = 0;
        // Clamped, cluster-aligned IME cursor inside composition_; meaningful
        // only while composing_ (0 otherwise).
        u32 compositionCaret_ = 0;
        bool composing_ = false;
    };
}
