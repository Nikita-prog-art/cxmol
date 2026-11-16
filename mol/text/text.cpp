#include <mol/text/text.h>

using namespace cx;

namespace {
    // Byte length of the UTF-8 sequence at `ptr` and its decoded code point.
    // Malformed or truncated input advances one byte and reports that byte, so
    // shaping is deterministic for arbitrary input and never loops.
    size_t decodeUtf8(const u8* ptr, size_t left, u32& codepoint) noexcept {
        const u32 b0 = ptr[0];

        if (b0 < 0x80) {
            codepoint = b0;
            return 1;
        }

        if ((b0 & 0xE0) == 0xC0 && left >= 2) {
            const u32 b1 = ptr[1];

            if ((b1 & 0xC0) == 0x80) {
                const u32 value = ((b0 & 0x1F) << 6) | (b1 & 0x3F);

                if (value >= 0x80) {
                    codepoint = value;
                    return 2;
                }
            }
        } else if ((b0 & 0xF0) == 0xE0 && left >= 3) {
            const u32 b1 = ptr[1];
            const u32 b2 = ptr[2];

            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                const u32 value = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);

                if (value >= 0x800 && (value < 0xD800 || value > 0xDFFF)) {
                    codepoint = value;
                    return 3;
                }
            }
        } else if ((b0 & 0xF8) == 0xF0 && left >= 4) {
            const u32 b1 = ptr[1];
            const u32 b2 = ptr[2];
            const u32 b3 = ptr[3];

            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                const u32 value = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);

                if (value >= 0x10000 && value <= 0x10FFFF) {
                    codepoint = value;
                    return 4;
                }
            }
        }

        codepoint = b0;
        return 1;
    }

    // First byte at or after `pos` that is not an ASCII space.
    u32 skipSpaces(stl::StringView text, u32 pos) noexcept {
        while (pos < text.length() && text[pos] == u8' ') {
            ++pos;
        }

        return pos;
    }

    // Number of code points in [begin, end).
    size_t codepointCount(stl::StringView text, u32 begin, u32 end) noexcept {
        size_t count = 0;
        u32 pos = begin;

        while (pos < end) {
            u32 codepoint = 0;

            pos += static_cast<u32>(decodeUtf8(text.data() + pos, end - pos, codepoint));
            ++count;
        }

        return count;
    }

    void storeLine(LineLayout& layout, LineSpan* spans, size_t capacity, LineSpan span) noexcept {
        if (spans != nullptr && layout.stored < capacity) {
            spans[layout.stored] = span;
            ++layout.stored;
        }
    }

    LineLayout finishLayout(LineLayout layout, f32 lineHeight) noexcept {
        layout.height = static_cast<f32>(layout.count) * lineHeight;
        layout.truncated = layout.stored < layout.count;
        return layout;
    }
}

TextBackend::~TextBackend() noexcept {
}

f32 TextBackend::measure(stl::StringView text, TextStyle style) const noexcept {
    return shape(text, style).width;
}

LineLayout TextBackend::breakLines(stl::StringView text, TextStyle style, f32 maxWidth, LineSpan* spans, size_t capacity) const noexcept {
    const TextMetrics tm = metrics(style);
    const u32 length = static_cast<u32>(text.length());
    LineLayout layout{};
    u32 pos = skipSpaces(text, 0);

    // Empty and all-space text still occupies one empty line.
    if (pos >= length) {
        storeLine(layout, spans, capacity, LineSpan{0, 0});
        ++layout.count;
        return finishLayout(layout, tm.lineHeight);
    }

    while (pos < length) {
        u32 lineBegin = pos;
        u32 lineEnd = pos;
        f32 lineWidth = 0.0f;
        f32 gapWidth = 0.0f;
        bool first = true;

        while (pos < length) {
            const u32 wordBegin = pos;
            u32 wordEnd = pos;

            while (wordEnd < length && text[wordEnd] != u8' ') {
                ++wordEnd;
            }

            const f32 wordWidth = tm.advance * static_cast<f32>(codepointCount(text, wordBegin, wordEnd));

            if (first) {
                if (wordWidth > maxWidth) {
                    // The word does not fit an empty line: split at code points.
                    // Every chunk but the last is a complete line; the last chunk
                    // stays open so a following word may still join it.
                    u32 chunkBegin = wordBegin;

                    while (chunkBegin < wordEnd) {
                        u32 chunkEnd = chunkBegin;
                        f32 chunkWidth = 0.0f;

                        while (chunkEnd < wordEnd) {
                            u32 codepoint = 0;
                            const u32 next = chunkEnd + static_cast<u32>(decodeUtf8(text.data() + chunkEnd, wordEnd - chunkEnd, codepoint));

                            if (chunkWidth > 0.0f && chunkWidth + tm.advance > maxWidth) {
                                break;
                            }

                            chunkWidth += tm.advance;
                            chunkEnd = next;
                        }

                        if (chunkEnd < wordEnd) {
                            storeLine(layout, spans, capacity, LineSpan{chunkBegin, chunkEnd});
                            ++layout.count;
                        } else {
                            lineBegin = chunkBegin;
                            lineEnd = chunkEnd;
                            lineWidth = chunkWidth;
                            first = false;
                        }

                        chunkBegin = chunkEnd;
                    }
                } else {
                    lineBegin = wordBegin;
                    lineEnd = wordEnd;
                    lineWidth = wordWidth;
                    first = false;
                }
            } else {
                if (lineWidth + gapWidth + wordWidth > maxWidth) {
                    break;
                }

                lineEnd = wordEnd;
                lineWidth += gapWidth + wordWidth;
            }

            const u32 spacesBegin = wordEnd;

            pos = skipSpaces(text, wordEnd);
            gapWidth = tm.advance * static_cast<f32>(pos - spacesBegin);
        }

        storeLine(layout, spans, capacity, LineSpan{lineBegin, lineEnd});
        ++layout.count;
    }

    return finishLayout(layout, tm.lineHeight);
}

size_t TextBackend::lineCount(stl::StringView text, TextStyle style, f32 maxWidth) const noexcept {
    return breakLines(text, style, maxWidth).count;
}

f32 TextBackend::textHeight(stl::StringView text, TextStyle style, f32 maxWidth) const noexcept {
    return breakLines(text, style, maxWidth).height;
}

bool StubTextBackend::match(stl::StringView) const noexcept {
    return true;
}

ShapedText StubTextBackend::shape(stl::StringView text, TextStyle, Glyph* glyphs, size_t capacity) const noexcept {
    ShapedText shaped{nullptr, 0, 0.0f, stubTextMetrics.ascent, stubTextMetrics.descent, 0, false};
    const size_t length = text.length();
    size_t offset = 0;
    size_t index = 0;
    f32 x = 0.0f;

    while (offset < length) {
        u32 codepoint = 0;
        const size_t bytes = decodeUtf8(text.data() + offset, length - offset, codepoint);

        if (glyphs != nullptr && index < capacity) {
            glyphs[index] = Glyph{
                codepoint,
                static_cast<u32>(offset),
                static_cast<u32>(index),
                x,
                stubTextMetrics.advance,
            };
        }

        x += stubTextMetrics.advance;
        offset += bytes;
        ++index;
    }

    shaped.glyphs = glyphs;
    shaped.width = x;
    shaped.clusters = index;

    if (glyphs != nullptr) {
        shaped.count = capacity < index ? capacity : index;
    }

    shaped.truncated = shaped.count < index;
    return shaped;
}

bool StubTextBackend::rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
    if (mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.glyphs == nullptr || shaped.count == 0) {
        return false;
    }

    // Fill the whole mask (padding bytes stay untouched), then ink one solid box
    // per glyph: its advance horizontally and ascent + descent vertically, with
    // edges truncated to whole pixels.
    for (i32 y = 0; y < height; ++y) {
        u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

        for (i32 x = 0; x < width; ++x) {
            row[x] = static_cast<u8>(0);
        }
    }

    i32 top = static_cast<i32>(origin.y);
    i32 bottom = static_cast<i32>(origin.y + shaped.ascent + shaped.descent);

    if (top < 0) {
        top = 0;
    }

    if (bottom > height) {
        bottom = height;
    }

    for (size_t i = 0; i < shaped.count; ++i) {
        const Glyph& glyph = shaped.glyphs[i];
        i32 left = static_cast<i32>(origin.x + glyph.x);
        i32 right = static_cast<i32>(origin.x + glyph.x + glyph.advance);

        if (left < 0) {
            left = 0;
        }

        if (right > width) {
            right = width;
        }

        for (i32 y = top; y < bottom; ++y) {
            u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = left; x < right; ++x) {
                row[x] = static_cast<u8>(255);
            }
        }
    }

    return true;
}

TextMetrics StubTextBackend::metrics(TextStyle) const noexcept {
    return stubTextMetrics;
}
