#include <mol/text/chain.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;
using namespace cx;

namespace {
// A face that owns one code-point range: enough to exercise coverage splits,
// per-face dispatch and color runs without a font file.
struct RangeBackend final: public TextBackend {
  u32 first = 0;
  u32 last = 0x10FFFF;
  bool color = false;
  f32 advance = 10.0f;
  Color ink = rgb(0, 0, 0);

  bool match(stl::StringView) const noexcept override { return true; }

  bool covers(u32 codepoint) const noexcept override {
    return codepoint >= first && codepoint <= last;
  }

  bool hasColor() const noexcept override { return color; }

  ShapedText shape(stl::StringView text, TextStyle, Glyph *glyphs,
                   size_t capacity) const noexcept override {
    ShapedText shaped{glyphs, 0, 0.0f, 10.0f, 4.0f, 0, false, 0};

    f32 pen = 0.0f;
    size_t offset = 0;
    size_t total = 0;
    size_t stored = 0;

    while (offset < text.length()) {
      u32 codepoint = 0;
      const size_t bytes = utf8Decode(text, offset, codepoint);

      if (bytes == 0) {
        break;
      }

      if (glyphs != nullptr && stored < capacity) {
        glyphs[stored] = Glyph{codepoint, static_cast<u32>(offset),
                               static_cast<u32>(offset), pen, advance};
        ++stored;
      }

      pen += advance;
      offset += bytes;
      ++total;
    }

    shaped.width = pen;
    shaped.count = stored;
    shaped.clusters = total;
    shaped.truncated = stored < total;

    if (color) {
      shaped.colorGlyphs = total;
    }

    return shaped;
  }

  // A 3x3 block per glyph, so a test can see which face painted where.
  bool rasterize(const ShapedText &shaped, Point origin, u8 *mask, i32 width,
                 i32 height, i32 stride) const noexcept override {
    if (mask == nullptr || width <= 0 || height <= 0 || stride < width) {
      return false;
    }

    for (i32 y = 0; y < height; ++y) {
      for (i32 x = 0; x < width; ++x) {
        mask[y * stride + x] = 0;
      }
    }

    for (size_t i = 0; i < shaped.count; ++i) {
      const i32 left = static_cast<i32>(origin.x + shaped.glyphs[i].x);

      for (i32 y = 0; y < 3; ++y) {
        for (i32 x = 0; x < 3; ++x) {
          const i32 px = left + x;
          const i32 py = static_cast<i32>(origin.y) + y;

          if (px >= 0 && px < width && py >= 0 && py < height) {
            mask[py * stride + px] = 255;
          }
        }
      }
    }

    return true;
  }

  bool rasterizeColor(const ShapedText &shaped, Point origin, Color textColor,
                      u8 *rgba, i32 width, i32 height,
                      i32 stride) const noexcept override {
    if (rgba == nullptr || width <= 0 || height <= 0 || stride < width * 4) {
      return false;
    }

    for (i32 y = 0; y < height; ++y) {
      for (i32 x = 0; x < width * 4; ++x) {
        rgba[y * stride + x] = 0;
      }
    }

    const Color use = color ? ink : textColor;

    for (size_t i = 0; i < shaped.count; ++i) {
      const i32 left = static_cast<i32>(origin.x + shaped.glyphs[i].x);

      for (i32 y = 0; y < 3; ++y) {
        for (i32 x = 0; x < 3; ++x) {
          const i32 px = left + x;
          const i32 py = static_cast<i32>(origin.y) + y;

          if (px < 0 || px >= width || py < 0 || py >= height) {
            continue;
          }

          u8 *pixel = rgba + py * stride + px * 4;

          pixel[0] = use.r;
          pixel[1] = use.g;
          pixel[2] = use.b;
          pixel[3] = 255;
        }
      }
    }

    return true;
  }

  TextMetrics metrics(TextStyle) const noexcept override {
    return TextMetrics{advance, 10.0f, 4.0f, 14.0f};
  }
};

constexpr f32 kAscent = 10.0f;
constexpr f32 kDescent = 4.0f;
} // namespace

STD_TEST_SUITE(TextChain) {
  STD_TEST(SingleFaceIsAPassThrough) {
    RangeBackend latin;
    FontChain chain;

    STD_INSIST(chain.add(&latin));
    STD_INSIST(chain.size() == 1);

    Glyph glyphs[8];
    const ShapedText shaped =
        chain.shape(StringView(u8"AB"), TextStyle{16.0f}, glyphs, 8);

    STD_INSIST(shaped.count == 2);
    STD_INSIST(shaped.width == 20.0f);
    STD_INSIST(shaped.ascent == kAscent);
    STD_INSIST(shaped.descent == kDescent);
    STD_INSIST(shaped.glyphs[1].x == 10.0f);
    STD_INSIST(shaped.colorGlyphs == 0);
  }

  STD_TEST(SplitsClustersByCoverage) {
    RangeBackend latin;

    latin.first = u8'A';
    latin.last = u8'Z';

    RangeBackend emoji;

    emoji.first = 0x1F600u;
    emoji.last = 0x1F64Fu;
    emoji.color = true;
    emoji.ink = rgb(255, 200, 0);
    emoji.advance = 16.0f;

    FontChain chain;

    chain.add(&latin);
    chain.add(&emoji);

    Glyph glyphs[8];
    const ShapedText shaped =
        chain.shape(StringView(u8"AB\xF0\x9F\x98\x80"), TextStyle{16.0f},
                    glyphs, 8);

    STD_INSIST(shaped.count == 3);
    STD_INSIST(shaped.clusters == 3);
    // A and B from the Latin face, the emoji from its own face.
    STD_INSIST(shaped.width == 10.0f + 10.0f + 16.0f);
    STD_INSIST(shaped.glyphs[0].byteOffset == 0);
    STD_INSIST(shaped.glyphs[1].byteOffset == 1);
    STD_INSIST(shaped.glyphs[2].byteOffset == 2);
    STD_INSIST(shaped.glyphs[2].x == 20.0f);
    STD_INSIST(shaped.colorGlyphs == 1);
    STD_INSIST(shaped.ascent == kAscent);
  }

  STD_TEST(RasterizeMergesFaceGroups) {
    RangeBackend latin;

    latin.first = u8'a';
    latin.last = u8'z';

    RangeBackend emoji;

    emoji.first = 0x1F600u;
    emoji.last = 0x1F64Fu;
    emoji.color = true;
    emoji.advance = 16.0f;

    FontChain chain;

    chain.add(&latin);
    chain.add(&emoji);

    Glyph glyphs[8];
    ShapedText shaped =
        chain.shape(StringView(u8"a\xF0\x9F\x98\x80"), TextStyle{16.0f}, glyphs,
                    8);

    STD_INSIST(shaped.count == 2);

    u8 mask[64 * 16] = {};

    STD_INSIST(chain.rasterize(shaped, Point{0.0f, 0.0f}, mask, 26, 14, 26));
    // Ink at the first glyph and at the emoji's pen position (the letter
    // advanced 10 px, so the emoji starts in column 10).
    STD_INSIST(mask[0] == 255);
    STD_INSIST(mask[10] == 255);
  }

  STD_TEST(RasterizeColorTintsMonoAndKeepsColor) {
    RangeBackend latin;

    latin.first = u8'a';
    latin.last = u8'z';

    RangeBackend emoji;

    emoji.first = 0x1F600u;
    emoji.last = 0x1F64Fu;
    emoji.color = true;
    emoji.ink = rgb(200, 40, 10);
    emoji.advance = 16.0f;

    FontChain chain;

    chain.add(&latin);
    chain.add(&emoji);

    Glyph glyphs[8];
    ShapedText shaped =
        chain.shape(StringView(u8"a\xF0\x9F\x98\x80"), TextStyle{16.0f}, glyphs,
                    8);

    STD_INSIST(shaped.colorGlyphs == 1);

    u8 rgba[26 * 14 * 4] = {};
    const Color textColor = rgb(30, 60, 90);

    STD_INSIST(chain.rasterizeColor(shaped, Point{0.0f, 0.0f}, textColor, rgba,
                                    26, 14, 26 * 4));
    // The letter is tinted with the text color, the emoji keeps its own.
    STD_INSIST(rgba[0] == textColor.r);
    STD_INSIST(rgba[1] == textColor.g);
    STD_INSIST(rgba[2] == textColor.b);
    STD_INSIST(rgba[3] == 255);
    STD_INSIST(rgba[10 * 4 + 0] == emoji.ink.r);
    STD_INSIST(rgba[10 * 4 + 1] == emoji.ink.g);
    STD_INSIST(rgba[10 * 4 + 2] == emoji.ink.b);
    STD_INSIST(rgba[10 * 4 + 3] == 255);
  }

  STD_TEST(LineAdvanceSumsTheFaces) {
    RangeBackend latin;

    latin.first = u8'a';
    latin.last = u8'z';

    RangeBackend emoji;

    emoji.first = 0x1F600u;
    emoji.last = 0x1F64Fu;
    emoji.color = true;
    emoji.advance = 16.0f;

    FontChain chain;

    chain.add(&latin);
    chain.add(&emoji);

    const f32 width = chain.lineAdvance(StringView(u8"a\xF0\x9F\x98\x80"),
                                        TextStyle{16.0f});

    STD_INSIST(width == 26.0f);
  }

  STD_TEST(UncoveredCodePointUsesThePrimaryFace) {
    RangeBackend primary;

    primary.first = 0;
    primary.last = u8'z';

    RangeBackend emoji;

    emoji.first = 0x1F600u;
    emoji.last = 0x1F64Fu;

    FontChain chain;

    chain.add(&primary);
    chain.add(&emoji);

    // U+0416 (Ж) is claimed by neither face: the primary face draws its .notdef
    // instead of the chain dropping the cluster.
    const ShapedText shaped = chain.shape(StringView(u8"\xD0\x96"), TextStyle{16.0f});

    STD_INSIST(shaped.clusters == 1);
    STD_INSIST(shaped.width == 10.0f);
  }

  // Wrapping measures with lineAdvance but draws with shape; a backend that
  // composes a sequence into one glyph must not be measured as its parts, or the
  // line overflows its box at draw time.
  STD_TEST(LineAdvanceAgreesWithShapedWidth) {
    struct ComposingBackend final : TextBackend {
      bool match(stl::StringView) const noexcept override { return true; }
      bool hasColor() const noexcept override { return true; }

      bool covers(u32 codepoint) const noexcept override {
        return codepoint != 0x0020u;
      }

      ShapedText shape(stl::StringView text, TextStyle, Glyph *glyphs,
                       size_t capacity) const noexcept override {
        ShapedText shaped{glyphs, 0, 0.0f, 10.0f, 4.0f, 0, false, 0};

        if (text.length() == 0) {
          return shaped;
        }

        // Anything with a joiner or a regional indicator is one composed glyph.
        bool composed = false;
        size_t position = 0;

        while (position < text.length()) {
          u32 codepoint = 0;

          if (utf8Decode(text, position, codepoint) == 0) {
            break;
          }
          if (codepoint == 0x200Du ||
              (codepoint >= 0x1F1E6u && codepoint <= 0x1F1FFu)) {
            composed = true;
          }

          position += utf8Decode(text, position, codepoint);
        }
        const f32 advance = composed ? 20.0f : 10.0f;
        const size_t count = composed ? 1 : text.length();

        if (glyphs != nullptr && capacity != 0) {
          glyphs[0] = Glyph{0, 0, 0, 0.0f, advance};
          shaped.count = 1;
        }

        shaped.width = advance;
        shaped.clusters = count;
        shaped.colorGlyphs = count;

        return shaped;
      }

      bool rasterize(const ShapedText &, Point, u8 *, i32, i32,
                     i32) const noexcept override {
        return true;
      }

      bool rasterizeColor(const ShapedText &, Point, Color, u8 *, i32, i32,
                          i32) const noexcept override {
        return true;
      }

      TextMetrics metrics(TextStyle) const noexcept override {
        return TextMetrics{10.0f, 10.0f, 4.0f, 14.0f};
      }

      // What a single-face backend without a shaper reports: the sum of the
      // code points, which is exactly the number that must not reach the wrap
      // for a composed sequence.
      f32 lineAdvance(stl::StringView text, TextStyle) const noexcept override {
        return 10.0f * static_cast<f32>(text.length());
      }
    };

    ComposingBackend face;
    FontChain chain;

    chain.add(&face);

    Glyph glyphs[8];
    const stl::StringView family =
        StringView(u8"\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9");
    const ShapedText shaped = chain.shape(family, TextStyle{16.0f}, glyphs, 8);

    STD_INSIST(shaped.count == 1);
    STD_INSIST(shaped.width == 20.0f);
    STD_INSIST(chain.lineAdvance(family, TextStyle{16.0f}) == 20.0f);
  }

  STD_TEST(AddStopsAtTheFaceLimit) {
    RangeBackend faces[17];
    FontChain chain;

    for (size_t i = 0; i < 16; ++i) {
      STD_INSIST(chain.add(&faces[i]));
    }

    STD_INSIST(!chain.add(&faces[16]));
    STD_INSIST(chain.size() == 16);
  }

  STD_TEST(StylePreferredFaceWinsAndCoverageFallsBack) {
    RangeBackend regular;
    RangeBackend bold;
    RangeBackend symbol;

    // The UI faces cover only letters; the symbol face covers the arrow and
    // comes after them in registration order.
    regular.first = u8'a';
    regular.last = u8'z';
    bold.first = u8'a';
    bold.last = u8'z';
    bold.advance = 20.0f;
    symbol.first = 0x2190;
    symbol.last = 0x21FF;
    symbol.advance = 5.0f;

    FontChain chain;

    STD_INSIST(chain.add(&regular));
    STD_INSIST(chain.add(&bold, FontChain::FaceStyle{FontFamily::Default, true, false}));
    STD_INSIST(chain.add(&symbol));

    TextStyle strong{16.0f};

    strong.weight = 700.0f;

    Glyph glyphs[8];
    const ShapedText word = chain.shape(StringView(u8"ab"), strong, glyphs, 8);

    STD_INSIST(word.width == 40.0f);
    STD_INSIST(chain.metrics(strong).advance == 20.0f);

    const ShapedText mixed = chain.shape(StringView(u8"a\xE2\x86\x92"), strong, glyphs, 8);

    // a from the bold face (20), the arrow from the symbol fallback (5).
    STD_INSIST(mixed.width == 25.0f);
  }
}
