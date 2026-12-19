#include <mol/bricks/markdown.h>
#include <mol/bricks/markdown_syntax.h>

#include <mol/paint/draw_list.h>

#include <std/str/view.h>

namespace cx {
namespace markdown {

namespace {
constexpr u32 none = 0xFFFFFFFFu;

bool isSpaceByte(u8 c) noexcept {
  return c == u8' ' || c == u8'\t' || c == u8'\n' || c == u8'\r';
}

bool isWordByte(u8 c) noexcept {
  return (c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z') ||
         (c >= u8'0' && c <= u8'9') || c >= 0x80;
}

stl::StringView trimView(stl::StringView s) noexcept {
  size_t a = 0;
  size_t b = s.length();

  while (a < b && isSpaceByte(s[a])) {
    ++a;
  }
  while (b > a && isSpaceByte(s[b - 1])) {
    --b;
  }

  return stl::StringView(s.data() + a, b - a);
}

bool isEscapable(u8 c) noexcept {
  switch (c) {
  case u8'\\':
  case u8'`':
  case u8'*':
  case u8'_':
  case u8'{':
  case u8'}':
  case u8'[':
  case u8']':
  case u8'(':
  case u8')':
  case u8'#':
  case u8'+':
  case u8'-':
  case u8'.':
  case u8'!':
  case u8'$':
  case u8'>':
  case u8'~':
  case u8'|':
    return true;
  default:
    return false;
  }
}

void addTextSpan(Document &doc, stl::StringView text, bool bold, bool italic,
                 bool link, stl::StringView url) {
  if (text.empty()) {
    return;
  }

  Span span;

  span.kind = SpanKind::Text;
  span.text = text;
  span.url = url;
  span.bold = bold;
  span.italic = italic;
  span.link = link;
  doc.spans.pushBack(span);
}

void addSpaceSpan(Document &doc) {
  Span span;

  span.kind = SpanKind::Text;
  span.text = stl::StringView(u8" ");
  doc.spans.pushBack(span);
}

bool addMathSpan(Document &doc, stl::StringView raw, stl::StringView tex,
                 f32 mathSize, bool bold, bool italic, bool link,
                 stl::StringView url) {
  tex::Result result = tex::layout(tex, mathSize, false, doc.backend);

  if (!result.ok) {
    return false;
  }

  TexBox box;

  box.width = result.width;
  box.ascent = result.ascent;
  box.descent = result.descent;
  box.first = static_cast<u32>(doc.texPrims.length());
  box.count = static_cast<u32>(result.prims.length());

  for (size_t i = 0; i < result.prims.length(); ++i) {
    doc.texPrims.pushBack(result.prims[i]);
  }

  const u32 boxIndex = static_cast<u32>(doc.texBoxes.length());

  doc.texBoxes.pushBack(box);

  Span span;

  span.kind = SpanKind::Math;
  span.text = raw;
  span.tex = tex;
  span.url = url;
  span.bold = bold;
  span.italic = italic;
  span.link = link;
  span.math = boxIndex;
  doc.spans.pushBack(span);

  return true;
}

size_t findClosingMarker(stl::StringView text, size_t from, u8 marker,
                         bool doubleMarker) noexcept {
  size_t i = from;

  while (i < text.length()) {
    if (text[i] == u8'\\' && i + 1 < text.length()) {
      i += 2;
      continue;
    }
    if (doubleMarker) {
      if (text[i] == marker && i + 1 < text.length() &&
          text[i + 1] == marker) {
        return i;
      }
    } else if (text[i] == marker) {
      if (i + 1 < text.length() && text[i + 1] == marker) {
        i += 2;
        continue;
      }

      return i;
    }
    ++i;
  }

  return text.length();
}

void parseInline(Document &doc, stl::StringView text, bool startBold,
                 bool startItalic, bool link, stl::StringView url,
                 f32 mathSize) {
  const size_t len = text.length();
  size_t pos = 0;
  bool bold = startBold;
  bool italic = startItalic;

  const auto sub = [&](size_t a, size_t b) {
    return stl::StringView(text.data() + a, b - a);
  };

  while (pos < len) {
    const u8 c = text[pos];

    if (c == u8'\n' || c == u8'\r' || c == u8'\t') {
      addSpaceSpan(doc);
      ++pos;
      continue;
    }

    if (c == u8'\\') {
      if (pos + 1 < len && text[pos + 1] == u8'(') {
        size_t close = pos + 2;
        bool found = false;

        while (close + 1 < len) {
          if (text[close] == u8'\\' && text[close + 1] == u8')') {
            found = true;
            break;
          }
          ++close;
        }

        if (found) {
          if (!addMathSpan(doc, sub(pos, close + 2), sub(pos + 2, close),
                           mathSize, bold, italic, link, url)) {
            addTextSpan(doc, sub(pos, close + 2), bold, italic, false,
                        stl::StringView{});
          }
          pos = close + 2;
          continue;
        }
      }

      if (pos + 1 < len && text[pos + 1] == u8'[') {
        size_t close = pos + 2;
        bool found = false;

        while (close + 1 < len) {
          if (text[close] == u8'\\' && text[close + 1] == u8']') {
            found = true;
            break;
          }
          ++close;
        }

        if (found) {
          addTextSpan(doc, sub(pos, close + 2), bold, italic, link, url);
          pos = close + 2;
          continue;
        }
      }

      if (pos + 1 < len && isEscapable(text[pos + 1])) {
        addTextSpan(doc, sub(pos + 1, pos + 2), bold, italic, link, url);
        pos += 2;
        continue;
      }

      addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
      ++pos;
      continue;
    }

    if (c == u8'`') {
      size_t close = pos + 1;

      while (close < len && text[close] != u8'`') {
        ++close;
      }

      if (close < len && close > pos + 1) {
        Span span;

        span.kind = SpanKind::Code;
        span.text = sub(pos + 1, close);
        doc.spans.pushBack(span);
        pos = close + 1;
        continue;
      }

      addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
      ++pos;
      continue;
    }

    if (c == u8'$') {
      size_t close = pos + 1;
      bool found = false;

      while (close < len) {
        if (text[close] == u8'\\' && close + 1 < len) {
          close += 2;
          continue;
        }
        if (text[close] == u8'\n') {
          break;
        }
        if (text[close] == u8'$') {
          found = true;
          break;
        }
        ++close;
      }

      if (found && close > pos + 1) {
        if (addMathSpan(doc, sub(pos, close + 1), sub(pos + 1, close),
                        mathSize, bold, italic, link, url)) {
          pos = close + 1;
          continue;
        }

        addTextSpan(doc, sub(pos, close + 1), bold, italic, link, url);
        pos = close + 1;
        continue;
      }

      addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
      ++pos;
      continue;
    }

    if (c == u8'[') {
      size_t labelEnd = pos + 1;

      while (labelEnd < len && text[labelEnd] != u8']' &&
             text[labelEnd] != u8'\n') {
        if (text[labelEnd] == u8'\\' && labelEnd + 1 < len) {
          labelEnd += 2;
          continue;
        }
        ++labelEnd;
      }

      if (labelEnd < len && text[labelEnd] == u8']' &&
          labelEnd + 1 < len && text[labelEnd + 1] == u8'(') {
        size_t urlEnd = labelEnd + 2;

        while (urlEnd < len && text[urlEnd] != u8')') {
          ++urlEnd;
        }

        if (urlEnd < len) {
          parseInline(doc, sub(pos + 1, labelEnd), bold, italic, true,
                      sub(labelEnd + 2, urlEnd), mathSize);
          pos = urlEnd + 1;
          continue;
        }
      }

      addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
      ++pos;
      continue;
    }

    if (c == u8'*' || c == u8'_') {
      if (c == u8'_' && pos > 0 && isWordByte(text[pos - 1])) {
        addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
        ++pos;
        continue;
      }

      const bool doubleMarker =
          pos + 1 < len && text[pos + 1] == c;
      const size_t markerLen = doubleMarker ? 2 : 1;
      const size_t close = findClosingMarker(text, pos + markerLen, c,
                                             doubleMarker);

      if (close < len && close > pos + markerLen) {
        bool nextBold = bold;
        bool nextItalic = italic;

        if (doubleMarker) {
          nextBold = !nextBold;
        } else {
          nextItalic = !nextItalic;
        }

        parseInline(doc, sub(pos + markerLen, close), nextBold, nextItalic,
                    link, url, mathSize);
        pos = close + markerLen;
        continue;
      }

      addTextSpan(doc, sub(pos, pos + 1), bold, italic, link, url);
      ++pos;
      continue;
    }

    size_t runStart = pos;

    while (pos < len) {
      const u8 d = text[pos];

      if (d == u8'\n' || d == u8'\r' || d == u8'\t' || d == u8'\\' ||
          d == u8'`' || d == u8'$' || d == u8'[' || d == u8'*' ||
          d == u8'_') {
        break;
      }
      ++pos;
    }

    addTextSpan(doc, sub(runStart, pos), bold, italic, link, url);
  }
}

bool isRuleLine(stl::StringView content) noexcept {
  u8 marker = 0;
  size_t count = 0;

  for (size_t i = 0; i < content.length(); ++i) {
    const u8 c = content[i];

    if (c == u8' ' || c == u8'\t') {
      continue;
    }
    if (c != u8'-' && c != u8'*' && c != u8'_') {
      return false;
    }
    if (marker == 0) {
      marker = c;
    } else if (c != marker) {
      return false;
    }
    ++count;
  }

  return count >= 3;
}

bool parseListMarker(stl::StringView content, bool &ordered, u32 &number,
                     size_t &consumed, stl::StringView &marker) noexcept {
  ordered = false;
  number = 0;
  consumed = 0;
  marker = stl::StringView{};

  if (content.empty()) {
    return false;
  }

  const u8 c = content[0];

  if (c == u8'-' || c == u8'+' || c == u8'*') {
    if (content.length() == 1 || content[1] == u8' ' ||
        content[1] == u8'\t') {
      ordered = false;
      consumed = 1;
      while (consumed < content.length() &&
             (content[consumed] == u8' ' || content[consumed] == u8'\t')) {
        ++consumed;
      }

      return true;
    }

    return false;
  }

  if (c < u8'0' || c > u8'9') {
    return false;
  }

  size_t digits = 0;
  u32 value = 0;

  while (digits < content.length() && content[digits] >= u8'0' &&
         content[digits] <= u8'9') {
    if (value < 1000000) {
      value = value * 10 + static_cast<u32>(content[digits] - u8'0');
    }
    ++digits;
  }

  if (digits == 0 || digits >= content.length()) {
    return false;
  }

  const u8 after = content[digits];

  if (after != u8'.' && after != u8')') {
    return false;
  }
  if (digits + 1 < content.length() && content[digits + 1] != u8' ' &&
      content[digits + 1] != u8'\t') {
    return false;
  }

  ordered = true;
  number = value;
  marker = stl::StringView(content.data(), digits + 1);
  consumed = digits + 1;
  while (consumed < content.length() &&
         (content[consumed] == u8' ' || content[consumed] == u8'\t')) {
    ++consumed;
  }

  return true;
}

bool startsBlock(stl::StringView content) noexcept {
  if (content.startsWith(stl::StringView("```")) ||
      content.startsWith(stl::StringView("~~~"))) {
    return true;
  }
  if (!content.empty() && content[0] == u8'>') {
    return true;
  }
  if (content.startsWith(stl::StringView("$$")) ||
      content.startsWith(stl::StringView("\\["))) {
    return true;
  }
  if (isRuleLine(content)) {
    return true;
  }
  if (!content.empty() && content[0] == u8'#') {
    size_t level = 0;

    while (level < content.length() && content[level] == u8'#') {
      ++level;
    }
    if (level <= 6 &&
        (level == content.length() || content[level] == u8' ' ||
         content[level] == u8'\t')) {
      return true;
    }
  }

  bool ordered = false;
  u32 number = 0;
  size_t consumed = 0;
  stl::StringView marker{};

  return parseListMarker(content, ordered, number, consumed, marker);
}

f32 headingSize(u8 level) noexcept {
  switch (level) {
  case 1:
    return 28.0f;
  case 2:
    return 24.0f;
  case 3:
    return 21.0f;
  case 4:
    return 19.0f;
  case 5:
    return 17.0f;
  default:
    return 16.0f;
  }
}

void addDisplayMathBlock(Document &doc, stl::StringView raw,
                         stl::StringView tex) {
  tex::Result result = tex::layout(tex, 18.0f, true, doc.backend);

  if (!result.ok) {
    // Unsupported formula: keep the source as a paragraph so the reader sees
    // what was written instead of a silent hole.
    const u32 first = static_cast<u32>(doc.spans.length());

    addTextSpan(doc, raw, false, false, false, stl::StringView{});

    Block block;

    block.kind = BlockKind::Paragraph;
    block.spanFirst = first;
    block.spanCount = static_cast<u32>(doc.spans.length()) - first;
    doc.blocks.pushBack(block);

    return;
  }

  TexBox box;

  box.width = result.width;
  box.ascent = result.ascent;
  box.descent = result.descent;
  box.first = static_cast<u32>(doc.texPrims.length());
  box.count = static_cast<u32>(result.prims.length());
  box.source = raw;

  for (size_t i = 0; i < result.prims.length(); ++i) {
    doc.texPrims.pushBack(result.prims[i]);
  }

  const u32 boxIndex = static_cast<u32>(doc.texBoxes.length());

  doc.texBoxes.pushBack(box);

  Block block;

  block.kind = BlockKind::DisplayMath;
  block.math = boxIndex;
  doc.blocks.pushBack(block);
}

struct PendingItem {
  u32 level = 0;
  u32 number = 0;
  stl::StringView marker{};
  size_t start = 0;
  size_t end = 0;
};

bool hasUnescapedPipe(stl::StringView line) noexcept {
  size_t i = 0;

  while (i < line.length()) {
    const u8 c = line[i];

    if (c == u8'\\' && i + 1 < line.length()) {
      i += 2;
      continue;
    }
    if (c == u8'`') {
      size_t run = 0;

      while (i + run < line.length() && line[i + run] == u8'`') {
        ++run;
      }
      ++i;
      while (i < line.length()) {
        if (line[i] == u8'`') {
          size_t close = 0;

          while (i + close < line.length() && line[i + close] == u8'`') {
            ++close;
          }
          if (close == run) {
            i += close;
            break;
          }
          i += close;
          continue;
        }
        ++i;
      }
      continue;
    }
    if (c == u8'|') {
      return true;
    }
    ++i;
  }

  return false;
}

void splitTableCells(stl::StringView line, stl::Vector<stl::StringView> &cells) {
  size_t a = 0;
  size_t b = line.length();

  while (a < b && (line[a] == u8' ' || line[a] == u8'\t')) {
    ++a;
  }
  while (b > a && (line[b - 1] == u8' ' || line[b - 1] == u8'\t')) {
    --b;
  }

  const bool leading = a < b && line[a] == u8'|';
  bool trailing = false;

  if (a < b && line[b - 1] == u8'|') {
    size_t slashes = 0;
    size_t k = b - 1;

    while (k > a && line[k - 1] == u8'\\') {
      ++slashes;
      --k;
    }
    trailing = slashes % 2 == 0;
  }

  if (leading) {
    ++a;
  }
  if (trailing && b > a) {
    --b;
  }
  if (a > b) {
    a = b;
  }

  size_t start = a;
  size_t i = a;
  bool inCode = false;
  size_t tickLen = 0;

  while (i < b) {
    const u8 c = line[i];

    if (c == u8'\\' && i + 1 < b) {
      i += 2;
      continue;
    }
    if (c == u8'`') {
      size_t run = 0;

      while (i + run < b && line[i + run] == u8'`') {
        ++run;
      }
      if (!inCode) {
        inCode = true;
        tickLen = run;
      } else if (run >= tickLen) {
        inCode = false;
        tickLen = 0;
      }
      i += run;
      continue;
    }
    if (c == u8'|' && !inCode) {
      cells.pushBack(trimView(
          stl::StringView(line.data() + start, i - start)));
      start = i + 1;
    }
    ++i;
  }

  cells.pushBack(trimView(stl::StringView(line.data() + start, b - start)));
}

bool parseTableSeparator(stl::StringView line,
                         stl::Vector<TableAlign> &aligns) {
  stl::Vector<stl::StringView> cells;

  splitTableCells(line, cells);

  if (cells.empty()) {
    return false;
  }

  for (size_t i = 0; i < cells.length(); ++i) {
    const stl::StringView cell = cells[i];
    size_t a = 0;
    size_t b = cell.length();
    bool left = false;
    bool right = false;

    if (a < b && cell[a] == u8':') {
      left = true;
      ++a;
    }
    if (b > a && cell[b - 1] == u8':') {
      right = true;
      --b;
    }
    if (b <= a) {
      return false;
    }

    for (size_t k = a; k < b; ++k) {
      if (cell[k] != u8'-') {
        return false;
      }
    }

    aligns.pushBack(left && right   ? TableAlign::Center
                    : right          ? TableAlign::Right
                                     : TableAlign::Left);
  }

  return true;
}

void appendTableRow(Document &doc, Block &block, stl::StringView line,
                    stl::Vector<TableAlign> const &aligns, bool header) {
  stl::Vector<stl::StringView> cells;

  splitTableCells(line, cells);

  const u32 columns = block.columnCount;
  const u32 first = static_cast<u32>(doc.tableCells.length());

  for (u32 c = 0; c < columns; ++c) {
    TableCell cell;

    cell.align = c < aligns.length() ? aligns[c] : TableAlign::Left;
    cell.spanFirst = static_cast<u32>(doc.spans.length());

    const stl::StringView text =
        c < cells.length() ? cells[c] : stl::StringView{};

    parseInline(doc, text, header, false, false, stl::StringView{}, 16.0f);
    cell.spanCount = static_cast<u32>(doc.spans.length()) - cell.spanFirst;
    doc.tableCells.pushBack(cell);
  }

  TableRow row;

  row.cellFirst = first;
  row.cellCount = columns;
  doc.tableRows.pushBack(row);
  ++block.rowCount;
}

} // namespace

void Document::clear() noexcept {
  source.reset();
  blocks.clear();
  spans.clear();
  items.clear();
  tableRows.clear();
  tableCells.clear();
  texPrims.clear();
  texBoxes.clear();
}

Span const *Document::span(u32 index) const noexcept {
  return index < spans.length() ? &spans[index] : nullptr;
}

void parse(stl::StringView markdown, Document &out,
           cx::TextBackend* backend) noexcept {
  out.clear();
    out.backend = backend;
  if (!markdown.empty()) {
    out.source.append(markdown.data(), markdown.length());
  }

  const stl::StringView src(out.source);
  const size_t len = src.length();
  size_t pos = 0;

  const auto lineEndAt = [&](size_t start) {
    size_t e = start;

    while (e < len && src[e] != u8'\n') {
      ++e;
    }

    return e;
  };

  const auto lineView = [&](size_t start, size_t end) {
    if (end > start && src[end - 1] == u8'\r') {
      --end;
    }

    return stl::StringView(src.data() + start, end - start);
  };

  const auto afterLine = [&](size_t end) {
    return end < len ? end + 1 : len;
  };

  while (pos < len) {
    const size_t lineEnd = lineEndAt(pos);
    const stl::StringView line = lineView(pos, lineEnd);
    const size_t next = afterLine(lineEnd);

    if (trimView(line).empty()) {
      pos = next;
      continue;
    }

    size_t indent = 0;
    u32 indentSpaces = 0;

    while (indent < line.length() &&
           (line[indent] == u8' ' || line[indent] == u8'\t')) {
      indentSpaces += line[indent] == u8'\t' ? 4u : 1u;
      ++indent;
    }

    const stl::StringView content =
        trimView(stl::StringView(line.data() + indent, line.length() - indent));

    // Fenced code block.
    if (content.startsWith(stl::StringView("```")) ||
        content.startsWith(stl::StringView("~~~"))) {
      const u8 fenceChar = content[0];
      size_t fenceLen = 0;

      while (fenceLen < content.length() && content[fenceLen] == fenceChar) {
        ++fenceLen;
      }

      const stl::StringView info =
          trimView(stl::StringView(content.data() + fenceLen,
                                   content.length() - fenceLen));
      size_t langEnd = 0;

      while (langEnd < info.length() && info[langEnd] != u8' ' &&
             info[langEnd] != u8'\t' && info[langEnd] != u8'{' &&
             info[langEnd] != u8',') {
        ++langEnd;
      }
      const stl::StringView language(info.data(), langEnd);
      const size_t codeStart = next;
      size_t codeEnd = len;
      size_t scan = next;

      while (scan < len) {
        const size_t e = lineEndAt(scan);
        const stl::StringView closing = trimView(lineView(scan, e));
        size_t run = 0;

        while (run < closing.length() && closing[run] == fenceChar) {
          ++run;
        }

        if (run >= fenceLen) {
          codeEnd = scan;
          if (codeEnd > codeStart && src[codeEnd - 1] == u8'\n') {
            --codeEnd;
          }
          if (codeEnd > codeStart && src[codeEnd - 1] == u8'\r') {
            --codeEnd;
          }
          scan = afterLine(e);
          break;
        }

        scan = afterLine(e);
      }

      if (codeEnd > codeStart) {
        stl::StringView code(src.data() + codeStart, codeEnd - codeStart);
        const u32 first = static_cast<u32>(out.spans.length());

        addTextSpan(out, code, false, false, false, stl::StringView{});

        Block block;

        block.kind = BlockKind::Code;
        block.spanFirst = first;
        block.spanCount = 1;
        block.language = language;
        out.blocks.pushBack(block);
      } else {
        Block block;

        block.kind = BlockKind::Code;
        block.spanFirst = static_cast<u32>(out.spans.length());
        block.spanCount = 1;
        block.language = language;
        addTextSpan(out, stl::StringView(u8""), false, false, false,
                    stl::StringView{});
        out.blocks.pushBack(block);
      }

      pos = scan;
      continue;
    }

    // GFM pipe table: a header row followed by a delimiter row.
    if (hasUnescapedPipe(content) && next < len) {
      const size_t sepEnd = lineEndAt(next);
      const stl::StringView sepLine = lineView(next, sepEnd);
      stl::Vector<stl::StringView> headerCells;
      stl::Vector<TableAlign> aligns;

      splitTableCells(content, headerCells);

      if (hasUnescapedPipe(sepLine) && !headerCells.empty() &&
          parseTableSeparator(sepLine, aligns) &&
          aligns.length() == headerCells.length()) {
        Block block;

        block.kind = BlockKind::Table;
        block.rowFirst = static_cast<u32>(out.tableRows.length());
        block.columnCount = static_cast<u32>(headerCells.length());
        block.rowCount = 0;

        appendTableRow(out, block, content, aligns, true);

        size_t scan = afterLine(sepEnd);

        while (scan < len) {
          const size_t e = lineEndAt(scan);
          const stl::StringView rowLine = trimView(lineView(scan, e));

          if (rowLine.empty() || !hasUnescapedPipe(rowLine) ||
              (startsBlock(rowLine) && rowLine[0] != u8'|')) {
            break;
          }

          appendTableRow(out, block, rowLine, aligns, false);
          scan = afterLine(e);
        }

        out.blocks.pushBack(block);
        pos = scan;
        continue;
      }
    }

    // Heading.
    if (!content.empty() && content[0] == u8'#') {
      size_t level = 0;

      while (level < content.length() && content[level] == u8'#') {
        ++level;
      }

      if (level <= 6 &&
          (level == content.length() || content[level] == u8' ' ||
           content[level] == u8'\t')) {
        const stl::StringView title =
            trimView(stl::StringView(content.data() + level,
                                     content.length() - level));
        const u32 first = static_cast<u32>(out.spans.length());

        parseInline(out, title, true, false, false, stl::StringView{},
                    headingSize(static_cast<u8>(level)));

        Block block;

        block.kind = BlockKind::Heading;
        block.level = static_cast<u8>(level);
        block.spanFirst = first;
        block.spanCount = static_cast<u32>(out.spans.length()) - first;
        out.blocks.pushBack(block);

        pos = next;
        continue;
      }
    }

    // Display math on its own line: $$ ... $$ or \[ ... \].
    const bool dollarMath = content.startsWith(stl::StringView("$$"));
    const bool bracketMath = content.startsWith(stl::StringView("\\["));

    if (dollarMath || bracketMath) {
      const size_t openAt = pos + indent;
      const size_t openLen = 2;
      const char *closeToken = dollarMath ? "$$" : "\\]";
      size_t close = openAt + openLen;

      while (close + 1 < len) {
        if (src[close] == u8(closeToken[0]) &&
            src[close + 1] == u8(closeToken[1])) {
          break;
        }
        ++close;
      }

      if (close + 1 < len) {
        const stl::StringView raw(src.data() + openAt,
                                  close + 2 - openAt);
        const stl::StringView tex(src.data() + openAt + openLen,
                                  close - (openAt + openLen));

        addDisplayMathBlock(out, raw, tex);

        // Continue after the line that contains the closing delimiter.
        size_t after = close + 2;

        while (after < len && src[after] != u8'\n') {
          ++after;
        }
        pos = after < len ? after + 1 : len;
        continue;
      }
    }

    // Horizontal rule.
    if (isRuleLine(content)) {
      Block block;

      block.kind = BlockKind::Rule;
      out.blocks.pushBack(block);
      pos = next;
      continue;
    }

    // Blockquote: consecutive '>' lines, each parsed as inline paragraph text.
    if (!content.empty() && content[0] == u8'>') {
      const u32 first = static_cast<u32>(out.spans.length());
      size_t scan = pos;
      bool anyLine = false;

      while (scan < len) {
        const size_t e = lineEndAt(scan);
        const stl::StringView l = lineView(scan, e);
        const stl::StringView trimmed = trimView(l);

        if (trimmed.empty() || trimmed[0] != u8'>') {
          break;
        }

        size_t marker = 0;

        while (marker < l.length() &&
               (l[marker] == u8' ' || l[marker] == u8'\t')) {
          ++marker;
        }
        ++marker;

        if (marker < l.length() && l[marker] == u8' ') {
          ++marker;
        }

        const stl::StringView inner(l.data() + marker, l.length() - marker);

        if (anyLine) {
          addSpaceSpan(out);
        }

        parseInline(out, trimView(inner), false, false, false,
                    stl::StringView{}, 16.0f);
        anyLine = true;
        scan = afterLine(e);
      }

      Block block;

      block.kind = BlockKind::Quote;
      block.spanFirst = first;
      block.spanCount = static_cast<u32>(out.spans.length()) - first;
      out.blocks.pushBack(block);
      pos = scan;
      continue;
    }

    // List.
    {
      bool ordered = false;
      u32 number = 0;
      size_t consumed = 0;
      stl::StringView marker{};

      if (parseListMarker(content, ordered, number, consumed, marker)) {
        stl::Vector<PendingItem> pending{};
        const u32 spanFirst = static_cast<u32>(out.spans.length());
        const u32 itemFirst = static_cast<u32>(out.items.length());
        size_t scan = pos;

        while (scan < len) {
          const size_t e = lineEndAt(scan);
          const stl::StringView l = lineView(scan, e);
          const stl::StringView trimmed = trimView(l);

          if (trimmed.empty()) {
            // Blank line: the list continues only when the next non-blank line
            // is another list item.
            size_t peek = afterLine(e);

            while (peek < len) {
              const size_t pe = lineEndAt(peek);
              const stl::StringView pl = trimView(lineView(peek, pe));

              if (!pl.empty()) {
                break;
              }
              peek = afterLine(pe);
            }

            if (peek < len) {
              const size_t pe = lineEndAt(peek);
              const stl::StringView pl = lineView(peek, pe);
              size_t pi = 0;

              while (pi < pl.length() &&
                     (pl[pi] == u8' ' || pl[pi] == u8'\t')) {
                ++pi;
              }

              const stl::StringView pc =
                  trimView(stl::StringView(pl.data() + pi, pl.length() - pi));
              bool pOrdered = false;
              u32 pNumber = 0;
              size_t pConsumed = 0;
              stl::StringView pMarker{};

              if (parseListMarker(pc, pOrdered, pNumber, pConsumed, pMarker)) {
                scan = peek;
                continue;
              }
            }

            break;
          }

          size_t itemIndent = 0;
          u32 itemSpaces = 0;

          while (itemIndent < l.length() &&
                 (l[itemIndent] == u8' ' || l[itemIndent] == u8'\t')) {
            itemSpaces += l[itemIndent] == u8'\t' ? 4u : 1u;
            ++itemIndent;
          }

          const stl::StringView lc =
              stl::StringView(l.data() + itemIndent, l.length() - itemIndent);
          bool lineOrdered = false;
          u32 lineNumber = 0;
          size_t lineConsumed = 0;
          stl::StringView lineMarker{};

          if (parseListMarker(lc, lineOrdered, lineNumber, lineConsumed,
                              lineMarker)) {
            PendingItem item;

            item.level = itemSpaces / 2;
            item.number = lineOrdered ? lineNumber : 0;
            item.marker = lineMarker;
            item.start = scan + itemIndent + lineConsumed;
            item.end = e;

            if (item.end > item.start && src[item.end - 1] == u8'\r') {
              --item.end;
            }
            pending.pushBack(item);
            scan = afterLine(e);
            continue;
          }

          // Continuation of the previous item unless a new block starts here.
          const stl::StringView lcTrim = trimView(lc);

          if (pending.length() == 0 || startsBlock(lcTrim)) {
            break;
          }

          PendingItem &last = pending.mutBack();

          last.end = e;
          if (last.end > last.start && src[last.end - 1] == u8'\r') {
            --last.end;
          }
          scan = afterLine(e);
        }

        for (size_t i = 0; i < pending.length(); ++i) {
          const PendingItem &item = pending[i];
          const u32 first = static_cast<u32>(out.spans.length());
          const stl::StringView raw(src.data() + item.start,
                                    item.end - item.start);

          parseInline(out, trimView(raw), false, false, false,
                      stl::StringView{}, 16.0f);

          ListItem entry;

          entry.spanFirst = first;
          entry.spanCount = static_cast<u32>(out.spans.length()) - first;
          entry.level = item.level;
          entry.number = item.number;
          entry.marker = item.marker;
          out.items.pushBack(entry);
        }

        Block block;

        block.kind = BlockKind::List;
        block.spanFirst = spanFirst;
        block.spanCount = static_cast<u32>(out.spans.length()) - spanFirst;
        block.itemFirst = itemFirst;
        block.itemCount = static_cast<u32>(out.items.length()) - itemFirst;
        out.blocks.pushBack(block);
        pos = scan;
        continue;
      }
    }

    // Paragraph: consecutive lines until a blank line or a block starter.
    {
      const size_t paraStart = pos + indent;
      size_t paraEnd = lineEnd;
      size_t scan = next;

      while (scan < len) {
        const size_t e = lineEndAt(scan);
        const stl::StringView l = lineView(scan, e);
        const stl::StringView trimmed = trimView(l);

        if (trimmed.empty()) {
          break;
        }

        size_t li = 0;

        while (li < l.length() && (l[li] == u8' ' || l[li] == u8'\t')) {
          ++li;
        }

        const stl::StringView lc =
            trimView(stl::StringView(l.data() + li, l.length() - li));

        if (startsBlock(lc)) {
          break;
        }
        if (hasUnescapedPipe(lc)) {
          const size_t peekStart = afterLine(e);

          if (peekStart < len) {
            const size_t peekEnd = lineEndAt(peekStart);
            const stl::StringView peek = lineView(peekStart, peekEnd);
            stl::Vector<stl::StringView> headerCells;
            stl::Vector<TableAlign> aligns;

            splitTableCells(lc, headerCells);
            if (hasUnescapedPipe(peek) && !headerCells.empty() &&
                parseTableSeparator(peek, aligns) &&
                aligns.length() == headerCells.length()) {
              break;
            }
          }
        }

        paraEnd = e;
        scan = afterLine(e);
      }

      const stl::StringView raw(src.data() + paraStart, paraEnd - paraStart);
      const stl::StringView text = trimView(raw);
      const u32 first = static_cast<u32>(out.spans.length());

      parseInline(out, text, false, false, false, stl::StringView{}, 16.0f);

      if (out.spans.length() == first) {
        addTextSpan(out, stl::StringView(u8""), false, false, false,
                    stl::StringView{});
      }

      Block block;

      block.kind = BlockKind::Paragraph;
      block.spanFirst = first;
      block.spanCount = static_cast<u32>(out.spans.length()) - first;
      out.blocks.pushBack(block);
      pos = scan;
    }
  }
}

namespace {
struct InlineResult {
  f32 height = 0.0f;
  f32 firstAscent = 0.0f;
  bool hasLine = false;
};

struct LayoutState {
  Document const &doc;
  Colors const &colors;
  Layout &out;
  cx::TextBackend &backend;
};

cx::TextStyle makeStyle(f32 size, bool bold, bool italic, bool mono) {
  cx::TextStyle style{};

  style.size = size;
  style.weight = bold ? 700.0f : 400.0f;
  style.italic = italic && !mono;
  style.family = mono ? cx::FontFamily::Mono : cx::FontFamily::Default;

  return style;
}

void emitText(Layout &out, f32 x, f32 baseline, stl::StringView text,
              cx::TextStyle style, cx::Color color) {
  if (text.empty()) {
    return;
  }

  Prim prim;

  prim.kind = Prim::Kind::Text;
  prim.x = x;
  prim.y = baseline;
  prim.style = style;
  prim.color = color;
  prim.text = text;
  out.prims.pushBack(prim);
}

void emitRect(Layout &out, f32 x, f32 y, f32 w, f32 h, cx::Color color) {
  Prim prim;

  prim.kind = Prim::Kind::Rect;
  prim.x = x;
  prim.y = y;
  prim.w = w;
  prim.h = h;
  prim.color = color;
  out.prims.pushBack(prim);
}

void emitRound(Layout &out, f32 x, f32 y, f32 w, f32 h, f32 radius,
               cx::Color color) {
  Prim prim;

  prim.kind = Prim::Kind::Round;
  prim.x = x;
  prim.y = y;
  prim.w = w;
  prim.h = h;
  prim.radius = radius;
  prim.color = color;
  out.prims.pushBack(prim);
}

enum class PieceKind : u8 { Word, Space, Math };

struct Piece {
  PieceKind kind = PieceKind::Word;
  stl::StringView text{};
  cx::TextStyle style{};
  cx::Color color{};
  u32 mathBox = 0;
  u32 spanId = 0;
  bool code = false;
  bool link = false;
  f32 width = 0.0f;
  f32 ascent = 0.0f;
  f32 descent = 0.0f;
};

struct LineItem {
  u32 piece = 0;
  f32 x = 0.0f;
};

struct LineInfo {
  u32 first = 0;
  u32 count = 0;
  f32 top = 0.0f;
  f32 ascent = 0.0f;
  f32 descent = 0.0f;
  // A wrap at a word boundary skips a space; a forced split of a long word
  // does not, so copying must not insert one.
  bool spaceBreak = false;
};

InlineResult layoutInline(LayoutState &state, u32 spanFirst, u32 spanCount,
                          f32 originX, f32 originY, f32 width, f32 baseSize,
                          bool baseBold, bool baseItalic,
                          cx::Color baseColor,
                          stl::StringView prefixText = stl::StringView{},
                          f32 prefixX = 0.0f,
                          cx::TextStyle prefixStyle = cx::TextStyle{},
                          TableAlign align = TableAlign::Left) {
  InlineResult result;
  Document const &doc = state.doc;
  cx::TextBackend &backend = state.backend;
  const f32 limit = width > 1.0f ? width : 1.0f;
  stl::Vector<Piece> pieces{};

  for (u32 si = 0; si < spanCount; ++si) {
    const Span &span = doc.spans[spanFirst + si];
    const bool bold = baseBold || span.bold;
    const bool italic = baseItalic || span.italic;
    const cx::Color color =
        span.link ? state.colors.link
                  : (span.kind == SpanKind::Code ? state.colors.inlineCodeText
                                                  : baseColor);

    if (span.kind == SpanKind::Math) {
      const TexBox &box = doc.texBoxes[span.math];
      Piece piece;

      piece.kind = PieceKind::Math;
      piece.color = color;
      piece.mathBox = span.math;
      piece.spanId = si;
      piece.link = span.link;
      piece.width = box.width;
      piece.ascent = box.ascent;
      piece.descent = box.descent;
      pieces.pushBack(piece);
      continue;
    }

    const bool mono = span.kind == SpanKind::Code;
    cx::TextStyle style =
        makeStyle(mono ? baseSize * 0.92f : baseSize, bold, italic, mono);
    const cx::TextMetrics metrics = backend.metrics(style);
    const stl::StringView text = span.text;
    size_t pos = 0;

    while (pos < text.length()) {
      if (isSpaceByte(text[pos])) {
        while (pos < text.length() && isSpaceByte(text[pos])) {
          ++pos;
        }

        Piece piece;

        piece.kind = PieceKind::Space;
        piece.text = stl::StringView(u8" ");
        piece.style = style;
        piece.color = color;
        piece.spanId = si;
        piece.code = mono;
        piece.width = backend.measure(piece.text, style);
        pieces.pushBack(piece);
        continue;
      }

      const size_t start = pos;

      while (pos < text.length() && !isSpaceByte(text[pos])) {
        ++pos;
      }

      const stl::StringView word(text.data() + start, pos - start);
      const f32 wordWidth = backend.measure(word, style);

      if (wordWidth > limit) {
        size_t clusterStart = 0;
        size_t p = 0;
        f32 acc = 0.0f;

        while (p < word.length()) {
          size_t clusterEnd = cx::nextClusterBoundary(word, static_cast<u32>(p));

          if (clusterEnd <= p || clusterEnd > word.length()) {
            clusterEnd = word.length();
          }

          const f32 cw = backend.measure(
              stl::StringView(word.data() + p, clusterEnd - p), style);

          if (acc > 0.0f && acc + cw > limit) {
            Piece piece;

            piece.kind = PieceKind::Word;
            piece.text =
                stl::StringView(word.data() + clusterStart, p - clusterStart);
            piece.style = style;
            piece.color = color;
            piece.spanId = si;
            piece.code = mono;
            piece.link = span.link;
            piece.width = acc;
            piece.ascent = metrics.ascent;
            piece.descent = metrics.descent;
            pieces.pushBack(piece);
            clusterStart = p;
            acc = 0.0f;
          }

          acc += cw;
          p = clusterEnd;
        }

        if (clusterStart < word.length()) {
          Piece piece;

          piece.kind = PieceKind::Word;
          piece.text =
              stl::StringView(word.data() + clusterStart, word.length() - clusterStart);
          piece.style = style;
          piece.color = color;
          piece.spanId = si;
          piece.code = mono;
          piece.link = span.link;
          piece.width = acc;
          piece.ascent = metrics.ascent;
          piece.descent = metrics.descent;
          pieces.pushBack(piece);
        }
        continue;
      }

      Piece piece;

      piece.kind = PieceKind::Word;
      piece.text = word;
      piece.style = style;
      piece.color = color;
      piece.spanId = si;
      piece.code = mono;
      piece.link = span.link;
      piece.width = wordWidth;
      piece.ascent = metrics.ascent;
      piece.descent = metrics.descent;
      pieces.pushBack(piece);
    }
  }

  const f32 lineGap = 4.0f;
  stl::Vector<LineItem> lineItems{};
  stl::Vector<LineInfo> lines{};
  f32 lineTop = 0.0f;
  f32 lineAscent = 0.0f;
  f32 lineDescent = 0.0f;
  f32 cursor = originX;
  bool hasContent = false;
  f32 pendingSpaceW = 0.0f;
  u32 pendingSpacePiece = none;
  u32 lineFirst = 0;

  const auto flushLine = [&](bool spaceBreak) {
    if (lineItems.length() > lineFirst) {
      LineInfo info;

      info.first = lineFirst;
      info.count = static_cast<u32>(lineItems.length()) - lineFirst;
      info.top = lineTop;
      info.ascent = lineAscent;
      info.descent = lineDescent;
      info.spaceBreak = spaceBreak;
      lines.pushBack(info);
      if (!result.hasLine) {
        result.hasLine = true;
        result.firstAscent = lineAscent;
      }
      lineTop += lineAscent + lineDescent + lineGap;
    }

    lineFirst = static_cast<u32>(lineItems.length());
    hasContent = false;
    lineAscent = 0.0f;
    lineDescent = 0.0f;
    cursor = originX;
    pendingSpaceW = 0.0f;
    pendingSpacePiece = none;
  };

  const f32 limitX = originX + limit;

  for (u32 pi = 0; pi < pieces.length(); ++pi) {
    const Piece &piece = pieces[pi];

    if (piece.kind == PieceKind::Space) {
      if (hasContent) {
        pendingSpaceW = piece.width;
        pendingSpacePiece = pi;
      }
      continue;
    }

    if (hasContent && cursor + pendingSpaceW + piece.width > limitX) {
      flushLine(pendingSpaceW > 0.0f);
    }

    if (hasContent && pendingSpaceW > 0.0f && pendingSpacePiece != none) {
      LineItem spaceItem;

      spaceItem.piece = pendingSpacePiece;
      spaceItem.x = cursor;
      lineItems.pushBack(spaceItem);
      cursor += pendingSpaceW;
    }
    pendingSpaceW = 0.0f;
    pendingSpacePiece = none;

    LineItem item;

    item.piece = pi;
    item.x = cursor;
    lineItems.pushBack(item);
    cursor += piece.width;
    hasContent = true;
    if (piece.ascent > lineAscent) {
      lineAscent = piece.ascent;
    }
    if (piece.descent > lineDescent) {
      lineDescent = piece.descent;
    }
  }
  flushLine(false);

  if (align != TableAlign::Left) {
    for (size_t li = 0; li < lines.length(); ++li) {
      const LineInfo &line = lines[li];

      if (line.count == 0) {
        continue;
      }

      const LineItem &firstItem = lineItems[line.first];
      f32 lineWidth = 0.0f;

      for (u32 k = 0; k < line.count; ++k) {
        const LineItem &item = lineItems[line.first + k];
        const Piece &piece = pieces[item.piece];

        lineWidth = item.x - firstItem.x + piece.width;
      }

      f32 offset = align == TableAlign::Center ? (limit - lineWidth) * 0.5f
                                               : limit - lineWidth;

      if (offset < 0.0f) {
        offset = 0.0f;
      }
      for (u32 k = 0; k < line.count; ++k) {
        lineItems.mut(line.first + k).x += offset;
      }
    }
  }

  // Emit: inline-code backgrounds first (one pill per code span slice), then
  // the glyphs, link underlines and math primitives.
  for (size_t li = 0; li < lines.length(); ++li) {
    const LineInfo &line = lines[li];
    const f32 baseline = originY + line.top + line.ascent;

    size_t j = 0;

    while (j < line.count) {
      const LineItem &item = lineItems[line.first + j];
      const Piece &piece = pieces[item.piece];

      if (!piece.code) {
        ++j;
        continue;
      }

      const u32 spanId = piece.spanId;
      size_t k = j + 1;
      f32 right = item.x + piece.width;

      while (k < line.count) {
        const LineItem &nextItem = lineItems[line.first + k];
        const Piece &nextPiece = pieces[nextItem.piece];

        if (!nextPiece.code || nextPiece.spanId != spanId) {
          break;
        }
        right = nextItem.x + nextPiece.width;
        ++k;
      }

      emitRound(state.out, item.x - 3.0f, baseline - line.ascent - 1.0f,
                right + 3.0f - (item.x - 3.0f), line.ascent + line.descent + 2.0f,
                4.0f, state.colors.inlineCodeBackground);
      j = k;
    }

    for (u32 k = 0; k < line.count; ++k) {
      const LineItem &item = lineItems[line.first + k];
      const Piece &piece = pieces[item.piece];

      if (piece.kind == PieceKind::Space) {
        continue;
      }

      if (piece.kind == PieceKind::Math) {
        const TexBox &box = doc.texBoxes[piece.mathBox];

        for (u32 m = 0; m < box.count; ++m) {
          const tex::Prim &texPrim = doc.texPrims[box.first + m];

          if (texPrim.kind == tex::Prim::Kind::Text) {
            emitText(state.out, item.x + texPrim.x, baseline + texPrim.y,
                     texPrim.text, texPrim.style, piece.color);
          } else {
            emitRect(state.out, item.x + texPrim.x, baseline + texPrim.y,
                     texPrim.w, texPrim.h, piece.color);
          }
        }
        continue;
      }

      emitText(state.out, item.x, baseline, piece.text, piece.style,
               piece.color);
      if (piece.link) {
        emitRect(state.out, item.x, baseline + 2.0f, piece.width, 1.0f,
                 state.colors.link);
      }
    }
  }

  // Selectable runs: one per visible item, including the spaces between words
  // and the math boxes as their raw source. Soft wraps become a space in the
  // flattened text; the caller terminates the block with a newline.
  for (size_t li = 0; li < lines.length(); ++li) {
    const LineInfo &line = lines[li];
    const f32 baseline = originY + line.top + line.ascent;
    const size_t lineRunStart = state.out.selectRuns.length();

    if (li == 0 && !prefixText.empty()) {
      SelectionRun prefix;

      prefix.text = prefixText;
      prefix.x = prefixX;
      prefix.baseline = baseline;
      prefix.width = backend.measure(prefixText, prefixStyle);
      prefix.ascent = line.ascent;
      prefix.descent = line.descent;
      prefix.style = prefixStyle;
      prefix.breakAfter = SelectionBreak::Space;
      state.out.selectRuns.pushBack(prefix);
    }

    for (u32 k = 0; k < line.count; ++k) {
      const LineItem &item = lineItems[line.first + k];
      const Piece &piece = pieces[item.piece];
      SelectionRun run;

      run.x = item.x;
      run.baseline = baseline;
      run.ascent = line.ascent;
      run.descent = line.descent;

      if (piece.kind == PieceKind::Math) {
        const Span &span = doc.spans[spanFirst + piece.spanId];

        run.text = span.text;
        run.width = piece.width;
        run.atomic = true;
      } else {
        run.text = piece.text;
        run.width = piece.width;
        run.style = piece.style;
      }

      state.out.selectRuns.pushBack(run);
    }

    if (li + 1 < lines.length() && lines[li].spaceBreak &&
        state.out.selectRuns.length() > lineRunStart) {
      state.out.selectRuns.mutBack().breakAfter = SelectionBreak::Space;
    }
  }

  if (lines.length() > 0) {
    result.height = lineTop - lineGap;
  }

  return result;
}

cx::Color syntaxColor(SyntaxKind kind, Colors const &colors) noexcept {
  cx::Color color = colors.codeText;

  switch (kind) {
  case SyntaxKind::Keyword:
    color = colors.codeKeyword;
    break;
  case SyntaxKind::Type:
    color = colors.codeType;
    break;
  case SyntaxKind::Function:
    color = colors.codeFunction;
    break;
  case SyntaxKind::String:
    color = colors.codeString;
    break;
  case SyntaxKind::Number:
    color = colors.codeNumber;
    break;
  case SyntaxKind::Comment:
    color = colors.codeComment;
    break;
  case SyntaxKind::Operator:
    color = colors.codeOperator;
    break;
  case SyntaxKind::Punctuation:
    color = colors.codePunctuation;
    break;
  case SyntaxKind::Plain:
    return colors.codeText;
  }

  if (color.r == 0 && color.g == 0 && color.b == 0 && color.a == 0) {
    return colors.codeText;
  }

  return color;
}

f32 layoutCode(LayoutState &state, Block const &block, f32 y, f32 width) {
  const Span &span = state.doc.spans[block.spanFirst];
  cx::TextBackend &backend = state.backend;
  const cx::TextStyle style = makeStyle(14.0f, false, false, true);
  const cx::TextMetrics metrics = backend.metrics(style);
  const f32 padX = 14.0f;
  const f32 padY = 12.0f;
  const f32 innerW = width > 2.0f * padX + 20.0f ? width - 2.0f * padX : 20.0f;
  f32 lineHeight = metrics.lineHeight;

  if (lineHeight < metrics.ascent + metrics.descent) {
    lineHeight = metrics.ascent + metrics.descent;
  }

  struct LineRange {
    size_t start = 0;
    size_t end = 0;
    bool wrapped = false;
  };

  stl::Vector<LineRange> ranges{};
  stl::Vector<SyntaxToken> tokens{};
  const stl::StringView text = span.text;
  const size_t len = text.length();
  size_t pos = 0;

  tokenizeCode(text, block.language, tokens);

  while (pos <= len) {
    size_t e = pos;

    while (e < len && text[e] != u8'\n') {
      ++e;
    }

    size_t lineStart = pos;
    size_t p = pos;
    f32 acc = 0.0f;

    while (p < e) {
      if (text[p] == u8'\r') {
        ++p;
        continue;
      }

      size_t clusterEnd = cx::nextClusterBoundary(text, static_cast<u32>(p));

      if (clusterEnd <= p || clusterEnd > e) {
        clusterEnd = e;
      }

      const f32 cw = backend.measure(
          stl::StringView(text.data() + p, clusterEnd - p), style);

      if (acc > 0.0f && acc + cw > innerW) {
        ranges.pushBack(LineRange{lineStart, p, true});
        lineStart = p;
        acc = 0.0f;
      }

      acc += cw;
      p = clusterEnd;
    }

    ranges.pushBack(LineRange{lineStart, e, false});

    if (e >= len) {
      break;
    }
    pos = e + 1;
  }

  if (ranges.length() == 0) {
    ranges.pushBack(LineRange{0, 0});
  }

  const f32 contentH = static_cast<f32>(ranges.length()) * lineHeight;
  const f32 bgH = contentH + 2.0f * padY;

  emitRound(state.out, 0.0f, y, width, bgH, 10.0f,
            state.colors.codeBackground);

  const f32 baseline0 = y + padY + metrics.ascent;
  const auto emitHighlighted = [&](f32 originX, f32 baseline,
                                   size_t rangeStart, size_t rangeEnd) {
    size_t cursor = rangeStart;
    size_t ti = 0;

    while (ti < tokens.length() && tokens[ti].end <= rangeStart) {
      ++ti;
    }

    while (cursor < rangeEnd) {
      if (ti < tokens.length() && tokens[ti].end > cursor) {
        if (tokens[ti].start > cursor) {
          const size_t plainEnd =
              tokens[ti].start < rangeEnd ? tokens[ti].start : rangeEnd;

          if (plainEnd > cursor) {
            const stl::StringView plain(text.data() + cursor,
                                        plainEnd - cursor);

            emitText(state.out, originX, baseline, plain, style,
                     state.colors.codeText);
            originX += backend.measure(plain, style);
            cursor = plainEnd;
          }
          continue;
        }

        const size_t tokenEnd =
            tokens[ti].end < rangeEnd ? tokens[ti].end : rangeEnd;

        if (tokenEnd > cursor) {
          const stl::StringView chunk(text.data() + cursor,
                                      tokenEnd - cursor);

          emitText(state.out, originX, baseline, chunk, style,
                   syntaxColor(tokens[ti].kind, state.colors));
          originX += backend.measure(chunk, style);
          cursor = tokenEnd;
        }
        if (cursor >= tokens[ti].end) {
          ++ti;
        }
        continue;
      }

      const stl::StringView plain(text.data() + cursor, rangeEnd - cursor);

      emitText(state.out, originX, baseline, plain, style,
               state.colors.codeText);
      break;
    }
  };

  for (size_t i = 0; i < ranges.length(); ++i) {
    const LineRange &range = ranges[i];
    const stl::StringView lineText =
        range.end > range.start
            ? stl::StringView(text.data() + range.start, range.end - range.start)
            : stl::StringView{};
    const f32 baseline = baseline0 + static_cast<f32>(i) * lineHeight;

    if (range.end > range.start) {
      emitHighlighted(padX, baseline, range.start, range.end);
    }

    SelectionRun run;

    run.text = lineText;
    run.x = padX;
    run.baseline = baseline;
    run.width = lineText.empty() ? 0.0f : backend.measure(lineText, style);
    run.ascent = metrics.ascent;
    run.descent = metrics.descent;
    run.style = style;
    if (i + 1 < ranges.length() && !ranges[i].wrapped) {
      run.breakAfter = SelectionBreak::Newline;
    }
    state.out.selectRuns.pushBack(run);
  }

  return bgH;
}

f32 cellNaturalWidth(Document const &doc, TableCell const &cell,
                     cx::TextBackend &backend, bool header) {
  f32 width = 0.0f;

  for (u32 i = 0; i < cell.spanCount; ++i) {
    const Span &span = doc.spans[cell.spanFirst + i];

    if (span.kind == SpanKind::Math) {
      width += doc.texBoxes[span.math].width;
      continue;
    }

    const bool mono = span.kind == SpanKind::Code;
    const cx::TextStyle style =
        makeStyle(mono ? 15.0f * 0.92f : 15.0f, header || span.bold,
                  span.italic, mono);

    width += backend.measure(span.text, style);
  }

  return width;
}

f32 layoutTable(LayoutState &state, Block const &block, f32 y, f32 width) {
  if (block.columnCount == 0 || block.rowCount == 0) {
    return 0.0f;
  }

  const Document &doc = state.doc;
  cx::TextBackend &backend = state.backend;
  const u32 columns = block.columnCount;
  const f32 padX = 16.0f;
  const f32 padY = 10.0f;
  const f32 border = 1.0f;
  const cx::TextStyle baseStyle = makeStyle(15.0f, false, false, false);
  const cx::TextMetrics baseMetrics = backend.metrics(baseStyle);
  const f32 lineHeight =
      baseMetrics.lineHeight > baseMetrics.ascent + baseMetrics.descent
          ? baseMetrics.lineHeight
          : baseMetrics.ascent + baseMetrics.descent;

  stl::Vector<f32> pads{};
  stl::Vector<f32> natural{};
  f32 padsTotal = 0.0f;

  for (u32 c = 0; c < columns; ++c) {
    const f32 left = c == 0 ? 0.0f : padX;
    const f32 right = c + 1 == columns ? 0.0f : padX;
    const f32 padsWidth = left + right;

    pads.pushBack(padsWidth);
    padsTotal += padsWidth;
    natural.pushBack(80.0f);
  }

  for (u32 r = 0; r < block.rowCount; ++r) {
    const TableRow &row = doc.tableRows[block.rowFirst + r];
    const bool header = r == 0;

    for (u32 c = 0; c < row.cellCount && c < columns; ++c) {
      const TableCell &cell = doc.tableCells[row.cellFirst + c];
      const f32 needed = cellNaturalWidth(doc, cell, backend, header);

      if (needed > natural[c]) {
        natural.mut(c) = needed;
      }
    }
  }

  f32 naturalTotal = 0.0f;

  for (u32 c = 0; c < columns; ++c) {
    naturalTotal += natural[c];
  }

  f32 contentAvailable = width - padsTotal;

  if (contentAvailable < 1.0f) {
    contentAvailable = 1.0f;
  }

  stl::Vector<f32> colContent{};

  for (u32 c = 0; c < columns; ++c) {
    colContent.pushBack(0.0f);
  }

  f32 tableWidth = naturalTotal + padsTotal;

  if (naturalTotal <= contentAvailable) {
    for (u32 c = 0; c < columns; ++c) {
      colContent.mut(c) = natural[c];
    }
  } else {
    f32 minCol = contentAvailable / static_cast<f32>(columns);

    if (minCol > 24.0f) {
      minCol = 24.0f;
    }

    const f32 base = minCol * static_cast<f32>(columns);
    const f32 extraAvail =
        contentAvailable > base ? contentAvailable - base : 0.0f;
    f32 weightSum = 0.0f;

    for (u32 c = 0; c < columns; ++c) {
      if (natural[c] > minCol) {
        weightSum += natural[c] - minCol;
      }
    }

    for (u32 c = 0; c < columns; ++c) {
      const f32 weight = natural[c] > minCol ? natural[c] - minCol : 0.0f;
      const f32 share =
          weightSum > 0.0f ? extraAvail * weight / weightSum
                           : extraAvail / static_cast<f32>(columns);

      colContent.mut(c) = minCol + share;
    }
    tableWidth = contentAvailable + padsTotal;
  }

  if (tableWidth > width) {
    tableWidth = width;
  }

  Layout scratch{};
  f32 rowY = y;

  for (u32 r = 0; r < block.rowCount; ++r) {
    const TableRow &row = doc.tableRows[block.rowFirst + r];
    const bool header = r == 0;
    f32 rowHeight = lineHeight;

    for (u32 c = 0; c < row.cellCount && c < columns; ++c) {
      const TableCell &cell = doc.tableCells[row.cellFirst + c];

      if (cell.spanCount == 0) {
        continue;
      }

      scratch.prims.clear();
      scratch.selectRuns.clear();
      LayoutState measureState{doc, state.colors, scratch, state.backend};
      const InlineResult measured = layoutInline(
          measureState, cell.spanFirst, cell.spanCount, 0.0f, 0.0f,
          colContent[c] > 1.0f ? colContent[c] : 1.0f, 15.0f, header, false,
          state.colors.text, stl::StringView{}, 0.0f, cx::TextStyle{},
          cell.align);

      if (measured.height > rowHeight) {
        rowHeight = measured.height;
      }
    }

    rowHeight += 2.0f * padY;

    f32 cellX = 0.0f;
    const size_t rowRunStart = state.out.selectRuns.length();

    for (u32 c = 0; c < columns; ++c) {
      const f32 left = c == 0 ? 0.0f : padX;
      const f32 right = c + 1 == columns ? 0.0f : padX;

      if (c < row.cellCount) {
        const TableCell &cell = doc.tableCells[row.cellFirst + c];

        if (cell.spanCount > 0) {
          const size_t before = state.out.selectRuns.length();

          layoutInline(state, cell.spanFirst, cell.spanCount, cellX + left,
                       rowY + padY, colContent[c], 15.0f, header, false,
                       state.colors.text, stl::StringView{}, 0.0f,
                       cx::TextStyle{}, cell.align);

          if (state.out.selectRuns.length() > before) {
            state.out.selectRuns.mutBack().breakAfter =
                c + 1 < columns ? SelectionBreak::Space
                                : SelectionBreak::Newline;
          }
        }
      }

      cellX += left + colContent[c] + right;
    }

    if (state.out.selectRuns.length() > rowRunStart) {
      state.out.selectRuns.mutBack().breakAfter = SelectionBreak::Newline;
    }

    rowY += rowHeight;
    emitRect(state.out, 0.0f, rowY - border, tableWidth, border,
             state.colors.tableBorder);
  }

  return rowY - y;
}

void emitTexBlock(LayoutState &state, Block const &block, f32 y, f32 width) {
  const TexBox &box = state.doc.texBoxes[block.math];
  f32 tx = (width - box.width) * 0.5f;

  if (tx < 0.0f) {
    tx = 0.0f;
  }

  const f32 top = y + 4.0f;
  const f32 baseline = top + box.ascent;

  for (u32 i = 0; i < box.count; ++i) {
    const tex::Prim &prim = state.doc.texPrims[box.first + i];

    if (prim.kind == tex::Prim::Kind::Text) {
      emitText(state.out, tx + prim.x, baseline + prim.y, prim.text,
               prim.style, state.colors.text);
    } else {
      emitRect(state.out, tx + prim.x, baseline + prim.y, prim.w, prim.h,
               state.colors.text);
    }
  }
}

} // namespace

void layout(Document const &doc, f32 width, Colors const &colors,
            Layout &out, cx::TextBackend* backend) noexcept {
  out.prims.clear();
  out.selectRuns.clear();
  out.height = 0.0f;
  if (width < 1.0f) {
    width = 1.0f;
  }

  cx::StubTextBackend stubBackend;
  LayoutState state{doc, colors, out,
                      backend != nullptr ? *backend : stubBackend};
  f32 y = 0.0f;

  for (size_t bi = 0; bi < doc.blocks.length(); ++bi) {
    const Block &block = doc.blocks[bi];
    const size_t blockRuns = out.selectRuns.length();

    switch (block.kind) {
    case BlockKind::Paragraph: {
      const InlineResult r = layoutInline(state, block.spanFirst,
                                          block.spanCount, 0.0f, y, width,
                                          16.0f, false, false,
                                          colors.text);

      y += r.height + 10.0f;
      break;
    }
    case BlockKind::Heading: {
      const f32 size = headingSize(block.level);

      y += block.level <= 2 ? 4.0f : 2.0f;

      const InlineResult r = layoutInline(state, block.spanFirst,
                                          block.spanCount, 0.0f, y, width,
                                          size, true, false, colors.heading);

      y += r.height;
      if (block.level <= 2) {
        y += 6.0f;
        emitRect(out, 0.0f, y, width, 1.0f, colors.rule);
        y += 1.0f + 8.0f;
      } else {
        y += 6.0f;
      }
      break;
    }
    case BlockKind::Code: {
      const f32 h = layoutCode(state, block, y, width);

      y += h + 12.0f;
      break;
    }
    case BlockKind::Table: {
      const f32 h = layoutTable(state, block, y, width);

      y += h + 12.0f;
      break;
    }
    case BlockKind::List: {
      for (u32 i = 0; i < block.itemCount; ++i) {
        const ListItem &item = doc.items[block.itemFirst + i];
        const f32 indent = 8.0f + static_cast<f32>(item.level) * 18.0f;
        const f32 textX = indent + 20.0f;
        f32 avail = width - textX;

        if (avail < 20.0f) {
          avail = 20.0f;
        }

        const cx::TextStyle markerStyle =
            makeStyle(16.0f, false, false, false);
        const cx::TextMetrics metrics =
            state.backend.metrics(markerStyle);
        const stl::StringView markerText =
            item.number == 0 ? stl::StringView(u8"•") : item.marker;
        const f32 markerX = item.number == 0 ? indent + 4.0f : indent;
        const size_t itemRunStart = state.out.selectRuns.length();
        const InlineResult r = layoutInline(state, item.spanFirst,
                                            item.spanCount, textX, y, avail,
                                            16.0f, false, false, colors.text,
                                            markerText, markerX, markerStyle);
        const f32 baseline = y + (r.hasLine ? r.firstAscent : metrics.ascent);

        emitText(out, markerX, baseline, markerText, markerStyle,
                 colors.text);

        if (state.out.selectRuns.length() > itemRunStart) {
          state.out.selectRuns.mutBack().breakAfter = SelectionBreak::Newline;
        }

        y += r.height + 4.0f;
      }

      y += 6.0f;
      break;
    }
    case BlockKind::Quote: {
      const f32 top = y;
      const InlineResult r = layoutInline(
          state, block.spanFirst, block.spanCount, 14.0f, y, width - 14.0f,
          16.0f, false, false, colors.quoteText);

      emitRect(out, 0.0f, top, 2.0f, r.height, colors.quoteBar);
      y += r.height + 10.0f;
      break;
    }
    case BlockKind::DisplayMath: {
      emitTexBlock(state, block, y, width);
      const TexBox &box = doc.texBoxes[block.math];

      if (!box.source.empty()) {
        SelectionRun run;
        f32 tx = (width - box.width) * 0.5f;

        if (tx < 0.0f) {
          tx = 0.0f;
        }

        run.text = box.source;
        run.x = tx;
        run.baseline = y + 4.0f + box.ascent;
        run.width = box.width;
        run.ascent = box.ascent;
        run.descent = box.descent;
        run.style = makeStyle(18.0f, false, false, false);
        run.atomic = true;
        out.selectRuns.pushBack(run);
      }

      y += box.ascent + box.descent + 12.0f;
      break;
    }
    case BlockKind::Rule: {
      y += 4.0f;
      emitRect(out, 0.0f, y, width, 1.0f, colors.rule);
      y += 1.0f + 8.0f;
      break;
    }
    }

    if (out.selectRuns.length() > blockRuns) {
      out.selectRuns.mutBack().breakAfter = SelectionBreak::Newline;
    }
  }

  // The last block has no following block to separate from: copying a full
  // document must not append a phantom trailing newline.
  if (out.selectRuns.length() > 0) {
    out.selectRuns.mutBack().breakAfter = SelectionBreak::None;
  }

  out.height = y;
}

Colors colorsFromTheme(Theme const& theme) noexcept {
    Colors colors{};

    colors.text = theme.text;
    colors.muted = theme.muted;
    colors.link = theme.link;
    colors.codeBackground = theme.surface;
    colors.codeText = blend(theme.text, theme.surface, 0.16f);
    colors.codeKeyword = rgb(198, 120, 221);
    colors.codeType = rgb(229, 192, 123);
    colors.codeFunction = rgb(97, 175, 239);
    colors.codeString = rgb(152, 195, 121);
    colors.codeNumber = rgb(209, 154, 102);
    colors.codeComment = blend(theme.text, theme.surface, 0.52f);
    colors.codeOperator = blend(theme.text, theme.surface, 0.24f);
    colors.codePunctuation = blend(theme.text, theme.surface, 0.34f);
    colors.rule = theme.divider;
    colors.heading = theme.text;
    colors.quoteBar = theme.divider;
    colors.quoteText = blend(theme.text, theme.muted, 0.5f);
    colors.inlineCodeBackground = blend(theme.surface, theme.text, 0.05f);
    colors.inlineCodeText = blend(theme.text, theme.surface, 0.16f);
    colors.tableHeader = blend(theme.surface, theme.text, 0.06f);
    colors.tableBorder = theme.divider;

    return colors;
}
} // namespace markdown

MarkdownView::MarkdownView() noexcept {
    setPadding(0.0f);
}

MarkdownView::~MarkdownView() = default;

void MarkdownView::setText(stl::StringView value) {
    if (Text() == value) {
        return;
    }

    text_.reset();
    if (!value.empty()) {
        text_.append(value.data(), value.length());
    }

    propChanged();
}

stl::StringView MarkdownView::Text() const noexcept {
    return stl::StringView(text_);
}

void MarkdownView::propChanged() {
    markdown::parse(Text(), doc_, hasContext() ? &textBackend() : nullptr);
    dirty_ = true;
    laidWidth_ = -1.0f;
    hasSelection_ = false;
    selectionStart_ = 0;
    selectionEnd_ = 0;
    invalidate();
}

void MarkdownView::ensureLayout(f32 width) const {
    if (!dirty_ && laidWidth_ == width) {
        return;
    }

    if (laidWidth_ >= 0.0f && laidWidth_ != width) {
        hasSelection_ = false;
        selectionStart_ = 0;
        selectionEnd_ = 0;
    }

    markdown::layout(doc_, width, markdown::colorsFromTheme(theme()), layout_, &textBackend());
    laidWidth_ = width;
    dirty_ = false;
}

f32 MarkdownView::arrangedWidth() const {
    const f32 width = bounds().w - 2.0f * padding();

    return width > 1.0f ? width : laidWidth_;
}

u32 MarkdownView::selectableLength() const {
    ensureLayout(arrangedWidth());

    return selectionTextLength(layout_.selectRuns.data(), layout_.selectRuns.length());
}

u32 MarkdownView::textOffsetAt(Point windowPoint) const {
    ensureLayout(arrangedWidth());

    const Rect box = windowBounds();
    const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

    return selectionHit(textBackend(), layout_.selectRuns.data(), layout_.selectRuns.length(), local);
}

void MarkdownView::wordRangeAt(Point windowPoint, u32& start, u32& end) const {
    ensureLayout(arrangedWidth());

    const Rect box = windowBounds();
    const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

    selectionWordAt(textBackend(), layout_.selectRuns.data(), layout_.selectRuns.length(), local, start, end);
}

void MarkdownView::paragraphRangeAt(Point windowPoint, u32& start, u32& end) const {
    ensureLayout(arrangedWidth());

    const Rect box = windowBounds();
    const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

    selectionParagraphAt(layout_.selectRuns.data(), layout_.selectRuns.length(), local, start, end);
}

bool MarkdownView::hasSelection() const noexcept { return hasSelection_; }

u32 MarkdownView::selectionStart() const noexcept { return selectionStart_; }

u32 MarkdownView::selectionEnd() const noexcept { return selectionEnd_; }

void MarkdownView::setSelection(u32 start, u32 end) {
    ensureLayout(arrangedWidth());

    const u32 length = selectionTextLength(layout_.selectRuns.data(), layout_.selectRuns.length());

    if (start > length) {
        start = length;
    }
    if (end > length) {
        end = length;
    }
    if (start > end) {
        const u32 swap = start;
        start = end;
        end = swap;
    }

    const bool selected = start != end;

    if (selected == hasSelection_ && selectionStart_ == start && selectionEnd_ == end) {
        return;
    }

    hasSelection_ = selected;
    selectionStart_ = start;
    selectionEnd_ = end;
    invalidate();
}

void MarkdownView::clearSelection() {
    if (!hasSelection_ && selectionStart_ == 0 && selectionEnd_ == 0) {
        return;
    }

    hasSelection_ = false;
    selectionStart_ = 0;
    selectionEnd_ = 0;
    invalidate();
}

void MarkdownView::appendSelectedText(stl::Buffer& out) const {
    if (!hasSelection_) {
        return;
    }

    ensureLayout(arrangedWidth());
    selectionAppend(layout_.selectRuns.data(), layout_.selectRuns.length(), selectionStart_, selectionEnd_, out);
}

Size MarkdownView::measureContent(Constraints constraints) const {
    const f32 width = constraints.unboundedWidth() ? 600.0f : constraints.maxWidth;

    ensureLayout(width);

    return clampSize(Size{width, layout_.height}, constraints);
}

void MarkdownView::arrangeContent(Rect content) {
    ensureLayout(content.w > 1.0f ? content.w : 1.0f);
}

void MarkdownView::paint(DrawList& out) const {
    if (doc_.blocks.empty()) {
        return;
    }

    const Rect box = bounds();

    ensureLayout(box.w);

    // Backgrounds first, then the selection tint, then the glyphs: a code
    // block's rounded background must not cover the highlight of a selection
    // inside it.
    for (size_t i = 0; i < layout_.prims.length(); ++i) {
        const markdown::Prim& prim = layout_.prims[i];

        if (prim.kind == markdown::Prim::Kind::Rect) {
            out.rect(Rect{box.x + prim.x, box.y + prim.y, prim.w, prim.h}, prim.color);
        } else if (prim.kind == markdown::Prim::Kind::Round) {
            out.round(Rect{box.x + prim.x, box.y + prim.y, prim.w, prim.h}, prim.radius, prim.color);
        }
    }

    if (hasSelection_) {
        selectionPaint(out, textBackend(), layout_.selectRuns.data(), layout_.selectRuns.length(), selectionStart_, selectionEnd_, Point{box.x, box.y}, theme().selection);
    }

    for (size_t i = 0; i < layout_.prims.length(); ++i) {
        const markdown::Prim& prim = layout_.prims[i];

        if (prim.kind == markdown::Prim::Kind::Text) {
            out.text(Point{box.x + prim.x, box.y + prim.y}, prim.text, prim.color, prim.style);
        }
    }
}

char const* MarkdownView::viewKind() const noexcept {
    return "markdown";
}

void MarkdownView::dumpProps(stl::Buffer& out) const {
    dumpTextProp(out, u8"text", Text());
}

void MarkdownView::a11yName(stl::Buffer& out) const {
    const stl::StringView text = Text();

    out.append(text.data(), text.length());
}

} // namespace cx
