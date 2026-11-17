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
    // Keys: A-Z, 0-9 and Space append (uppercase with Shift), Backspace deletes
    // one byte, Enter invokes Submit, Escape blurs. A byte is a byte, so the
    // field edits UTF-8 by code unit; M1 has no IME and no composing text.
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

        CX_PROP_TEXT(Hint)
        CX_PROP_ACTION(Submit)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yText(stl::Buffer& out) const override;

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

        u8 value_[valueCapacity]{};
        u32 valueLength_ = 0;
        u8 composition_[valueCapacity]{};
        u32 compositionLength_ = 0;
        bool composing_ = false;
    };
}
