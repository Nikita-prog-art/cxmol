#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/text/block.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

namespace cx {
    // A wrapped multi-line text block: the read-only half of a chat message.
    //
    // The text is laid out with mol/text/block.h (greedy UAX#14 wrapping plus
    // explicit '\n' breaks) against the width the parent hands down, and the
    // view's height is the line count times the backend's line height. The
    // layout is memoized by (width, text length, text bytes): a streaming
    // message that rewrites its text invalidates the memo once per update, and
    // repeated measure/paint passes of a settled block do no work.
    //
    // `Align` places each line inside the box, following that line's paragraph
    // direction for Start/End, exactly like Label. `Muted` selects the theme's
    // secondary tone (reasoning text). Lines are clipped to the view's bounds.
    class Paragraph: public View {
    public:
        Paragraph() noexcept;
        ~Paragraph() override;

        Paragraph(const Paragraph&) = delete;
        Paragraph& operator=(const Paragraph&) = delete;

        void propChanged() {
            layoutValid_ = false;
            invalidate();
        }

        CX_PROP_TEXT(Text)
        CX_PROP(bool, Muted)
        CX_PROP(TextAlign, Align)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;

        void paint(DrawList& out) const override;

        // Height of the current text at `width`, without arranging: the footer of
        // a chat window and its tests size a dynamic message this way.
        f32 heightAt(f32 width) const;

    protected:
        Size measureContent(Constraints constraints) const override;

    private:
        void ensureLayout(f32 wrapWidth) const;

        mutable BlockLayout layout_{};
        // Storage for the BlockLine array; grows only when the line count grows.
        mutable stl::Buffer lines_{};
        mutable f32 laidWidth_ = -1.0f;
        mutable u32 laidLength_ = 0;
        mutable bool layoutValid_ = false;
    };
}
