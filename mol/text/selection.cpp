#include <mol/text/selection.h>

#include <mol/layout/layout.h>
#include <mol/text/block.h>

namespace cx {
    namespace {
        constexpr f32 verticaltolerance = 0.5f;
    }

    u32 selectionTextLength(SelectionRun const* runs, size_t count) noexcept {
        u32 length = 0;

        for (size_t i = 0; i < count; ++i) {
            length += static_cast<u32>(runs[i].text.length());
            if (runs[i].breakAfter != SelectionBreak::None) {
                ++length;
            }
        }

        return length;
    }

    u32 selectionHit(TextBackend& backend, SelectionRun const* runs, size_t count, Point point) noexcept {
        if (runs == nullptr || count == 0) {
            return 0;
        }

        // First pass: the nearest visual line by vertical distance. Runs on one
        // line share a baseline and line ascent/descent, so they tie at zero
        // for a click inside the line.
        f32 bestVertical = unboundedSize;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const f32 top = run.baseline - run.ascent;
            const f32 bottom = run.baseline + run.descent;
            const f32 distance = point.y < top ? top - point.y : (point.y > bottom ? point.y - bottom : 0.0f);

            if (distance < bestVertical) {
                bestVertical = distance;
            }
        }

        // Second pass: among the runs on that line, the nearest horizontal box
        // wins. Its flattened begin offset is the base for the in-run hit.
        f32 bestHorizontal = unboundedSize;
        u32 bestBegin = 0;
        SelectionRun const* bestRun = nullptr;
        u32 cursor = 0;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const u32 begin = cursor;
            const u32 end = begin + static_cast<u32>(run.text.length());
            const f32 top = run.baseline - run.ascent;
            const f32 bottom = run.baseline + run.descent;
            const f32 vertical = point.y < top ? top - point.y : (point.y > bottom ? point.y - bottom : 0.0f);
            const f32 horizontal = point.x < run.x
                                       ? run.x - point.x
                                       : (point.x > run.x + run.width ? point.x - (run.x + run.width) : 0.0f);

            if (vertical <= bestVertical + verticaltolerance && horizontal < bestHorizontal) {
                bestHorizontal = horizontal;
                bestBegin = begin;
                bestRun = &run;
            }

            cursor = end + (run.breakAfter != SelectionBreak::None ? 1u : 0u);
        }

        if (bestRun == nullptr) {
            return 0;
        }

        if (bestRun->atomic) {
            return point.x < bestRun->x + bestRun->width * 0.5f
                       ? bestBegin
                       : bestBegin + static_cast<u32>(bestRun->text.length());
        }

        BlockLine line{};

        line.begin = 0;
        line.end = static_cast<u32>(bestRun->text.length());
        line.y = 0.0f;
        line.width = bestRun->width;

        return bestBegin + blockOffsetAtX(backend, bestRun->text, bestRun->style, line, point.x - bestRun->x);
    }

    void selectionAppend(SelectionRun const* runs, size_t count, u32 begin, u32 end, stl::Buffer& out) noexcept {
        if (runs == nullptr || end <= begin) {
            return;
        }

        u32 cursor = 0;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const u32 runBegin = cursor;
            const u32 runEnd = runBegin + static_cast<u32>(run.text.length());
            const bool hasBreak = run.breakAfter != SelectionBreak::None;
            const u32 next = runEnd + (hasBreak ? 1u : 0u);

            if (run.atomic) {
                if (end > runBegin && begin < runEnd) {
                    out.append(run.text.data(), run.text.length());
                }
            } else {
                const u32 a = begin > runBegin ? begin : runBegin;
                const u32 b = end < runEnd ? end : runEnd;

                if (a < b) {
                    out.append(run.text.data() + (a - runBegin), b - a);
                }
            }

            if (hasBreak && end > runEnd && begin <= runEnd) {
                const char separator = run.breakAfter == SelectionBreak::Space ? ' ' : '\n';
                out.append(&separator, 1);
            }

            cursor = next;
        }
    }

    void selectionPaint(DrawList& out, TextBackend& backend, SelectionRun const* runs, size_t count, u32 begin, u32 end, Point origin, Color color) noexcept {
        if (runs == nullptr || end <= begin) {
            return;
        }

        u32 cursor = 0;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const u32 runBegin = cursor;
            const u32 runLength = static_cast<u32>(run.text.length());
            const u32 runEnd = runBegin + runLength;

            if (run.atomic) {
                if (end > runBegin && begin < runEnd) {
                    const f32 height = run.ascent + run.descent > 0.0f ? run.ascent + run.descent : 1.0f;
                    out.rect(Rect{origin.x + run.x, origin.y + run.baseline - run.ascent, run.width, height}, color);
                }
            } else {
                const u32 a = begin > runBegin ? begin : runBegin;
                const u32 b = end < runEnd ? end : runEnd;

                if (a < b) {
                    const u32 localA = a - runBegin;
                    const u32 localB = b - runBegin;
                    f32 x0 = localA == 0 ? 0.0f : backend.measure(stl::StringView(run.text.data(), localA), run.style);
                    f32 x1 = localB == runLength ? run.width : backend.measure(stl::StringView(run.text.data(), localB), run.style);

                    if (x1 < x0) {
                        const f32 swap = x0;
                        x0 = x1;
                        x1 = swap;
                    }
                    if (x1 > run.width) {
                        x1 = run.width;
                    }
                    if (x0 < 0.0f) {
                        x0 = 0.0f;
                    }

                    const f32 width = x1 - x0;

                    if (width > 0.0f) {
                        const f32 height = run.ascent + run.descent > 0.0f ? run.ascent + run.descent : 1.0f;
                        out.rect(Rect{origin.x + run.x + x0, origin.y + run.baseline - run.ascent, width, height}, color);
                    }
                }
            }

            cursor = runEnd + (run.breakAfter != SelectionBreak::None ? 1u : 0u);
        }
    }
}
