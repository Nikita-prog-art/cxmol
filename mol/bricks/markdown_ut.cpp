#include <mol/bricks/markdown.h>

#include <mol/bricks/theme.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
cx::markdown::Colors testColors() {
  cx::markdown::Colors c{};

  c.text = cx::rgb(240, 240, 240);
  c.muted = cx::rgb(160, 160, 160);
  c.link = cx::rgb(1, 2, 3);
  c.codeBackground = cx::rgb(40, 40, 40);
  c.codeText = cx::rgb(200, 200, 200);
  c.codeKeyword = cx::rgb(198, 120, 221);
  c.codeType = cx::rgb(229, 192, 123);
  c.codeFunction = cx::rgb(97, 175, 239);
  c.codeString = cx::rgb(152, 195, 121);
  c.codeNumber = cx::rgb(209, 154, 102);
  c.codeComment = cx::rgb(120, 126, 136);
  c.codeOperator = cx::rgb(180, 180, 180);
  c.codePunctuation = cx::rgb(170, 170, 170);
  c.tableHeader = cx::rgb(36, 36, 38);
  c.tableBorder = cx::rgb(70, 70, 70);
  c.rule = cx::rgb(70, 70, 70);
  c.heading = cx::rgb(255, 255, 255);
  c.quoteBar = cx::rgb(90, 90, 90);
  c.quoteText = cx::rgb(180, 180, 180);
  c.inlineCodeBackground = cx::rgb(50, 50, 50);
  c.inlineCodeText = cx::rgb(210, 210, 210);

  return c;
}

bool sameColor(cx::Color a, cx::Color b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

const cx::markdown::Prim *findText(const cx::markdown::Layout &layout, StringView text) {
  for (size_t i = 0; i < layout.prims.length(); ++i) {
    const cx::markdown::Prim &prim = layout.prims[i];

    if (prim.kind == cx::markdown::Prim::Kind::Text && prim.text == text) {
      return &prim;
    }
  }

  return nullptr;
}

size_t countKind(const cx::markdown::Layout &layout, cx::markdown::Prim::Kind kind) {
  size_t count = 0;

  for (size_t i = 0; i < layout.prims.length(); ++i) {
    if (layout.prims[i].kind == kind) {
      ++count;
    }
  }

  return count;
}

size_t countBlock(const cx::markdown::Document &doc, cx::markdown::BlockKind kind) {
  size_t count = 0;

  for (size_t i = 0; i < doc.blocks.length(); ++i) {
    if (doc.blocks[i].kind == kind) {
      ++count;
    }
  }

  return count;
}
} // namespace

STD_TEST_SUITE(ChatMarkdown) {
  STD_TEST(InlineStylesBecomeStyledPrims) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"plain **bold** *italic* `code` [link](https://example.com)"),
        doc);

    const cx::markdown::Span *bold = nullptr;
    const cx::markdown::Span *italic = nullptr;
    const cx::markdown::Span *code = nullptr;
    const cx::markdown::Span *link = nullptr;

    for (size_t i = 0; i < doc.spans.length(); ++i) {
      const cx::markdown::Span &span = doc.spans[i];

      if (span.text == StringView(u8"bold")) {
        bold = &span;
      } else if (span.text == StringView(u8"italic")) {
        italic = &span;
      } else if (span.text == StringView(u8"code")) {
        code = &span;
      } else if (span.text == StringView(u8"link")) {
        link = &span;
      }
    }

    STD_INSIST(bold != nullptr && bold->bold);
    STD_INSIST(italic != nullptr && italic->italic);
    STD_INSIST(code != nullptr && code->kind == cx::markdown::SpanKind::Code);
    STD_INSIST(link != nullptr && link->link);
    STD_INSIST(link->url == StringView("https://example.com"));

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 600.0f, colors, layout);

    const cx::markdown::Prim *boldPrim = findText(layout, StringView(u8"bold"));
    const cx::markdown::Prim *italicPrim = findText(layout, StringView(u8"italic"));
    const cx::markdown::Prim *codePrim = findText(layout, StringView(u8"code"));
    const cx::markdown::Prim *linkPrim = findText(layout, StringView(u8"link"));

    STD_INSIST(boldPrim != nullptr && boldPrim->style.weight == 700.0f);
    STD_INSIST(italicPrim != nullptr && italicPrim->style.italic);
    STD_INSIST(codePrim != nullptr &&
               codePrim->style.family == cx::FontFamily::Mono);
    STD_INSIST(linkPrim != nullptr && sameColor(linkPrim->color, colors.link));
    STD_INSIST(countKind(layout, cx::markdown::Prim::Kind::Round) >= 1);
  }

  STD_TEST(HeadingsListsAndRulesHaveTheirBlocks) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"# Title\n\nSome text\n\n- one\n- two\n\n1. first\n2. "
                   u8"second\n\n---"),
        doc);

    STD_INSIST(countBlock(doc, cx::markdown::BlockKind::Heading) == 1);
    STD_INSIST(countBlock(doc, cx::markdown::BlockKind::Paragraph) == 1);
    STD_INSIST(countBlock(doc, cx::markdown::BlockKind::List) == 1);
    STD_INSIST(doc.items.length() == 4);
    STD_INSIST(countBlock(doc, cx::markdown::BlockKind::Rule) == 1);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::Heading);
    STD_INSIST(doc.blocks[0].level == 1);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 500.0f, colors, layout);

    const cx::markdown::Prim *title = findText(layout, StringView(u8"Title"));

    STD_INSIST(title != nullptr);
    STD_INSIST(title->style.weight == 700.0f);
    STD_INSIST(title->style.size > 16.0f);
    STD_INSIST(findText(layout, StringView(u8"one")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"two")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"first")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"second")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"1.")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"2.")) != nullptr);

    size_t bullets = 0;
    size_t rules = 0;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const cx::markdown::Prim &prim = layout.prims[i];

      if (prim.kind == cx::markdown::Prim::Kind::Text &&
          prim.text == StringView(u8"\xE2\x80\xA2")) {
        ++bullets;
      }
      if (prim.kind == cx::markdown::Prim::Kind::Rect && prim.w == 500.0f) {
        ++rules;
      }
    }

    STD_INSIST(bullets == 2);
    STD_INSIST(rules >= 1);
  }

  STD_TEST(CodeBlockDrawsACardWithMonospaceLines) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"```cpp\nint a = 1;\nlong b = 2;\n```"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::Code);
    STD_INSIST(doc.blocks[0].language == StringView(u8"cpp"));

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 480.0f, colors, layout);

    const cx::markdown::Prim *line0 = findText(layout, StringView(u8"int"));
    const cx::markdown::Prim *line1 = findText(layout, StringView(u8"long"));
    const cx::markdown::Prim *first = findText(layout, StringView(u8"1"));

    STD_INSIST(line0 != nullptr && line1 != nullptr);
    STD_INSIST(first != nullptr);
    STD_INSIST(line0->style.family == cx::FontFamily::Mono);
    STD_INSIST(line1->y > line0->y);
    STD_INSIST(countKind(layout, cx::markdown::Prim::Kind::Round) >= 1);

    // The readable line text still comes back whole from selection runs.
    bool firstLine = false;
    bool secondLine = false;

    for (size_t i = 0; i < layout.selectRuns.length(); ++i) {
      if (layout.selectRuns[i].text == StringView(u8"int a = 1;")) {
        firstLine = true;
      }
      if (layout.selectRuns[i].text == StringView(u8"long b = 2;")) {
        secondLine = true;
      }
    }

    STD_INSIST(firstLine && secondLine);

    bool card = false;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const cx::markdown::Prim &prim = layout.prims[i];

      if (prim.kind == cx::markdown::Prim::Kind::Round && prim.w == 480.0f &&
          prim.h > 30.0f && sameColor(prim.color, colors.codeBackground)) {
        card = true;
      }
    }

    STD_INSIST(card);
  }

  STD_TEST(KnownLanguageGetsKeywordTypeStringNumberCommentColors) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"```cpp\nint answer = 42; // note\nconst char* s = "
                   u8"\"hi\";\n```"),
        doc);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 520.0f, colors, layout);

    const cx::markdown::Prim *type = findText(layout, StringView(u8"int"));
    const cx::markdown::Prim *number = findText(layout, StringView(u8"42"));
    const cx::markdown::Prim *constant =
        findText(layout, StringView(u8"const"));
    const cx::markdown::Prim *comment =
        findText(layout, StringView(u8"// note"));
    const cx::markdown::Prim *string =
        findText(layout, StringView(u8"\"hi\""));

    STD_INSIST(type != nullptr && sameColor(type->color, colors.codeType));
    STD_INSIST(number != nullptr &&
               sameColor(number->color, colors.codeNumber));
    STD_INSIST(constant != nullptr &&
               sameColor(constant->color, colors.codeKeyword));
    STD_INSIST(comment != nullptr &&
               sameColor(comment->color, colors.codeComment));
    STD_INSIST(string != nullptr &&
               sameColor(string->color, colors.codeString));
  }

  STD_TEST(UnknownLanguageFallsBackToGenericHighlighting) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"```weirdlang\nfoo = 42; // tail\n\"str\"\n```"), doc);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 420.0f, colors, layout);

    const cx::markdown::Prim *number = findText(layout, StringView(u8"42"));
    const cx::markdown::Prim *comment =
        findText(layout, StringView(u8"// tail"));
    const cx::markdown::Prim *string =
        findText(layout, StringView(u8"\"str\""));
    const cx::markdown::Prim *plain = findText(layout, StringView(u8"foo "));

    STD_INSIST(number != nullptr &&
               sameColor(number->color, colors.codeNumber));
    STD_INSIST(comment != nullptr &&
               sameColor(comment->color, colors.codeComment));
    STD_INSIST(string != nullptr &&
               sameColor(string->color, colors.codeString));
    STD_INSIST(plain != nullptr && sameColor(plain->color, colors.codeText));
  }

  STD_TEST(PipeTablesParseCellsAlignmentsAndDemoStyleRules) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"| Name | Value |\n| :--- | ---: |\n| alpha | 1 |\n| "
                   u8"beta | 22 |"),
        doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::Table);
    STD_INSIST(doc.blocks[0].columnCount == 2);
    STD_INSIST(doc.blocks[0].rowCount == 3);
    STD_INSIST(doc.tableRows.length() == 3);
    STD_INSIST(doc.tableCells.length() == 6);
    STD_INSIST(doc.tableCells[0].align ==
               cx::markdown::TableAlign::Left);
    STD_INSIST(doc.tableCells[1].align ==
               cx::markdown::TableAlign::Right);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 420.0f, colors, layout);

    const cx::markdown::Prim *name = findText(layout, StringView(u8"Name"));
    const cx::markdown::Prim *value = findText(layout, StringView(u8"Value"));
    const cx::markdown::Prim *alpha = findText(layout, StringView(u8"alpha"));
    const cx::markdown::Prim *one = findText(layout, StringView(u8"1"));
    const cx::markdown::Prim *beta = findText(layout, StringView(u8"beta"));
    const cx::markdown::Prim *twentytwo = findText(layout, StringView(u8"22"));

    STD_INSIST(name != nullptr && value != nullptr);
    STD_INSIST(alpha != nullptr && one != nullptr);
    STD_INSIST(beta != nullptr && twentytwo != nullptr);
    STD_INSIST(alpha->x < one->x);
    STD_INSIST(beta->y > alpha->y);
    STD_INSIST(twentytwo->y > one->y);
    // The demo table is borderless: only horizontal row rules, no vertical grid.
    size_t rules = 0;
    size_t verticals = 0;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const cx::markdown::Prim &prim = layout.prims[i];

      if (prim.kind == cx::markdown::Prim::Kind::Rect &&
          sameColor(prim.color, colors.tableBorder)) {
        if (prim.h == 1.0f) {
          ++rules;
        }
        if (prim.w == 1.0f) {
          ++verticals;
        }
      }
    }

    STD_INSIST(rules == 3);
    STD_INSIST(verticals == 0);
  }

  STD_TEST(TableInterruptsAParagraphWithoutABlankLine) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"intro\n| a | b |\n|---|---|\n| 1 | 2 |"), doc);

    STD_INSIST(doc.blocks.length() == 2);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::Paragraph);
    STD_INSIST(doc.blocks[1].kind == cx::markdown::BlockKind::Table);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 320.0f, colors, layout);
    STD_INSIST(findText(layout, StringView(u8"intro")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"a")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"2")) != nullptr);
  }

  STD_TEST(SelectingTableCopiesCellsAndRows) {
    cx::setBricksTextBackend(nullptr);

    cx::MarkdownView *view = new cx::MarkdownView();

    view->setText(StringView(u8"| Name | Value |\n| :--- | ---: |\n| alpha "
                             u8"| 1 |\n| beta | 22 |"));
    view->arrange(cx::Rect{0.0f, 0.0f, 420.0f, 300.0f});
    view->setSelection(0u, view->selectableLength());

    stl::Buffer copied;

    view->appendSelectedText(copied);
    STD_INSIST(StringView(copied) ==
               StringView(u8"Name Value\nalpha 1\nbeta 22"));
    delete view;
  }

  STD_TEST(QuoteDrawsABarAndUsesQuoteColors) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(StringView(u8"> quoted **text**"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::Quote);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 400.0f, colors, layout);

    const cx::markdown::Prim *quoted = findText(layout, StringView(u8"quoted"));
    const cx::markdown::Prim *text = findText(layout, StringView(u8"text"));

    STD_INSIST(quoted != nullptr);
    STD_INSIST(text != nullptr);
    STD_INSIST(sameColor(quoted->color, colors.quoteText));
    STD_INSIST(text->style.weight == 700.0f);
    STD_INSIST(sameColor(text->color, colors.quoteText));

    bool bar = false;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const cx::markdown::Prim &prim = layout.prims[i];

      if (prim.kind == cx::markdown::Prim::Kind::Rect && prim.w == 2.0f &&
          prim.h > 4.0f && sameColor(prim.color, colors.quoteBar)) {
        bar = true;
      }
    }

    STD_INSIST(bar);
  }

  STD_TEST(DisplayMathRendersAndUnsupportedFallsBackToSource) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"$$\\frac{1}{2}$$\n\n$$\\nope{x}$$"), doc);

    STD_INSIST(doc.blocks.length() == 2);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::DisplayMath);
    STD_INSIST(doc.blocks[1].kind == cx::markdown::BlockKind::Paragraph);
    STD_INSIST(doc.texBoxes.length() == 1);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 500.0f, colors, layout);

    STD_INSIST(findText(layout, StringView(u8"1")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"2")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"$$\\nope{x}$$")) != nullptr);
    STD_INSIST(countKind(layout, cx::markdown::Prim::Kind::Rect) >= 1);
  }

  STD_TEST(InlineMathUsesSmallerScriptsAndFallsBack) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(StringView(u8"value $x^2$ and $\\nope$"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.texBoxes.length() == 1);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 500.0f, colors, layout);

    const cx::markdown::Prim *sup = findText(layout, StringView(u8"2"));

    STD_INSIST(sup != nullptr);
    STD_INSIST(sup->style.size < 16.0f);
    STD_INSIST(findText(layout, StringView(u8"$\\nope$")) != nullptr);
  }

  STD_TEST(AlignedMathColumnsLineUpThroughMarkdown) {
    cx::setBricksTextBackend(nullptr);

    cx::markdown::Document doc;
    cx::markdown::parse(
        StringView(u8"$$\n\\begin{aligned} x &= y \\\\ aa &= b \\end{aligned}\n$$"),
        doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == cx::markdown::BlockKind::DisplayMath);

    const cx::markdown::Colors colors = testColors();
    cx::markdown::Layout layout;

    cx::markdown::layout(doc, 500.0f, colors, layout);

    const cx::markdown::Prim *eq0 = nullptr;
    const cx::markdown::Prim *eq1 = nullptr;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const cx::markdown::Prim &prim = layout.prims[i];

      if (prim.kind == cx::markdown::Prim::Kind::Text &&
          prim.text == StringView(u8"=")) {
        if (eq0 == nullptr) {
          eq0 = &prim;
        } else {
          eq1 = &prim;
        }
      }
    }

    STD_INSIST(eq0 != nullptr && eq1 != nullptr);
    STD_INSIST(eq0->x == eq1->x);
  }

  STD_TEST(ViewOwnsItsTextAndPaintsAtItsBounds) {
    cx::setBricksTextBackend(nullptr);

    cx::Pool pool;
    cx::ViewRoot root;
    auto *view = root.make<cx::MarkdownView>();

    {
      stl::Buffer scratch;
      const stl::StringView source(u8"# Title\n\n**owned** answer");

      scratch.append(source.data(), source.length());

      view->setText(stl::StringView(scratch));
      scratch.reset();
      scratch.append(u8"xxxxxxxxxxxxxxxxxxxx", 20);
    }

    view->arrange(cx::Rect{10.0f, 20.0f, 400.0f, 200.0f});

    cx::DrawList out;

    view->paint(out);

    const cx::DrawCommand *title = nullptr;
    const cx::DrawCommand *owned = nullptr;

    for (size_t i = 0; i < out.size(); ++i) {
      const cx::DrawCommand &command = out.commands()[i];

      if (command.kind == cx::DrawCommandKind::Text &&
          command.text == stl::StringView(u8"Title")) {
        title = &command;
      }
      if (command.kind == cx::DrawCommandKind::Text &&
          command.text == stl::StringView(u8"owned")) {
        owned = &command;
      }
    }

    STD_INSIST(title != nullptr);
    STD_INSIST(owned != nullptr);
    STD_INSIST(owned->style.weight == 700.0f);
    STD_INSIST(title->point.x >= 10.0f);
    STD_INSIST(title->point.y > 20.0f);
    STD_INSIST(view->Text() == stl::StringView(u8"# Title\n\n**owned** answer"));

    stl::Buffer dump;

    view->dumpProps(dump);
    STD_INSIST(stl::StringView(dump).search(u8"text=\"# Title") != nullptr);
    STD_INSIST(stl::StringView(view->viewKind()) == stl::StringView("markdown"));
  }

  STD_TEST(SelectsVisibleTextWithRawTexFormulas) {
    cx::setBricksTextBackend(nullptr);

    cx::MarkdownView* view = new cx::MarkdownView();
    view->setText(StringView(u8"# Title\n\n**bold** and `code`\n\n"
                             u8"Inline $E=mc^2$ formula.\n\n"
                             u8"$$\\frac{1}{2}$$\n\n"
                             u8"```\nline one\nline two\n```"));
    view->arrange(cx::Rect{10.0f, 20.0f, 400.0f, 400.0f});

    const u32 length = view->selectableLength();
    const StringView expected = StringView(
        u8"Title\nbold and code\nInline $E=mc^2$ formula.\n"
        u8"$$\\frac{1}{2}$$\nline one\nline two");

    STD_INSIST(length == expected.length());
    STD_INSIST(view->textOffsetAt(cx::Point{10.0f, 20.0f}) == 0u);
    STD_INSIST(view->textOffsetAt(cx::Point{400.0f, 400.0f}) == length);

    // A formula is one atomic run: selecting inside it copies the raw source.
    const u32 formulaAt = static_cast<u32>(StringView(u8"Title\nbold and code\nInline ")
                                                .length());
    const u32 formulaLength = static_cast<u32>(StringView(u8"$E=mc^2$").length());
    u32 start = 0;
    u32 end = 0;

    view->setSelection(formulaAt, formulaAt + formulaLength);
    STD_INSIST(view->hasSelection());

    stl::Buffer formula;
    view->appendSelectedText(formula);
    STD_INSIST(StringView(formula) == StringView(u8"$E=mc^2$"));

    view->setSelection(0u, length);

    stl::Buffer copied;
    view->appendSelectedText(copied);
    STD_INSIST(StringView(copied) == expected);

    cx::DrawList list;
    view->paint(list);

    bool highlight = false;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list.commands()[i].kind == cx::DrawCommandKind::Rect) {
            highlight = true;
        }
    }
    STD_INSIST(highlight);

    // Double-click geometry: a word inside a paragraph and an atomic formula.
    cx::markdown::Document doc;
    cx::markdown::parse(view->Text(), doc);
    cx::markdown::Layout laid;
    cx::markdown::layout(doc, 400.0f, testColors(), laid);

    const cx::SelectionRun *boldRun = nullptr;
    const cx::SelectionRun *mathRun = nullptr;

    for (size_t i = 0; i < laid.selectRuns.length(); ++i) {
        const cx::SelectionRun &run = laid.selectRuns[i];

        if (!run.atomic && run.text == StringView(u8"bold")) {
            boldRun = &run;
        }
        if (run.atomic && run.text == StringView(u8"$E=mc^2$")) {
            mathRun = &run;
        }
    }

    STD_INSIST(boldRun != nullptr);
    STD_INSIST(mathRun != nullptr);

    const cx::Point boldPoint{10.0f + boldRun->x + boldRun->width * 0.5f,
                              20.0f + boldRun->baseline - boldRun->ascent * 0.5f};
    view->wordRangeAt(boldPoint, start, end);
    view->setSelection(start, end);
    stl::Buffer bold;
    view->appendSelectedText(bold);
    STD_INSIST(StringView(bold) == StringView(u8"bold"));

    const cx::Point mathPoint{10.0f + mathRun->x + mathRun->width * 0.5f,
                              20.0f + mathRun->baseline - mathRun->ascent * 0.5f};
    view->wordRangeAt(mathPoint, start, end);
    STD_INSIST(start == formulaAt && end == formulaAt + formulaLength);

    view->paragraphRangeAt(boldPoint, start, end);
    view->setSelection(start, end);
    stl::Buffer line;
    view->appendSelectedText(line);
    STD_INSIST(StringView(line) == StringView(u8"bold and code"));

    view->setSelection(0u, 0u);
    STD_INSIST(!view->hasSelection());

    delete view;
  }
}
