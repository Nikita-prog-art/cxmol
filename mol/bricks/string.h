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
    // blurs. Ctrl/Alt chords are shortcuts, not text. Key codes still produce
    // ASCII; arbitrary UTF-8 arrives through setValue() or the IME composition
    // events (which commit at the caret).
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

        CX_PROP_TEXT(Hint)
        CX_PROP_ACTION(Submit)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;
        void a11yValue(stl::Buffer& out) const override;
        bool a11ySetValue(stl::StringView text) override;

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

        u8 value_[valueCapacity]{};
        u32 valueLength_ = 0;
        u32 caret_ = 0;
        u8 composition_[valueCapacity]{};
        u32 compositionLength_ = 0;
        bool composing_ = false;
    };
}
