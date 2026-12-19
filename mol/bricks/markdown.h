#pragma once

// Markdown + TeX documents and the widget that renders them.
//
// `markdown::parse` turns a Markdown string into flat arrays of blocks, inline
// spans and inline/display math boxes; `markdown::layout` turns the document
// into positioned text/rect/round primitives for a given column width, using
// only the installed cx::Theme colors and the text backend. `MarkdownView` is
// the View wrapper: Text is owned by the document after parse, measure/arrange
// memoize layout by width, and paint translates the primitives by bounds() so
// it scrolls correctly inside a Scroll ancestor.
//
// Supported Markdown: ATX headings, bold/italic, inline code, fenced code
// cards (with language-aware syntax highlighting and a generic fallback),
// GFM pipe tables, bullet/ordered (nested) lists, blockquotes, horizontal
// rules, links (styled and underlined; not clickable) and inline `$...$` /
// `\(...\)` or display `$$...$$` / `\[...\]` TeX through mol/text/tex.h.
// Unsupported TeX sources are kept as visible source text.

#include <mol/bricks/theme.h>
#include <mol/prop/prop.h>
#include <mol/text/selection.h>
#include <mol/text/tex.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
namespace markdown {
    using cx::f32;

    enum class SpanKind : u8 { Text, Code, Math };

    struct Span {
      stl::StringView text{}; // visible text; for Math the raw source with delimiters
      stl::StringView tex{};  // Math: the formula between the delimiters
      stl::StringView url{};  // link target
      SpanKind kind = SpanKind::Text;
      bool bold = false;
      bool italic = false;
      bool link = false;
      u32 math = 0xFFFFFFFFu; // TexBox index
    };

    enum class BlockKind : u8 {
      Paragraph,
      Heading,
      Code,
      List,
      Quote,
      DisplayMath,
      Rule,
      Table,
    };

    struct ListItem {
      u32 spanFirst = 0;
      u32 spanCount = 0;
      u32 level = 0;
      u32 number = 0; // 0 = bullet
      stl::StringView marker{}; // ordered marker ("12.") into the source
    };

    // GFM table alignment. Cells store their own alignment so a renderer does
    // not have to consult the separator row again.
    enum class TableAlign : u8 { Left, Center, Right };

    struct TableCell {
      u32 spanFirst = 0;
      u32 spanCount = 0;
      TableAlign align = TableAlign::Left;
    };

    struct TableRow {
      u32 cellFirst = 0;
      u32 cellCount = 0;
    };

    struct Block {
      BlockKind kind = BlockKind::Paragraph;
      u8 level = 0; // heading 1..6
      u32 spanFirst = 0;
      u32 spanCount = 0;
      u32 itemFirst = 0;
      u32 itemCount = 0;
      u32 math = 0xFFFFFFFFu; // DisplayMath TexBox index
      u32 rowFirst = 0;       // Table rows into Document::tableRows
      u32 rowCount = 0;
      u32 columnCount = 0;
      stl::StringView language{}; // Code fence info token (source-owned)
    };

    struct TexBox {
      f32 width = 0.0f;
      f32 ascent = 0.0f;
      f32 descent = 0.0f;
      u32 first = 0;
      u32 count = 0;
      // The display-math source, delimiters included; the selectable run for a
      // formula copies this when selected.
      stl::StringView source{};
    };

    struct Document {
      stl::Buffer source{};
      stl::Vector<Block> blocks{};
      stl::Vector<Span> spans{};
      stl::Vector<ListItem> items{};
      stl::Vector<TableRow> tableRows{};
      stl::Vector<TableCell> tableCells{};
      cx::TextBackend* backend = nullptr;
      stl::Vector<tex::Prim> texPrims{};
      stl::Vector<TexBox> texBoxes{};

      void clear() noexcept;
      Span const *span(u32 index) const noexcept;
    };

    // Parses `markdown` into `out`; the document's source buffer owns the text all
    // spans point into.
    void parse(stl::StringView markdown, Document &out,
               cx::TextBackend* backend = nullptr) noexcept;

    struct Prim {
      enum class Kind : u8 { Text, Rect, Round };

      Kind kind = Kind::Text;
      f32 x = 0.0f;
      f32 y = 0.0f;
      f32 w = 0.0f;
      f32 h = 0.0f;
      f32 radius = 0.0f;
      cx::TextStyle style{};
      cx::Color color{};
      stl::StringView text{};
    };

    struct Colors {
      cx::Color text{};
      cx::Color muted{};
      cx::Color link{};
      cx::Color codeBackground{};
      cx::Color codeText{};
      cx::Color codeKeyword = cx::rgb(198, 120, 221);
      cx::Color codeType = cx::rgb(229, 192, 123);
      cx::Color codeFunction = cx::rgb(97, 175, 239);
      cx::Color codeString = cx::rgb(152, 195, 121);
      cx::Color codeNumber = cx::rgb(209, 154, 102);
      cx::Color codeComment = cx::rgb(120, 126, 136);
      cx::Color codeOperator = cx::rgb(180, 180, 180);
      cx::Color codePunctuation = cx::rgb(170, 170, 170);
      cx::Color rule{};
      cx::Color heading{};
      cx::Color quoteBar{};
      cx::Color quoteText{};
      cx::Color inlineCodeBackground{};
      cx::Color inlineCodeText{};
      cx::Color tableHeader = cx::rgba(255, 255, 255, 12);
      cx::Color tableBorder = cx::rgba(255, 255, 255, 24);
    };

    struct Layout {
      f32 height = 0.0f;
      stl::Vector<Prim> prims{};
      // Selectable runs over the visible (rendered) text; TeX is one atomic
      // run whose text is the raw source with delimiters.
      stl::Vector<SelectionRun> selectRuns{};
    };

    // Lays the document out in a column `width` pixels wide starting at (0, 0).
    // Text prims use baseline origins like cx::DrawList; rect/round prims use
    // top-left corners.
    void layout(Document const &doc, f32 width, Colors const &colors,
                Layout &out, cx::TextBackend* backend = nullptr) noexcept;
} // namespace markdown

// Markdown text laid out and painted as a brick: headings, styled inline spans,
// code cards, lists, quotes, links and TeX math. The Text property is parsed
// immediately into the view's own document buffer, so the source only needs to
// stay alive for the setText() call; paint/measure read the document, not the
// caller's string.
class MarkdownView: public View {
public:
    MarkdownView() noexcept;
    ~MarkdownView() override;

    MarkdownView(const MarkdownView&) = delete;
    MarkdownView& operator=(const MarkdownView&) = delete;

    void setText(stl::StringView value);
    stl::StringView Text() const noexcept;

    char const* viewKind() const noexcept override;
    void dumpProps(stl::Buffer& out) const override;
    void a11yName(stl::Buffer& out) const override;

    void paint(DrawList& out) const override;

    // ---- read-only text selection ------------------------------------------
    //
    // Offsets address the flattened visible text: rendered words/spaces, line
    // breaks, and TeX formulas as their raw source (`$...$` / `$$...$$`).
    u32 selectableLength() const;
    u32 textOffsetAt(Point windowPoint) const;
    void wordRangeAt(Point windowPoint, u32& start, u32& end) const;
    void paragraphRangeAt(Point windowPoint, u32& start, u32& end) const;
    bool hasSelection() const noexcept;
    u32 selectionStart() const noexcept;
    u32 selectionEnd() const noexcept;
    void setSelection(u32 start, u32 end);
    void clearSelection();
    void appendSelectedText(stl::Buffer& out) const;

protected:
    Size measureContent(Constraints constraints) const override;
    void arrangeContent(Rect content) override;

private:
    void propChanged();
    void ensureLayout(f32 width) const;
    f32 arrangedWidth() const;

    stl::Buffer text_{};
    mutable markdown::Document doc_{};
    mutable markdown::Layout layout_{};
    mutable f32 laidWidth_ = -1.0f;
    mutable bool dirty_ = true;
    mutable u32 selectionStart_ = 0;
    mutable u32 selectionEnd_ = 0;
    mutable bool hasSelection_ = false;
};
} // namespace cx
