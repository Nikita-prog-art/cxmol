#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/text/block.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

namespace cx {
    // A multi-line editable text field: the chat input.
    //
    // The value lives in a fixed, preallocated buffer (valueCapacity bytes, at
    // most ~1024 code points), so typing allocates nothing and a frame never
    // grows the view. Text is stored verbatim, '\n' included, and painted with
    // mol/text/block.h: explicit newlines break lines and a line wider than the
    // field wraps greedily. The block scrolls inside the field when the caret
    // moves out of view; the field's own height follows Rows (a minimum) and the
    // content, capped by MaxHeight.
    //
    // Keys: printable text inserts at the caret (a host-provided character wins
    // over the key code, so a non-US layout and IME commits work); Enter invokes
    // Submit; Shift+Enter inserts a newline; Left/Right move by editing cluster;
    // Up/Down move by visual line keeping the column where it can; Home/End jump
    // to the visual line edges; Backspace/Delete remove a cluster or the
    // selection; Shift+arrows and Shift+Home/End extend the selection; Ctrl+A/C/X/V
    // are select all, copy, cut, paste; Escape blurs. A click places the caret;
    // dragging selects, double-click selects a word and triple-click selects a
    // paragraph (the wheel scrolls the field itself when its content overflows).
    //
    // Movement is logical/LTR: the caret maps to the line's left-to-right prefix
    // width. Mixed-direction paragraphs are laid out by the backend but the
    // caret column is a prefix width, which is the documented v1 limit.
    class TextArea: public View {
    public:
        static constexpr u32 valueCapacity = 4096;

        TextArea() noexcept;
        ~TextArea() override;

        TextArea(const TextArea&) = delete;
        TextArea& operator=(const TextArea&) = delete;

        void propChanged() {
            layoutValid_ = false;
            caretScrollPending_ = true;
            invalidate();
        }

        // CX_PROP_TEXT(Value) spelled by hand: the macro owns a stl::Buffer,
        // which would allocate while typing past its capacity.
        void setValue(cx::StringView value);
        cx::StringView Value() const noexcept;

        u32 caret() const noexcept;
        u32 anchor() const noexcept;

        u32 selectionBegin() const noexcept;
        u32 selectionEnd() const noexcept;
        bool hasSelection() const noexcept;
        cx::StringView selection() const noexcept;

        void selectAll();
        void copySelection();
        void cutSelection();
        void paste();

        CX_PROP_TEXT(Hint)
        // Minimum visible rows (2 by default). The field grows with its content
        // past that and past the parent's height only up to MaxHeight.
        CX_PROP(u32, Rows)
        // Hard cap on the field height in pixels; 0 (the default) means "the
        // parent's height decides".
        CX_PROP(f32, MaxHeight)
        // Draws no surface and no focus ring: the field sits inside a card that
        // owns the box (a composer), so only the text and the caret are painted.
        CX_PROP(bool, Flat)
        // Enter without Shift.
        CX_PROP_ACTION(Submit)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;
        void a11yValue(stl::Buffer& out) const override;
        bool a11ySetValue(stl::StringView text) override;

        Cursor cursor() const override;
        bool onKeyDown(Event const& event) override;
        bool onEvent(Event const& event) override;
        bool onWheel(Event const& event) override;
        void paint(DrawList& out) const override;

        // True while a mouse selection drag (including a double/triple-click
        // press) is in progress. The enclosing pane forwards moves/ups that
        // leave the field so releasing outside still ends the drag.
        bool selectionDragging() const noexcept;
        bool handleSelectionDrag(Event const& event);

        // Caret rectangle in window space (1 px wide, one line tall), exactly the
        // rectangle paint() draws; empty when the field is not focused.
        Rect caretRect() const;

        // The field grows inside a Row footer: the send button keeps its width
        // and the field takes the rest.
        bool growsInFlex() const override;

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;

    private:
        void ensureLayout(f32 textWidth) const;
        f32 textInsetX() const noexcept;
        f32 textInsetY() const noexcept;

        bool insert(u32 offset, cx::StringView text);
        bool deleteRange(u32 begin, u32 end);
        void moveCaret(u32 offset, bool extend);
        void moveHorizontal(bool left, bool extend);
        void moveVertical(i32 delta, bool extend);
        void moveEdge(bool home, bool extend);
        void placeCaretAt(Point windowPoint);
        void ensureCaretVisible(Rect textBox) const;
        Rect textBoxRect() const;
        u32 offsetAtPoint(Point windowPoint, bool clusterUnderPoint) const;
        bool wordSelectionAt(Point windowPoint, u32& begin, u32& end) const;
        bool paragraphSelectionAt(Point windowPoint, u32& begin, u32& end) const;
        void setSelection(u32 anchor, u32 caret);
        void updateMouseSelection(Point point);
        void extendMouseSelectionFromBase(Point point);
        void finishMouseSelection(Point point, bool update);

        u32 lineOfCaret() const;
        f32 caretXInLine(u32 lineIndex) const;
        Rect caretRectIn(Rect textBox) const;

        u8 value_[valueCapacity]{};
        u32 valueLength_ = 0;
        u32 caret_ = 0;
        u32 anchor_ = 0;

        mutable stl::Buffer lines_{};
        mutable BlockLayout layout_{};
        mutable f32 laidWidth_ = -1.0f;
        mutable u32 laidLength_ = 0;
        mutable bool layoutValid_ = false;
        // Internal scroll offset (pixels) and the column target of Up/Down.
        mutable f32 scrollY_ = 0.0f;
        f32 desiredX_ = -1.0f;
        // The wheel scrolls without moving the caret; the next caret/value
        // change re-arms the paint-time "bring the caret back into view" step.
        mutable bool caretScrollPending_ = true;
        bool mouseDragging_ = false;
        bool rangeDragPending_ = false;
        bool rangeDragBase_ = false;
        u32 baseAnchor_ = 0;
        u32 baseFocus_ = 0;
        bool lastClickValid_ = false;
        Point lastClickPoint_{};
        u64 lastClickUs_ = 0;
        u32 clickCount_ = 1;
    };
}
