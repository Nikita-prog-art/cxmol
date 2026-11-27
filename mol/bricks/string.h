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
    // rule — there is no overflow allocation.
    //
    // Editing is byte-offset based but cluster aware: the caret always sits on
    // an editing-cluster boundary (a code point plus any combining marks), so
    // Backspace never leaves a dangling UTF-8 continuation byte and Left/Right
    // never step inside a multi-byte code point. Left/Right follow the visual
    // direction: in LTR text Right moves to the next cluster, in RTL text Right
    // moves to the previous cluster (the caret's visual x still grows to the
    // right). A neutral value (digits/punctuation only) edits left to right.
    //
    // Keys: A-Z, 0-9 and Space insert at the caret (uppercase with Shift),
    // Left/Right move by cluster in visual order, Backspace deletes the cluster
    // before the caret, Enter invokes Submit, Escape blurs. Keys still produce
    // ASCII only; non-ASCII text arrives through setValue() or the IME
    // composition events (which commit arbitrary UTF-8 at the caret).
    //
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
        // valueCapacity like typed text.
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
