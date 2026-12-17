#include <mol/text/selection.h>

#include <mol/layout/layout.h>
#include <mol/text/block.h>

namespace cx {
    namespace {
        constexpr f32 verticaltolerance = 0.5f;

        bool isWordCluster(stl::StringView cluster) noexcept {
            if (cluster.empty()) {
                return false;
            }

            const u8 c = cluster[0];

            if (c >= 0x80) {
                return true;
            }

            return (c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z') ||
                   (c >= u8'0' && c <= u8'9') || c == u8'_';
        }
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

    void selectionWordAtOffset(stl::StringView text, u32 offset, u32& begin, u32& end) noexcept {
        begin = 0;
        end = 0;

        if (text.empty()) {
            return;
        }

        if (offset > text.length()) {
            offset = static_cast<u32>(text.length());
        }
        if (offset >= text.length()) {
            offset = prevClusterBoundary(text, static_cast<u32>(text.length()));
        } else {
            const u32 prev = prevClusterBoundary(text, offset);
            const u32 next = nextClusterBoundary(text, prev);
            if (next > offset) {
                offset = prev;
            }
        }

        const auto clusterEndAt = [&](u32 at) -> u32 {
            if (at >= text.length()) {
                return static_cast<u32>(text.length());
            }

            u32 e = nextClusterBoundary(text, at);

            if (e <= at || e > text.length()) {
                e = static_cast<u32>(text.length());
            }

            return e;
        };

        const auto isWordAt = [&](u32 at) -> bool {
            const u32 e = clusterEndAt(at);
            return e > at && isWordCluster(stl::StringView(text.data() + at, e - at));
        };

        if (!isWordAt(offset)) {
            begin = offset;
            end = clusterEndAt(offset);
            return;
        }

        u32 wordStart = offset;

        while (wordStart > 0) {
            const u32 prev = prevClusterBoundary(text, wordStart);
            if (prev >= wordStart || !isWordAt(prev)) {
                break;
            }
            wordStart = prev;
        }

        u32 wordEnd = clusterEndAt(wordStart);

        while (wordEnd < text.length()) {
            const u32 next = clusterEndAt(wordEnd);
            if (next <= wordEnd || !isWordAt(wordEnd)) {
                break;
            }
            wordEnd = next;
        }

        begin = wordStart;
        end = wordEnd;
    }

    void selectionWordAt(TextBackend& backend, SelectionRun const* runs, size_t count, Point point, u32& begin, u32& end) noexcept {
        begin = 0;
        end = 0;

        if (runs == nullptr || count == 0) {
            return;
        }

        // A formula is atomic: a double click anywhere in its box takes the
        // whole raw source instead of a fragment of TeX. For ordinary runs the
        // nearest visual line and then the nearest horizontal box is the same
        // run a click selects; the character is the cluster under the pointer.
        u32 cursor = 0;
        f32 bestVertical = unboundedSize;
        f32 bestHorizontal = unboundedSize;
        size_t chosen = count;
        u32 chosenBegin = 0;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const u32 runBegin = cursor;
            const u32 runEnd = runBegin + static_cast<u32>(run.text.length());
            const f32 top = run.baseline - run.ascent;
            const f32 bottom = run.baseline + run.descent;

            if (run.atomic && runEnd > runBegin && point.x >= run.x &&
                point.x <= run.x + run.width && point.y >= top &&
                point.y <= bottom) {
                begin = runBegin;
                end = runEnd;
                return;
            }

            const f32 vertical = point.y < top
                                     ? top - point.y
                                     : (point.y > bottom ? point.y - bottom : 0.0f);
            const f32 horizontal = point.x < run.x
                                       ? run.x - point.x
                                       : (point.x > run.x + run.width
                                              ? point.x - (run.x + run.width)
                                              : 0.0f);

            if (vertical < bestVertical) {
                bestVertical = vertical;
                bestHorizontal = horizontal;
                chosen = i;
                chosenBegin = runBegin;
            } else if (vertical <= bestVertical + verticaltolerance &&
                       horizontal < bestHorizontal) {
                bestHorizontal = horizontal;
                chosen = i;
                chosenBegin = runBegin;
            }

            cursor = runEnd + (run.breakAfter != SelectionBreak::None ? 1u : 0u);
        }

        if (chosen >= count) {
            return;
        }

        const SelectionRun& run = runs[chosen];
        u32 clusterStart = 0;

        if (!run.text.empty()) {
            const f32 localX = point.x - run.x;
            u32 at = 0;

            while (at < run.text.length()) {
                u32 next = nextClusterBoundary(run.text, at);
                if (next <= at || next > run.text.length()) {
                    next = static_cast<u32>(run.text.length());
                }

                const f32 x1 = next == run.text.length()
                                   ? run.width
                                   : backend.measure(stl::StringView(run.text.data(), next), run.style);

                if (localX < x1 || next == run.text.length()) {
                    clusterStart = at;
                    break;
                }
                at = next;
            }
        }

        const u32 length = selectionTextLength(runs, count);
        stl::Buffer flat;

        selectionAppend(runs, count, 0, length, flat);

        const stl::StringView text(flat);

        if (text.empty()) {
            return;
        }

        u32 start = chosenBegin + clusterStart;

        if (start > text.length()) {
            start = static_cast<u32>(text.length());
        }

        selectionWordAtOffset(text, start, begin, end);
    }

    void selectionParagraphAt(SelectionRun const* runs, size_t count, Point point, u32& begin, u32& end) noexcept {
        begin = 0;
        end = 0;

        if (runs == nullptr || count == 0) {
            return;
        }

        f32 bestVertical = unboundedSize;
        size_t chosen = count;

        for (size_t i = 0; i < count; ++i) {
            const SelectionRun& run = runs[i];
            const f32 top = run.baseline - run.ascent;
            const f32 bottom = run.baseline + run.descent;
            const f32 vertical = point.y < top
                                     ? top - point.y
                                     : (point.y > bottom ? point.y - bottom : 0.0f);

            if (vertical < bestVertical) {
                bestVertical = vertical;
                chosen = i;
            }
        }

        if (chosen >= count) {
            return;
        }

        size_t first = chosen;
        while (first > 0 && runs[first - 1].breakAfter != SelectionBreak::Newline) {
            --first;
        }

        size_t last = chosen;
        while (last + 1 < count && runs[last].breakAfter != SelectionBreak::Newline) {
            ++last;
        }

        u32 cursor = 0;
        u32 paragraphBegin = 0;
        u32 paragraphEnd = 0;

        for (size_t i = 0; i <= last; ++i) {
            const SelectionRun& run = runs[i];
            const u32 runBegin = cursor;
            const u32 runEnd = runBegin + static_cast<u32>(run.text.length());

            if (i == first) {
                paragraphBegin = runBegin;
            }
            if (i == last) {
                paragraphEnd = runEnd;
            }

            cursor = runEnd + (run.breakAfter != SelectionBreak::None ? 1u : 0u);
        }

        if (paragraphEnd > paragraphBegin) {
            begin = paragraphBegin;
            end = paragraphEnd;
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
