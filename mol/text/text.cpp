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

    // Regional indicators pair into one cluster (a flag emoji, UAX#29 GB12/13).
    bool isRegionalIndicator(u32 codepoint) noexcept {
        return codepoint >= 0x1F1E6u && codepoint <= 0x1F1FFu;
    }

    // ---- UAX#9 bidi classes, levels and mirroring -------------------------
    //
    // The class table is range based, like the direction tables above. It is
    // deliberately the subset the rules consume: strong L/R/AL scripts, the
    // number and separator classes that W2-W7 need, combining marks (NSM),
    // whitespace and the boundary neutrals. Unlisted code points fall back to
    // directionOf() and then ON (see bidiClassOf).

    // Boundary neutrals and explicit formatting controls. UAX#9 X9 removes
    // these before the rules; mol/text keeps them as ON in the weak/neutral
    // passes and resets their level in L1, which is the same visual result for
    // a line without embeddings. 0x061C (ALM) is AL, not BN, and is not listed.
    constexpr CodepointRange bidiBnRanges[] = {
        {0x0000, 0x0008}, {0x000E, 0x001B}, {0x007F, 0x0084}, {0x0086, 0x009F}, {0x00AD, 0x00AD}, {0x180E, 0x180E}, {0x200B, 0x200D}, {0x202A, 0x202E}, {0x2060, 0x2064},
        {0x2066, 0x206F}, {0xFEFF, 0xFEFF}, {0xFFF9, 0xFFFB}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE007F},
    };

    // Paragraph/segment separators and whitespace.
    constexpr CodepointRange bidiBRanges[] = {
        {0x000A, 0x000A}, {0x000D, 0x000D}, {0x001C, 0x001E}, {0x0085, 0x0085}, {0x2029, 0x2029},
    };

    constexpr CodepointRange bidiSRanges[] = {
        {0x0009, 0x0009}, {0x000B, 0x000B}, {0x001F, 0x001F},
    };

    constexpr CodepointRange bidiWsRanges[] = {
        {0x0020, 0x0020}, {0x1680, 0x1680}, {0x2000, 0x200A}, {0x205F, 0x205F}, {0x3000, 0x3000},
    };

    // Arabic numbers (AN): Arabic-Indic digits, the Arabic separators and the
    // end-of-ayah sign.
    constexpr CodepointRange bidiAnRanges[] = {
        {0x0600, 0x0605}, {0x0660, 0x0669}, {0x066B, 0x066C}, {0x06DD, 0x06DD}, {0x08E2, 0x08E2},
    };

    // European numbers (EN): ASCII digits, superscript/subscript digits, the
    // extended Arabic-Indic digits and fullwidth digits.
    constexpr CodepointRange bidiEnRanges[] = {
        {0x0030, 0x0039}, {0x00B2, 0x00B3}, {0x00B9, 0x00B9}, {0x06F0, 0x06F9}, {0x2070, 0x2070}, {0x2074, 0x2079}, {0x2080, 0x2089}, {0xFF10, 0xFF19},
    };

    // European/Arabic separators: the weak classes W4 and W6 care about.
    constexpr CodepointRange bidiEsRanges[] = {
        {0x002B, 0x002B}, {0x002D, 0x002D}, {0x207A, 0x207B}, {0x208A, 0x208B}, {0x2212, 0x2212}, {0xFB29, 0xFB29},
    };

    constexpr CodepointRange bidiCsRanges[] = {
        {0x002C, 0x002C}, {0x002E, 0x002F}, {0x003A, 0x003A}, {0x00A0, 0x00A0}, {0x060C, 0x060C}, {0x202F, 0x202F}, {0x2044, 0x2044}, {0xFE50, 0xFE50}, {0xFE52, 0xFE52},
        {0xFE55, 0xFE55}, {0xFF0C, 0xFF0C}, {0xFF0E, 0xFF0F}, {0xFF1A, 0xFF1A},
    };

    // European terminators (ET): currency and percent signs and the signs that
    // W5 attaches to a European number.
    constexpr CodepointRange bidiEtRanges[] = {
        {0x0023, 0x0025}, {0x00A2, 0x00A5}, {0x00B0, 0x00B1}, {0x066A, 0x066A}, {0x09F2, 0x09F3}, {0x0AF1, 0x0AF1}, {0x0BF9, 0x0BF9}, {0x0E3F, 0x0E3F}, {0x17DB, 0x17DB},
        {0x2030, 0x2034}, {0x20A0, 0x20CF}, {0x212E, 0x212E}, {0x2213, 0x2213}, {0xA838, 0xA838}, {0xFE5F, 0xFE5F}, {0xFE69, 0xFE6A}, {0xFF03, 0xFF05}, {0xFFE0, 0xFFE1},
        {0xFFE5, 0xFFE6},
    };

    // L4 table: Unicode Bidi_Mirroring_Glyph for the common bracket, quote and
    // math punctuation. The full table has ~360 pairs; this is the compact
    // subset UI text actually uses, stored as an involutive pair list and
    // searched linearly (a glyph is looked up only at an odd level).
    struct MirrorPair {
        u32 first;
        u32 second;
    };

    constexpr MirrorPair mirrorPairs[] = {
        {0x0028, 0x0029}, {0x003C, 0x003E}, {0x005B, 0x005D}, {0x007B, 0x007D}, {0x00AB, 0x00BB}, {0x2018, 0x2019}, {0x201A, 0x201B}, {0x201C, 0x201D}, {0x201E, 0x201F},
        {0x2039, 0x203A}, {0x2045, 0x2046}, {0x207D, 0x207E}, {0x208D, 0x208E}, {0x2208, 0x220B}, {0x2209, 0x220C}, {0x220A, 0x220D}, {0x223C, 0x223D}, {0x2252, 0x2253},
        {0x2264, 0x2265}, {0x2266, 0x2267}, {0x2268, 0x2269}, {0x226A, 0x226B}, {0x226E, 0x226F}, {0x2270, 0x2271}, {0x2272, 0x2273}, {0x2274, 0x2275}, {0x2276, 0x2277},
        {0x2278, 0x2279}, {0x227A, 0x227B}, {0x227C, 0x227D}, {0x227E, 0x227F}, {0x2280, 0x2281}, {0x2282, 0x2283}, {0x2284, 0x2285}, {0x2286, 0x2287}, {0x2288, 0x2289},
        {0x228A, 0x228B}, {0x228F, 0x2290}, {0x2291, 0x2292}, {0x2293, 0x2294}, {0x2295, 0x2296}, {0x2297, 0x2298}, {0x2299, 0x229A}, {0x229B, 0x229C}, {0x229D, 0x229E},
        {0x229F, 0x22A0}, {0x22A1, 0x22A2}, {0x22A3, 0x22A4}, {0x22A5, 0x22A6}, {0x22A7, 0x22A8}, {0x22A9, 0x22AA}, {0x22AB, 0x22AC}, {0x22AD, 0x22AE}, {0x22AF, 0x22B0},
        {0x22B1, 0x22B2}, {0x22B3, 0x22B4}, {0x22B5, 0x22B6}, {0x22B7, 0x22B8}, {0x22B9, 0x22BA}, {0x22BB, 0x22BC}, {0x22BD, 0x22BE}, {0x22BF, 0x22C0}, {0x22C1, 0x22C2},
        {0x22C3, 0x22C4}, {0x22C5, 0x22C6}, {0x22C7, 0x22C8}, {0x22C9, 0x22CA}, {0x22CB, 0x22CC}, {0x22CD, 0x22CE}, {0x22D0, 0x22D1}, {0x22D6, 0x22D7}, {0x22D8, 0x22D9},
        {0x22DA, 0x22DB}, {0x22DC, 0x22DD}, {0x22DE, 0x22DF}, {0x22E0, 0x22E1}, {0x22E2, 0x22E3}, {0x22E4, 0x22E5}, {0x22E6, 0x22E7}, {0x22E8, 0x22E9}, {0x22EA, 0x22EB},
        {0x22EC, 0x22ED}, {0x22F0, 0x22F1}, {0x2308, 0x2309}, {0x230A, 0x230B}, {0x2329, 0x232A}, {0x2768, 0x2769}, {0x276A, 0x276B}, {0x276C, 0x276D}, {0x276E, 0x276F},
        {0x2770, 0x2771}, {0x2772, 0x2773}, {0x2774, 0x2775}, {0x27C3, 0x27C4}, {0x27C5, 0x27C6}, {0x27C8, 0x27C9}, {0x27CB, 0x27CD}, {0x27D5, 0x27D6}, {0x27DD, 0x27DE},
        {0x27E2, 0x27E3}, {0x27E4, 0x27E5}, {0x27E8, 0x27E9}, {0x27EA, 0x27EB}, {0x27EC, 0x27ED}, {0x27EE, 0x27EF}, {0x2983, 0x2984}, {0x2985, 0x2986}, {0x2987, 0x2988},
        {0x2989, 0x298A}, {0x298B, 0x2990}, {0x298C, 0x298F}, {0x298D, 0x2990}, {0x2991, 0x2992}, {0x2993, 0x2994}, {0x2995, 0x2996}, {0x2997, 0x2998}, {0x29C0, 0x29C1},
        {0x29C4, 0x29C5}, {0x29CF, 0x29D0}, {0x29D1, 0x29D2}, {0x29D4, 0x29D5}, {0x29D8, 0x29D9}, {0x29DA, 0x29DB}, {0x29E8, 0x29E9}, {0x29F5, 0x2215}, {0x29F8, 0x29F9},
        {0x29FC, 0x29FD}, {0x2A2B, 0x2A2C}, {0x2A2D, 0x2A2E}, {0x2A34, 0x2A35}, {0x2A3C, 0x2A3D}, {0x2A64, 0x2A65}, {0x2A79, 0x2A7A}, {0x2A7B, 0x2A7C}, {0x2A7D, 0x2A7E},
        {0x2A7F, 0x2A80}, {0x2A81, 0x2A82}, {0x2A83, 0x2A84}, {0x2A85, 0x2A86}, {0x2A87, 0x2A88}, {0x2A89, 0x2A8A}, {0x2A8B, 0x2A8C}, {0x2A8D, 0x2A8E}, {0x2A8F, 0x2A90},
        {0x2A91, 0x2A92}, {0x2A93, 0x2A94}, {0x2A95, 0x2A96}, {0x2A97, 0x2A98}, {0x2A99, 0x2A9A}, {0x2A9B, 0x2A9C}, {0x2A9D, 0x2A9E}, {0x2A9F, 0x2AA0}, {0x2AA1, 0x2AA2},
        {0x2AA3, 0x2AA4}, {0x2AA6, 0x2AA7}, {0x2AA8, 0x2AA9}, {0x2AAA, 0x2AAB}, {0x2AAC, 0x2AAD}, {0x2AAF, 0x2AB0}, {0x2AB1, 0x2AB2}, {0x2AB3, 0x2AB4}, {0x2AB5, 0x2AB6},
        {0x2AB7, 0x2AB8}, {0x2AB9, 0x2ABA}, {0x2ABB, 0x2ABC}, {0x2ABD, 0x2ABE}, {0x2ABF, 0x2AC0}, {0x2AC1, 0x2AC2}, {0x2AC3, 0x2AC4}, {0x2AC5, 0x2AC6}, {0x2AC7, 0x2AC8},
        {0x2AC9, 0x2ACA}, {0x2ACB, 0x2ACC}, {0x2ACD, 0x2ACE}, {0x2ACF, 0x2AD0}, {0x2AD1, 0x2AD2}, {0x2AD3, 0x2AD4}, {0x2AD5, 0x2AD6}, {0x2AEC, 0x2AED}, {0x2AF7, 0x2AF8},
        {0x2AF9, 0x2AFA}, {0x2E02, 0x2E03}, {0x2E04, 0x2E05}, {0x2E09, 0x2E0A}, {0x2E0C, 0x2E0D}, {0x2E1C, 0x2E1D}, {0x2E20, 0x2E21}, {0x2E22, 0x2E23}, {0x2E24, 0x2E25},
        {0x2E26, 0x2E27}, {0x2E28, 0x2E29}, {0x3008, 0x3009}, {0x300A, 0x300B}, {0x300C, 0x300D}, {0x300E, 0x300F}, {0x3010, 0x3011}, {0x3014, 0x3015}, {0x3016, 0x3017},
        {0x3018, 0x3019}, {0x301A, 0x301B}, {0xFE59, 0xFE5A}, {0xFE5B, 0xFE5C}, {0xFE5D, 0xFE5E}, {0xFE64, 0xFE65}, {0xFF08, 0xFF09}, {0xFF1C, 0xFF1E}, {0xFF3B, 0xFF3D},
        {0xFF5B, 0xFF5D}, {0xFF5F, 0xFF60}, {0xFF62, 0xFF63},
    };

    BidiClass bidiClassOf(u32 codepoint) noexcept {
        if (inRanges(codepoint, bidiBnRanges)) {
            return BidiClass::BN;
        }
        if (inRanges(codepoint, bidiBRanges)) {
            return BidiClass::B;
        }
        if (inRanges(codepoint, bidiSRanges)) {
            return BidiClass::S;
        }
        if (inRanges(codepoint, bidiWsRanges)) {
            return BidiClass::WS;
        }
        if (inRanges(codepoint, bidiAnRanges)) {
            return BidiClass::AN;
        }
        if (inRanges(codepoint, bidiEnRanges)) {
            return BidiClass::EN;
        }
        if (inRanges(codepoint, bidiEsRanges)) {
            return BidiClass::ES;
        }
        if (inRanges(codepoint, bidiCsRanges)) {
            return BidiClass::CS;
        }
        if (inRanges(codepoint, bidiEtRanges)) {
            return BidiClass::ET;
        }

        // The Arabic letter mark is strong AL, not a combining mark.
        if (codepoint == 0x061Cu) {
            return BidiClass::AL;
        }

        // Combining marks are NSM; ZWNJ/ZWJ are BN (handled above) even though
        // they extend an editing cluster.
        if (codepoint != 0x200Cu && codepoint != 0x200Du && inRanges(codepoint, clusterExtendRanges)) {
            return BidiClass::NSM;
        }

        const TextDirection strong = directionOf(codepoint);

        if (strong == TextDirection::Rtl) {
            // Hebrew is R; the other RTL scripts are Arabic-letter (AL), which
            // is what W2/W7 need to treat a number after Arabic as AN.
            if ((codepoint >= 0x0590u && codepoint <= 0x05FFu) || (codepoint >= 0xFB1Du && codepoint <= 0xFB4Fu)) {
                return BidiClass::R;
            }

            return BidiClass::AL;
        }

        if (strong == TextDirection::Ltr) {
            return BidiClass::L;
        }

        return BidiClass::ON;
    }

    // A rule byte packs the current BidiClass, the resolved level and the two
    // L1 facts the final pass needs (original class was whitespace/BN, or a
    // B/S separator). Levels are 0..3 because the explicit embedding controls
    // are not applied: base 0/1 plus the implicit +1/+2 of I1/I2.
    constexpr u8 bidiLevelMask = 0x03u;
    constexpr u8 bidiClassShift = 2u;
    constexpr u8 bidiClassMask = 0x3Cu;
    constexpr u8 bidiL1Space = 0x40u;
    constexpr u8 bidiL1Separator = 0x80u;

    template <typename State>
    State packBidiState(BidiClass cls, u8 level) noexcept {
        return static_cast<State>((static_cast<unsigned>(cls) << bidiClassShift) | (level & bidiLevelMask));
    }

    template <typename State>
    BidiClass bidiStateClass(State state) noexcept {
        return static_cast<BidiClass>((state & static_cast<State>(bidiClassMask)) >> bidiClassShift);
    }

    template <typename State>
    u8 bidiStateLevel(State state) noexcept {
        return static_cast<u8>(state & static_cast<State>(bidiLevelMask));
    }

    template <typename State>
    void setBidiStateClass(State& state, BidiClass cls) noexcept {
        state = static_cast<State>((state & static_cast<State>(~static_cast<unsigned>(bidiClassMask))) | (static_cast<unsigned>(cls) << bidiClassShift));
    }

    template <typename State>
    void setBidiStateLevel(State& state, u8 level) noexcept {
        state = static_cast<State>((state & static_cast<State>(~static_cast<unsigned>(bidiLevelMask))) | (level & bidiLevelMask));
    }

    bool isBidiL1Space(BidiClass cls) noexcept {
        return cls == BidiClass::WS || cls == BidiClass::BN;
    }

    bool isBidiSeparator(BidiClass cls) noexcept {
        return cls == BidiClass::B || cls == BidiClass::S;
    }

    // The resolved direction of a strong or numeric class for N1/N2: L is 0, R
    // (and EN/AN, which "act as R" when they influence adjacent neutrals) is 1,
    // anything neutral is 2.
    u8 bidiN1Direction(BidiClass cls) noexcept {
        if (cls == BidiClass::L) {
            return 0;
        }
        if (cls == BidiClass::R || cls == BidiClass::EN || cls == BidiClass::AN) {
            return 1;
        }

        return 2;
    }

    bool isBidiNeutral(BidiClass cls) noexcept {
        return bidiN1Direction(cls) == 2;
    }

    // W1-W7, N1/N2, I1/I2 and L1 over one byte per character. `stateAt(i)`
    // returns the packed rule byte by reference, so the caller's level array
    // (or the Glyph::level fields) doubles as the rule scratch: no allocation.
    template <typename StateAt>
    void resolveBidiLine(size_t count, u8 baseLevel, StateAt stateAt) noexcept {
        if (count == 0) {
            return;
        }

        const bool baseRtl = (baseLevel & 1u) != 0;
        const BidiClass baseClass = baseRtl ? BidiClass::R : BidiClass::L;

        // W1: a nonspacing mark takes the type of the previous character.
        BidiClass previous = baseClass;

        for (size_t i = 0; i < count; ++i) {
            BidiClass cls = bidiStateClass(stateAt(i));

            if (cls == BidiClass::NSM) {
                setBidiStateClass(stateAt(i), previous);
            } else if (cls != BidiClass::BN) {
                previous = cls;
            }
        }

        // W2: EN after an Arabic letter becomes AN.
        BidiClass lastStrong = baseClass;

        for (size_t i = 0; i < count; ++i) {
            BidiClass cls = bidiStateClass(stateAt(i));

            if (cls == BidiClass::EN && lastStrong == BidiClass::AL) {
                setBidiStateClass(stateAt(i), BidiClass::AN);
                cls = BidiClass::AN;
            }
            if (cls == BidiClass::L || cls == BidiClass::R || cls == BidiClass::AL) {
                lastStrong = cls;
            }
        }

        // W3: AL is R.
        for (size_t i = 0; i < count; ++i) {
            if (bidiStateClass(stateAt(i)) == BidiClass::AL) {
                setBidiStateClass(stateAt(i), BidiClass::R);
            }
        }

        // W4: a single separator between two numbers takes the number type.
        for (size_t i = 1; i + 1 < count; ++i) {
            const BidiClass cls = bidiStateClass(stateAt(i));

            if (cls != BidiClass::ES && cls != BidiClass::CS) {
                continue;
            }

            const BidiClass before = bidiStateClass(stateAt(i - 1));
            const BidiClass after = bidiStateClass(stateAt(i + 1));

            if (before != after) {
                continue;
            }

            if (cls == BidiClass::ES && before == BidiClass::EN) {
                setBidiStateClass(stateAt(i), BidiClass::EN);
            } else if (cls == BidiClass::CS && (before == BidiClass::EN || before == BidiClass::AN)) {
                setBidiStateClass(stateAt(i), before);
            }
        }

        // W5: a run of terminators next to a European number becomes EN.
        for (size_t i = 0; i < count;) {
            if (bidiStateClass(stateAt(i)) != BidiClass::ET) {
                ++i;
                continue;
            }

            size_t end = i;

            while (end < count && bidiStateClass(stateAt(end)) == BidiClass::ET) {
                ++end;
            }

            const bool afterNumber = i > 0 && bidiStateClass(stateAt(i - 1)) == BidiClass::EN;
            const bool beforeNumber = end < count && bidiStateClass(stateAt(end)) == BidiClass::EN;

            if (afterNumber || beforeNumber) {
                for (size_t k = i; k < end; ++k) {
                    setBidiStateClass(stateAt(k), BidiClass::EN);
                }
            }

            i = end;
        }

        // W6: the separators and terminators W4/W5 left over are neutral.
        for (size_t i = 0; i < count; ++i) {
            const BidiClass cls = bidiStateClass(stateAt(i));

            if (cls == BidiClass::ES || cls == BidiClass::ET || cls == BidiClass::CS) {
                setBidiStateClass(stateAt(i), BidiClass::ON);
            }
        }

        // W7: EN after an L becomes L.
        lastStrong = baseClass;

        for (size_t i = 0; i < count; ++i) {
            BidiClass cls = bidiStateClass(stateAt(i));

            if (cls == BidiClass::EN && lastStrong == BidiClass::L) {
                setBidiStateClass(stateAt(i), BidiClass::L);
                cls = BidiClass::L;
            }
            if (cls == BidiClass::L || cls == BidiClass::R) {
                lastStrong = cls;
            }
        }

        // N1/N2: a run of neutrals takes the direction shared by its two sides,
        // or the paragraph direction when they differ (EN/AN count as R).
        const u8 baseDirection = baseRtl ? 1u : 0u;
        u8 lastDirection = baseDirection;
        size_t index = 0;

        while (index < count) {
            const BidiClass cls = bidiStateClass(stateAt(index));

            if (!isBidiNeutral(cls)) {
                lastDirection = bidiN1Direction(cls);
                ++index;
                continue;
            }

            size_t end = index;

            while (end < count && isBidiNeutral(bidiStateClass(stateAt(end)))) {
                ++end;
            }

            const u8 rightDirection = end < count ? bidiN1Direction(bidiStateClass(stateAt(end))) : baseDirection;
            const u8 resolved = lastDirection == rightDirection ? rightDirection : baseDirection;
            const BidiClass resolvedClass = resolved == 0 ? BidiClass::L : BidiClass::R;

            for (size_t k = index; k < end; ++k) {
                setBidiStateClass(stateAt(k), resolvedClass);
            }

            lastDirection = resolved;
            index = end;
        }

        // I1/I2: implicit levels. There are no explicit embeddings, so every
        // character starts at the base level.
        for (size_t i = 0; i < count; ++i) {
            const BidiClass cls = bidiStateClass(stateAt(i));
            u8 level = baseLevel;

            if (!baseRtl) {
                if (cls == BidiClass::R) {
                    level = static_cast<u8>(baseLevel + 1u);
                } else if (cls == BidiClass::EN || cls == BidiClass::AN) {
                    level = static_cast<u8>(baseLevel + 2u);
                }
            } else if (cls == BidiClass::L || cls == BidiClass::EN || cls == BidiClass::AN) {
                level = static_cast<u8>(baseLevel + 1u);
            }

            setBidiStateLevel(stateAt(i), level);
        }

        // L1: separators, and the whitespace before them or at the end of the
        // line, return to the paragraph level.
        size_t spaceRunStart = 0;
        bool inSpaceRun = false;

        for (size_t i = 0; i < count; ++i) {
            const u8 state = stateAt(i);

            if ((state & bidiL1Separator) != 0) {
                const size_t from = inSpaceRun ? spaceRunStart : i;

                for (size_t k = from; k <= i; ++k) {
                    setBidiStateLevel(stateAt(k), baseLevel);
                }

                inSpaceRun = false;
                spaceRunStart = i + 1;
            } else if ((state & bidiL1Space) != 0) {
                if (!inSpaceRun) {
                    inSpaceRun = true;
                    spaceRunStart = i;
                }
            } else {
                inSpaceRun = false;
                spaceRunStart = i + 1;
            }
        }

        if (inSpaceRun) {
            for (size_t k = spaceRunStart; k < count; ++k) {
                setBidiStateLevel(stateAt(k), baseLevel);
            }
        }
    }

    // L2 reversal shared by the level array, the run list and the glyph array:
    // reorders `units` from the highest level down to the lowest odd level.
    template <typename Unit, typename LevelAt>
    void reverseBidiRuns(Unit* units, size_t count, LevelAt levelAt) noexcept {
        u8 maxLevel = 0;
        u8 lowestOdd = 0xFFu;

        for (size_t i = 0; i < count; ++i) {
            const u8 level = levelAt(i);

            if (level > maxLevel) {
                maxLevel = level;
            }
            if ((level & 1u) != 0 && level < lowestOdd) {
                lowestOdd = level;
            }
        }

        if (lowestOdd == 0xFFu) {
            return;
        }

        for (int level = static_cast<int>(maxLevel); level >= static_cast<int>(lowestOdd); --level) {
            size_t i = 0;

            while (i < count) {
                if (levelAt(i) < level) {
                    ++i;
                    continue;
                }

                size_t end = i;

                while (end < count && levelAt(end) >= level) {
                    ++end;
                }

                for (size_t left = i, right = end - 1; left < right; ++left, --right) {
                    Unit tmp = units[left];
                    units[left] = units[right];
                    units[right] = tmp;
                }

                i = end;
            }
        }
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

f32 cx::textAlignOffset(TextAlign align, TextDirection direction, f32 boxWidth, f32 runWidth) noexcept {
    const bool rtl = direction == TextDirection::Rtl;
    const f32 trailing = boxWidth - runWidth;

    switch (align) {
        case TextAlign::Center:
            return trailing * 0.5f;
        case TextAlign::End:
            return rtl ? 0.0f : trailing;
        case TextAlign::Start:
        default:
            return rtl ? trailing : 0.0f;
    }
}

BidiClass cx::bidiClass(u32 codepoint) noexcept {
    return bidiClassOf(codepoint);
}

u8 cx::bidiParagraphLevel(stl::StringView text) noexcept {
    return textDirection(text) == TextDirection::Rtl ? 1u : 0u;
}

size_t cx::bidiLevels(stl::StringView text, u8 baseLevel, u8* levels, size_t capacity) noexcept {
    if (levels == nullptr) {
        return 0;
    }

    baseLevel &= 1u;

    // One pass to count, one to pack the initial classes and levels. The level
    // array is the rule scratch, so every later pass is over `u8` bytes only.
    size_t count = 0;
    size_t offset = 0;

    while (offset < text.length()) {
        u32 codepoint = 0;

        offset += decodeUtf8(text.data() + offset, text.length() - offset, codepoint);
        ++count;
    }

    if (capacity < count) {
        return 0;
    }

    offset = 0;

    for (size_t i = 0; i < count; ++i) {
        u32 codepoint = 0;

        offset += decodeUtf8(text.data() + offset, text.length() - offset, codepoint);

        const BidiClass cls = bidiClassOf(codepoint);
        u8 state = packBidiState<u8>(cls, baseLevel);

        if (isBidiL1Space(cls)) {
            state |= bidiL1Space;
        }
        if (isBidiSeparator(cls)) {
            state |= bidiL1Separator;
        }

        levels[i] = state;
    }

    resolveBidiLine(count, baseLevel, [levels](size_t index) -> u8& {
        return levels[index];
    });

    for (size_t i = 0; i < count; ++i) {
        levels[i] = bidiStateLevel(levels[i]);
    }

    return count;
}

size_t cx::lineVisualOrder(const u8* levels, size_t count, u32* order, size_t capacity) noexcept {
    if (levels == nullptr || order == nullptr || capacity < count) {
        return 0;
    }

    for (size_t i = 0; i < count; ++i) {
        order[i] = static_cast<u32>(i);
    }

    reverseBidiRuns(order, count, [levels, order](size_t index) -> u8 {
        return levels[order[index]];
    });

    return count;
}

size_t cx::reorderLine(BidiRun* runs, size_t count) noexcept {
    if (runs == nullptr || count == 0) {
        return 0;
    }

    reverseBidiRuns(runs, count, [runs](size_t index) -> u8 {
        return runs[index].level;
    });

    return count;
}

u32 cx::mirroredCodepoint(u32 codepoint) noexcept {
    for (const MirrorPair& pair : mirrorPairs) {
        if (pair.first == codepoint) {
            return pair.second;
        }
        if (pair.second == codepoint) {
            return pair.first;
        }
    }

    return codepoint;
}

void cx::bidiGlyphs(Glyph* glyphs, size_t count, u8 baseLevel) noexcept {
    if (glyphs == nullptr || count == 0) {
        return;
    }

    baseLevel &= 1u;

    for (size_t i = 0; i < count; ++i) {
        const BidiClass cls = bidiClassOf(glyphs[i].codepoint);
        u32 state = packBidiState<u32>(cls, baseLevel);

        if (isBidiL1Space(cls)) {
            state |= bidiL1Space;
        }
        if (isBidiSeparator(cls)) {
            state |= bidiL1Separator;
        }

        glyphs[i].level = state;
    }

    resolveBidiLine(count, baseLevel, [glyphs](size_t index) -> u32& {
        return glyphs[index].level;
    });

    for (size_t i = 0; i < count; ++i) {
        glyphs[i].level = bidiStateLevel(glyphs[i].level);
    }

    // L2 on the glyphs. Reversing whole clusters and then restoring the logical
    // order inside each cluster keeps a base and its marks together, which is
    // what UAX#9 L3 asks for and what the caret geometry relies on.
    reverseBidiRuns(glyphs, count, [glyphs](size_t index) -> u8 {
        return bidiStateLevel(glyphs[index].level);
    });

    for (size_t i = 0; i < count;) {
        size_t end = i + 1;

        while (end < count && glyphs[end].cluster == glyphs[i].cluster) {
            ++end;
        }

        // Insertion sort by byteOffset: at most a base plus a few marks.
        for (size_t k = i + 1; k < end; ++k) {
            Glyph glyph = glyphs[k];
            size_t position = k;

            while (position > i && glyphs[position - 1].byteOffset > glyph.byteOffset) {
                glyphs[position] = glyphs[position - 1];
                --position;
            }

            glyphs[position] = glyph;
        }

        i = end;
    }

    f32 pen = 0.0f;

    for (size_t i = 0; i < count; ++i) {
        glyphs[i].x = pen;
        pen += glyphs[i].advance;

        if ((glyphs[i].level & 1u) != 0) {
            const u32 mirrored = mirroredCodepoint(glyphs[i].codepoint);

            if (mirrored != glyphs[i].codepoint) {
                glyphs[i].codepoint = mirrored;
            }
        }
    }
}

size_t cx::utf8Decode(stl::StringView text, size_t offset, u32& codepoint) noexcept {
        if (offset >= text.length()) {
            codepoint = 0;
            return 0;
        }

        return decodeUtf8(text.data() + offset, text.length() - offset, codepoint);
    }

    u32 cx::nextClusterBoundary(stl::StringView text, u32 offset) noexcept {
    const u32 length = static_cast<u32>(text.length());

    if (offset >= length) {
        return length;
    }

    u32 position = offset;
    u32 codepoint = 0;

    position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

    // UAX#29 needs two pieces of state beyond "is an extending mark": a ZWJ
    // joins the code point after it (GB11, emoji ZWJ sequences), and regional
    // indicators pair up (GB12/13, flag emoji). Without them a family or a flag
    // splits into separate clusters, and neither a shaper nor the font chain can
    // ever see the sequence whole.
    bool joinNext = codepoint == 0x200Du;
    bool oddRegionalIndicators = isRegionalIndicator(codepoint);

    while (position < length) {
        const u32 before = position;

        position += static_cast<u32>(decodeUtf8(text.data() + position, text.length() - position, codepoint));

        if (extendsCluster(codepoint)) {
            if (codepoint == 0x200Du) {
                joinNext = true;
            }

            continue;
        }

        if (joinNext) {
            // GB11: Extend* ZWJ x Extend* (a pictographic base that follows the
            // joiner belongs to the same cluster).
            joinNext = false;
            continue;
        }

        if (isRegionalIndicator(codepoint) && oddRegionalIndicators) {
            oddRegionalIndicators = false;
            continue;
        }

        // `position` starts a new cluster: the boundary is its first byte.
        return before;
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

bool TextBackend::covers(u32) const noexcept {
        return true;
    }

    bool TextBackend::hasColor() const noexcept {
        return false;
    }

    bool TextBackend::rasterizeColor(const ShapedText&, Point, Color, u8*, i32, i32, i32) const noexcept {
        return false;
    }

    bool TextBackend::rasterizeSubpixel(const ShapedText&, Point, u8*, i32, i32, i32) const noexcept {
        return false;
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
    u32 clusterStart = 0;
    bool clusterOpen = false;

    while (offset < length) {
        u32 codepoint = 0;
        const size_t bytes = decodeUtf8(text.data() + offset, length - offset, codepoint);

        // A base plus its combining marks and joiners is one editing cluster, so
        // every glyph of it carries the cluster's first byte. The bidi reorder
        // keeps those glyphs together and bidiGlyphs restores their logical
        // order inside the cluster.
        if (!clusterOpen || !extendsCluster(codepoint)) {
            clusterStart = static_cast<u32>(offset);
            clusterOpen = true;
        }

        if (glyphs != nullptr && index < capacity) {
            // No shaper here: one box per code point, and the id stays unset so
            // rasterize() keeps drawing the box from the code point.
            glyphs[index] = Glyph{
                codepoint,
                static_cast<u32>(offset),
                clusterStart,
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

    // The stub has no shaper, so mol/text itself runs UAX#9 P2/P3 + W/N/I/L and
    // L4 over the logical run: after this the glyphs are in visual order, carry
    // their levels and have odd-level punctuation mirrored. A truncated buffer
    // is reordered as far as it was filled; its width still covers the whole
    // text.
    if (shaped.count > 0) {
        bidiGlyphs(glyphs, shaped.count, bidiParagraphLevel(text));
    }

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
