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

    // ---- direction and editing clusters -----------------------------------

    struct CodepointRange {
        u32 first;
        u32 last;
    };

    // Strong R/AL scripts: Hebrew, Arabic (all blocks), Syriac, Thaana, NKo and
    // the smaller RTL historical scripts. These are the blocks whose letters
    // may start an RTL paragraph.
    constexpr CodepointRange rtlRanges[] = {
        {0x0590, 0x05FF}, {0x0600, 0x06FF}, {0x0700, 0x074F}, {0x0750, 0x077F}, {0x0780, 0x07BF}, {0x07C0, 0x07FF}, {0x0800, 0x083F}, {0x0840, 0x085F}, {0x0860, 0x086F},
        {0x0870, 0x089F}, {0x08A0, 0x08FF}, {0xFB1D, 0xFB4F}, {0xFB50, 0xFDFF}, {0xFE70, 0xFEFF}, {0x10800, 0x10BFF}, {0x10C00, 0x10CFF}, {0x10D00, 0x10D3F}, {0x10E60, 0x10E7F},
        {0x10E80, 0x10EBF}, {0x10F00, 0x10F2F}, {0x10F30, 0x10F6F}, {0x10F70, 0x10FAF}, {0x10FB0, 0x10FDF}, {0x10FE0, 0x10FFF}, {0x1E800, 0x1E8DF}, {0x1E900, 0x1E95F}, {0x1EC70, 0x1ECBF},
        {0x1ED00, 0x1ED4F}, {0x1EE00, 0x1EEFF},
    };

    // Strong L scripts. Block granularity is enough for paragraph direction:
    // the first character inside one of these blocks starts an LTR paragraph.
    // Punctuation-only blocks (arrows, CJK symbols, emoji, ...) are not listed,
    // so they fall through to Neutral and are skipped.
    constexpr CodepointRange ltrRanges[] = {
        {0x0041, 0x005A}, {0x0061, 0x007A}, {0x00AA, 0x00AA}, {0x00B5, 0x00B5}, {0x00BA, 0x00BA}, {0x00C0, 0x00D6}, {0x00D8, 0x00F6}, {0x00F8, 0x02B8}, {0x0370, 0x0373},
        {0x0376, 0x037D}, {0x037F, 0x0383}, {0x0386, 0x0386}, {0x0388, 0x038A}, {0x038C, 0x038C}, {0x038E, 0x03FF}, {0x0400, 0x052F}, {0x0531, 0x058F}, {0x0900, 0x0DFF},
        {0x0E00, 0x0EFF}, {0x1000, 0x109F}, {0x10A0, 0x10FF}, {0x1100, 0x11FF}, {0x1200, 0x137F}, {0x13A0, 0x13FF}, {0x1400, 0x167F}, {0x1780, 0x17FF}, {0x1A00, 0x1AAF},
        {0x1E00, 0x1FFF}, {0x2C60, 0x2C7F}, {0x2E80, 0x2EFF}, {0x3040, 0x30FF}, {0x3100, 0x312F}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xA000, 0xA4CF}, {0xA720, 0xA7FF},
        {0xAB30, 0xAB6F}, {0xAC00, 0xD7AF}, {0xF900, 0xFAFF}, {0x20000, 0x2FA1F},
    };

    // Code points that always continue the preceding editing cluster: combining
    // marks (the Latin/Greek/Cyrillic/Hebrew/Arabic mark blocks), joiners and
    // variation selectors. This is an approximation of UAX#29 grapheme clusters;
    // full segmentation (Indic conjuncts, emoji sequences) is out of scope.
    constexpr CodepointRange clusterExtendRanges[] = {
        {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2}, {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A}, {0x061C, 0x061C},
        {0x064B, 0x065F}, {0x0670, 0x0670}, {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x06E7, 0x06E8}, {0x06EA, 0x06ED}, {0x0711, 0x0711}, {0x0730, 0x074A}, {0x07A6, 0x07B0},
        {0x07EB, 0x07F3}, {0x0816, 0x0819}, {0x081B, 0x0823}, {0x0825, 0x0827}, {0x0829, 0x082D}, {0x0859, 0x085B}, {0x08D3, 0x08E1}, {0x08E3, 0x08FF}, {0x1AB0, 0x1AFF},
        {0x1DC0, 0x1DFF}, {0x200C, 0x200D}, {0x20D0, 0x20FF}, {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xE0020, 0xE007F}, {0xE0100, 0xE01EF}, {0x1F3FB, 0x1F3FF},
    };

    bool inRanges(u32 codepoint, const CodepointRange* ranges, size_t count) noexcept {
        for (size_t i = 0; i < count; ++i) {
            if (codepoint >= ranges[i].first && codepoint <= ranges[i].last) {
                return true;
            }
        }

        return false;
    }

    template <size_t N>
    bool inRanges(u32 codepoint, const CodepointRange (&ranges)[N]) noexcept {
        return inRanges(codepoint, ranges, N);
    }

    // Neutral border cases that live inside a strong block: middle dot, Greek
    // ano teleia and the Greek tonos/modifier symbols are punctuation, and
    // multiply/divide are math symbols. Arabic-block punctuation is *not*
    // excepted: it shares the RTL block and is claimed as RTL, so a leading
    // Arabic comma biases the paragraph RTL. That block bias is the documented
    // approximation; the full bidi algorithm would let the punctuation inherit
    // the following letter's direction instead.
    bool isNeutralBorder(u32 codepoint) noexcept {
        return codepoint == 0x00B7u || codepoint == 0x0374u || codepoint == 0x0375u || codepoint == 0x037Eu || codepoint == 0x0384u || codepoint == 0x0385u || codepoint == 0x0387u || codepoint == 0x00D7u || codepoint == 0x00F7u;
    }

    TextDirection directionOf(u32 codepoint) noexcept {
        // The explicit direction marks are strong by definition.
        if (codepoint == 0x200Fu || codepoint == 0x061Cu) {
            return TextDirection::Rtl;
        }
        if (codepoint == 0x200Eu) {
            return TextDirection::Ltr;
        }
        if (inRanges(codepoint, rtlRanges)) {
            return TextDirection::Rtl;
        }
        if (!isNeutralBorder(codepoint) && inRanges(codepoint, ltrRanges)) {
            return TextDirection::Ltr;
        }

        return TextDirection::Neutral;
    }

    bool extendsCluster(u32 codepoint) noexcept {
        return inRanges(codepoint, clusterExtendRanges);
    }

    // ---- UAX#14 line breaking ---------------------------------------------

    // The line-break classes mol/text implements. UAX#14 has ~40 classes and as
    // many rules; this is the subset that changes visible layout: spaces,
    // invisible opportunities (ZWSP), glue (NBSP and friends), hyphens and
    // dashes, opening and closing punctuation, and the extending code points
    // that may never be separated from their base.
    enum class BreakClass : u8 {
        Space,     // SP: ASCII space, the one delimiter dropped at a break
        ZeroWidth, // ZW: U+200B, an opportunity that carries no ink
        Glue,      // GL/WJ: NBSP and friends, no opportunity on either side
        Hyphen,    // HY/BA: hyphen and dashes, break after, never before
        Open,      // OP: opening punctuation, never at the end of a line
        Close,     // CL/CP/EX/IS: closing punctuation, never at the start of one
        Extend,    // CM/Mn/Me/VS: joins the preceding cluster
        Zwj,       // U+200D: no opportunity right after it
        Alnum,     // everything else: letters, digits, symbols
    };

    // Line-break class tables, in the same shape as the direction tables above:
    // singletons and contiguous ranges, searched with inRanges().
    //
    // Glue (LB12, no opportunity on either side): NBSP, figure space,
    // non-breaking hyphen, narrow NBSP, word joiner, zero width no-break space.
    constexpr CodepointRange glueRanges[] = {
        {0x00A0, 0x00A0}, {0x2007, 0x2007}, {0x2011, 0x2011}, {0x202F, 0x202F}, {0x2060, 0x2060}, {0xFEFF, 0xFEFF},
    };

    // Hyphens and dashes (LB21, break after, never before): hyphen-minus, soft
    // hyphen, Armenian hyphen, hyphen..horizontal bar, double oblique hyphen.
    constexpr CodepointRange hyphenRanges[] = {
        {0x002D, 0x002D}, {0x00AD, 0x00AD}, {0x058A, 0x058A}, {0x2010, 0x2015}, {0x2E17, 0x2E17},
    };

    // Opening punctuation (LB14, never at the end of a line): brackets,
    // guillemets, opening quotes and the CJK bracket set.
    constexpr CodepointRange openRanges[] = {
        {0x0028, 0x0028}, {0x005B, 0x005B}, {0x007B, 0x007B}, {0x00AB, 0x00AB}, {0x2018, 0x2018}, {0x201C, 0x201C}, {0x2039, 0x2039},
        {0x2045, 0x2045}, {0x207D, 0x207D}, {0x208D, 0x208D}, {0x2329, 0x2329}, {0x3008, 0x3008}, {0x300A, 0x300A}, {0x300C, 0x300C},
        {0x300E, 0x300E}, {0x3010, 0x3010}, {0x3014, 0x3014}, {0x3016, 0x3016},
    };

    // Closing punctuation (LB13, never at the start of a line): brackets,
    // guillemets, closing quotes, the stops, percent and the CJK set.
    constexpr CodepointRange closeRanges[] = {
        {0x0021, 0x0021}, {0x0025, 0x0025}, {0x0029, 0x0029}, {0x002C, 0x002C}, {0x002E, 0x002E}, {0x003A, 0x003B}, {0x003F, 0x003F},
        {0x005D, 0x005D}, {0x007D, 0x007D}, {0x00BB, 0x00BB}, {0x2019, 0x2019}, {0x201D, 0x201D}, {0x2026, 0x2026}, {0x203A, 0x203A},
        {0x2046, 0x2046}, {0x207E, 0x207E}, {0x208E, 0x208E}, {0x232A, 0x232A}, {0x3001, 0x3002}, {0x3009, 0x3009}, {0x300B, 0x300B},
        {0x300D, 0x300D}, {0x300F, 0x300F}, {0x3011, 0x3011}, {0x3015, 0x3015}, {0x3017, 0x3017}, {0xFF01, 0xFF01}, {0xFF09, 0xFF09},
        {0xFF0C, 0xFF0C}, {0xFF0E, 0xFF0E}, {0xFF1A, 0xFF1B}, {0xFF1F, 0xFF1F},
    };

    BreakClass breakClassOf(u32 codepoint) noexcept {
        if (codepoint == 0x0020u) {
            return BreakClass::Space;
        }

        if (codepoint == 0x200Bu) {
            return BreakClass::ZeroWidth;
        }

        if (codepoint == 0x200Du) {
            return BreakClass::Zwj;
        }

        if (inRanges(codepoint, glueRanges)) {
            return BreakClass::Glue;
        }

        if (inRanges(codepoint, hyphenRanges)) {
            return BreakClass::Hyphen;
        }

        if (inRanges(codepoint, openRanges)) {
            return BreakClass::Open;
        }

        if (inRanges(codepoint, closeRanges)) {
            return BreakClass::Close;
        }

        if (extendsCluster(codepoint)) {
            return BreakClass::Extend;
        }

        return BreakClass::Alnum;
    }

    // True when a line may break before a code point of class `cls` whose
    // preceding cluster has class `prev`. `afterOpener` marks a run of spaces
    // that directly follows an opening punctuation mark.
    //
    // The rules are the pairwise part of UAX#14 that is cheap to evaluate:
    // LB7 (no break before a space), LB9 (no break before a mark), LB13 (no
    // break before a closer), LB21 (no break before a hyphen), LB12 (no break
    // around glue), LB8a (no break after a ZWJ), LB14 (OP SP* x), and LB28
    // (no break between word characters), plus the ZW opportunity of LB8.
    bool allowsBreakBefore(BreakClass prev, BreakClass cls, bool afterOpener) noexcept {
        switch (cls) {
            case BreakClass::Space:
            case BreakClass::ZeroWidth:
            case BreakClass::Glue:
            case BreakClass::Hyphen:
            case BreakClass::Close:
            case BreakClass::Extend:
            case BreakClass::Zwj:
                return false;
            default:
                break;
        }

        switch (prev) {
            case BreakClass::Open:
            case BreakClass::Glue:
            case BreakClass::Zwj:
                return false;
            default:
                break;
        }

        if (afterOpener) {
            return false;
        }

        switch (prev) {
            case BreakClass::Space:
            case BreakClass::ZeroWidth:
            case BreakClass::Hyphen:
            case BreakClass::Close:
                return true;
            default:
                return false;
        }
    }

    // Byte offset of the forced-split boundary after `offset`: the base code
    // point plus every following extending code point, and the whole ZWJ
    // sequence (the code point after U+200D belongs to the same cluster, like
    // UAX#29 GB11), because a line must never start with a combining mark or
    // inside a sequence a ZWJ has joined.
    u32 nextSplitBoundary(stl::StringView text, u32 offset) noexcept {
        const u32 length = static_cast<u32>(text.length());

        if (offset >= length) {
            return length;
        }

        u32 position = offset;
        u32 codepoint = 0;
        bool joined = false;

        position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

        while (position < length) {
            const u32 before = position;

            position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

            if (codepoint == 0x200Du) {
                joined = true;
            } else if (!extendsCluster(codepoint)) {
                // A delimiter space never joins a ZWJ sequence, and a cluster
                // always ends before it so the space run stays skippable.
                if (!joined || codepoint == 0x0020u) {
                    return before;
                }

                // The code point after a ZWJ continues the sequence; keep
                // scanning for its own marks and joiners.
                joined = false;
            }
        }

        return position;
    }

    // First cluster boundary at or after `pos` that does not start with an
    // ASCII space. A space is skipped together with the marks that follow it,
    // so a line never starts with a combining mark left over by a delimiter
    // run (the marks belong to the dropped spaces, exactly like the space).
    u32 skipSpaceClusters(stl::StringView text, u32 pos) noexcept {
        while (pos < text.length() && text[pos] == u8' ') {
            pos = nextSplitBoundary(text, pos);
        }

        return pos;
    }

    // Extends a forced line end over the clusters that may not open a line: a
    // closer or a hyphen sticks to the text before it (LB13, LB21), and a line
    // never ends with an opener (LB14), so an opener drags the next cluster
    // onto its line instead of dangling. The loop is bounded by the run of such
    // clusters, so it always terminates.
    u32 absorbGlued(stl::StringView text, u32 offset, BreakClass tail) noexcept {
        const u32 length = static_cast<u32>(text.length());
        u32 position = offset;

        while (position < length) {
            u32 codepoint = 0;

            decodeUtf8(text.data() + position, length - position, codepoint);

            const BreakClass cls = breakClassOf(codepoint);

            if (cls == BreakClass::Space) {
                break;
            }

            if (tail != BreakClass::Open && cls != BreakClass::Close && cls != BreakClass::Hyphen) {
                break;
            }

            position = nextSplitBoundary(text, position);
            tail = cls;
        }

        return position;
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

TextDirection cx::textDirection(stl::StringView text) noexcept {
    size_t offset = 0;

    while (offset < text.length()) {
        u32 codepoint = 0;

        offset += decodeUtf8(text.data() + offset, text.length() - offset, codepoint);

        const TextDirection direction = directionOf(codepoint);

        if (direction != TextDirection::Neutral) {
            return direction;
        }
    }

    return TextDirection::Neutral;
}

u32 cx::nextClusterBoundary(stl::StringView text, u32 offset) noexcept {
    const u32 length = static_cast<u32>(text.length());

    if (offset >= length) {
        return length;
    }

    u32 position = offset;
    u32 codepoint = 0;

    position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

    while (position < length) {
        const u32 before = position;

        position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

        if (!extendsCluster(codepoint)) {
            // `position` starts a new cluster: the boundary is its first byte.
            return before;
        }
    }

    return position;
}

u32 cx::prevClusterBoundary(stl::StringView text, u32 offset) noexcept {
    const u32 length = static_cast<u32>(text.length());
    const u32 limit = offset > length ? length : offset;
    u32 previous = 0;
    u32 boundary = nextClusterBoundary(text, 0);

    while (boundary < limit) {
        previous = boundary;
        boundary = nextClusterBoundary(text, boundary);
    }

    // A boundary equal to `limit` means the last cluster before it starts at
    // `previous`; a boundary past it means `limit` sits inside a cluster and the
    // caller gets that cluster's start, never a UTF-8 continuation byte.
    return previous;
}

TextBackend::~TextBackend() noexcept {
}

f32 TextBackend::lineAdvance(stl::StringView text, TextStyle style) const noexcept {
    // One nominal advance per code point. Exact for the stub (8 px per code
    // point at every size); a proportional backend overrides this.
    return metrics(style).advance * static_cast<f32>(codepointCount(text, 0, static_cast<u32>(text.length())));
}

f32 TextBackend::measure(stl::StringView text, TextStyle style) const noexcept {
    return shape(text, style).width;
}

LineLayout TextBackend::breakLines(stl::StringView text, TextStyle style, f32 maxWidth, LineSpan* spans, size_t capacity) const noexcept {
    const TextMetrics tm = metrics(style);
    const u32 length = static_cast<u32>(text.length());
    LineLayout layout{};
    u32 pos = skipSpaceClusters(text, 0);

    // Empty and all-space text still occupies one empty line.
    if (pos >= length) {
        storeLine(layout, spans, capacity, LineSpan{0, 0});
        ++layout.count;
        return finishLayout(layout, tm.lineHeight);
    }

    while (pos < length) {
        const u32 lineBegin = pos;
        u32 cursor = pos;
        f32 width = 0.0f;

        // State of the cluster before the cursor: the class the break rules
        // look at, the last whole cluster that fits the line, and the run of
        // ASCII spaces the cursor is inside (spaces at a break belong to
        // neither line, so the line ends before the run).
        BreakClass lastClass = BreakClass::Space;
        u32 lastFitEnd = pos;
        BreakClass lastFitClass = BreakClass::Space;
        bool inSpaceRun = false;
        bool spaceRunAfterOpener = false;
        u32 spaceRunBegin = pos;

        // The last allowed break before the cursor: the line ends at
        // `opportunityEnd` and the next one starts at `opportunityNext`.
        bool hasOpportunity = false;
        u32 opportunityEnd = pos;
        u32 opportunityNext = pos;

        bool lineDone = false;

        while (cursor < length && !lineDone) {
            const u32 clusterBegin = cursor;
            const u32 clusterEnd = nextSplitBoundary(text, clusterBegin);
            u32 codepoint = 0;

            decodeUtf8(text.data() + clusterBegin, clusterEnd - clusterBegin, codepoint);

            const BreakClass cls = breakClassOf(codepoint);
            const f32 clusterWidth = lineAdvance(stl::StringView(text.data() + clusterBegin, clusterEnd - clusterBegin), style);

            // Opportunities are only recorded at cluster starts, so a base and
            // its marks (or a whole ZWJ sequence) are one unit for every rule.
            if (clusterBegin > lineBegin) {
                const BreakClass prev = inSpaceRun ? BreakClass::Space : lastClass;
                const u32 end = inSpaceRun ? spaceRunBegin : clusterBegin;

                if (end > lineBegin && allowsBreakBefore(prev, cls, inSpaceRun && spaceRunAfterOpener)) {
                    hasOpportunity = true;
                    opportunityEnd = end;
                    opportunityNext = clusterBegin;
                }
            }

            width += clusterWidth;

            if (width > maxWidth && cls != BreakClass::Space) {
                // Trailing spaces never break a line by themselves: the run is
                // dropped only when the cluster after it decides the line end.
                if (hasOpportunity) {
                    storeLine(layout, spans, capacity, LineSpan{lineBegin, opportunityEnd});
                    ++layout.count;
                    pos = opportunityNext;
                } else {
                    u32 lineEnd = 0;

                    if (inSpaceRun) {
                        // Trimmed to the run start unless a glued cluster keeps
                        // the spaces inside the line.
                        const u32 absorbed = absorbGlued(text, clusterBegin, lastClass);

                        lineEnd = absorbed > clusterBegin ? absorbed : spaceRunBegin;
                    } else if (lastFitEnd > lineBegin) {
                        lineEnd = absorbGlued(text, lastFitEnd, lastFitClass);
                    } else {
                        // Not even one cluster fits: take the first one whole.
                        lineEnd = absorbGlued(text, clusterEnd, cls);
                    }

                    storeLine(layout, spans, capacity, LineSpan{lineBegin, lineEnd});
                    ++layout.count;
                    pos = lineEnd;
                }

                lineDone = true;
                break;
            }

            if (width <= maxWidth) {
                lastFitEnd = clusterEnd;
                lastFitClass = cls;
            }

            if (cls == BreakClass::Space) {
                if (!inSpaceRun) {
                    inSpaceRun = true;
                    spaceRunBegin = clusterBegin;
                    spaceRunAfterOpener = lastClass == BreakClass::Open;
                }
            } else {
                inSpaceRun = false;
                lastClass = cls;
            }

            cursor = clusterEnd;
        }

        if (!lineDone) {
            // The text ends inside the line; trailing spaces belong to neither
            // line, exactly like the spaces a break drops.
            storeLine(layout, spans, capacity, LineSpan{lineBegin, inSpaceRun ? spaceRunBegin : length});
            ++layout.count;
            pos = length;
        }

        pos = skipSpaceClusters(text, pos);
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
            // No shaper here: one box per code point, and the id stays unset so
            // rasterize() keeps drawing the box from the code point.
            glyphs[index] = Glyph{
                codepoint,
                static_cast<u32>(offset),
                static_cast<u32>(index),
                x,
                stubTextMetrics.advance,
                noGlyphId,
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
