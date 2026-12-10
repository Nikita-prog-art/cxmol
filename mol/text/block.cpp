#include <mol/text/block.h>

namespace cx {
    namespace {
        // One breakLines() call stores at most this many spans; a paragraph that
        // needs more is laid out in suffixes, which is the same greedy walk.
        constexpr size_t chunkLines = 256;

        bool isNewline(u8 ch) noexcept {
            return ch == u8'\n';
        }

        u32 findNewline(stl::StringView text, u32 from) noexcept {
            const u8* data = text.data();

            for (u32 i = from; i < text.length(); ++i) {
                if (isNewline(data[i])) {
                    return i;
                }
            }

            return static_cast<u32>(text.length());
        }
    }

    BlockLayout layoutBlock(TextBackend& backend, stl::StringView text, TextStyle style, f32 maxWidth, BlockLine* lines, size_t capacity) noexcept {
        const TextMetrics metrics = backend.metrics(style);
        BlockLayout out;

        out.lineHeight = metrics.lineHeight;

        u32 paragraphBegin = 0;

        for (;;) {
            const u32 paragraphEnd = findNewline(text, paragraphBegin);
            const stl::StringView paragraph = text.suffix(text.length() - paragraphBegin).prefix(paragraphEnd - paragraphBegin);
            u32 cursor = 0;

            for (;;) {
                LineSpan chunk[chunkLines];
                const size_t destCapacity = chunkLines;
                const LineLayout layout = backend.breakLines(paragraph.suffix(paragraph.length() - cursor), style, maxWidth, chunk, destCapacity);

                // The number of lines the paragraph still has: a truncated call
                // reports the whole suffix, so count the lines it did store and
                // continue from the end of the last one.
                out.count += layout.truncated ? layout.stored : layout.count;

                for (size_t i = 0; i < layout.stored; ++i) {
                    const u32 begin = paragraphBegin + cursor + chunk[i].begin;
                    const u32 end = paragraphBegin + cursor + chunk[i].end;
                    const stl::StringView span = text.suffix(text.length() - begin).prefix(end - begin);
                    const f32 width = span.empty() ? 0.0f : backend.measure(span, style);

                    if (width > out.width) {
                        out.width = width;
                    }

                    if (out.stored < capacity && lines != nullptr) {
                        BlockLine& line = lines[out.stored];

                        line.begin = begin;
                        line.end = end;
                        line.y = static_cast<f32>(out.stored) * metrics.lineHeight;
                        line.width = width;
                        ++out.stored;
                    }
                }

                if (!layout.truncated || layout.stored == 0) {
                    break;
                }

                cursor += chunk[layout.stored - 1].end;

                if (cursor >= paragraph.length()) {
                    break;
                }
            }

            if (paragraphEnd >= text.length()) {
                break;
            }

            paragraphBegin = paragraphEnd + 1;
        }

        out.truncated = lines != nullptr && out.stored < out.count;
        out.height = static_cast<f32>(out.count) * metrics.lineHeight;

        return out;
    }

    f32 blockHeight(TextBackend& backend, stl::StringView text, TextStyle style, f32 maxWidth) noexcept {
        return layoutBlock(backend, text, style, maxWidth, nullptr, 0).height;
    }

    size_t blockLineAt(BlockLine const* lines, size_t count, u32 offset) noexcept {
        if (lines == nullptr || count == 0) {
            return 0;
        }

        for (size_t i = 0; i + 1 < count; ++i) {
            if (offset < lines[i + 1].begin) {
                return i;
            }
        }

        return count - 1;
    }

    u32 blockOffsetAtX(TextBackend& backend, stl::StringView text, TextStyle style, BlockLine const& line, f32 x) noexcept {
        const u32 begin = line.begin < text.length() ? line.begin : static_cast<u32>(text.length());
        const u32 end = line.end < text.length() ? line.end : static_cast<u32>(text.length());
        u32 best = begin;
        f32 bestDistance = x < 0.0f ? -x : x;

        for (u32 offset = begin; offset < end; offset = nextClusterBoundary(text, offset)) {
            const u32 next = nextClusterBoundary(text, offset);
            const f32 width = backend.measure(text.suffix(text.length() - begin).prefix(next - begin), style);
            const f32 distance = width > x ? width - x : x - width;

            if (distance < bestDistance) {
                bestDistance = distance;
                best = next;
            }

            if (width > x) {
                break;
            }
        }

        return best;
    }
}
