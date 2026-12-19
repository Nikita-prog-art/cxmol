#pragma once

// Lexical highlighting for Markdown fenced code blocks. The tokenizer is
// deliberately self-contained: it needs no grammar files and never allocates
// outside the caller's Vector, so an unknown language can always fall back to
// generic comments/strings/numbers highlighting.

#include <std/str/view.h>
#include <std/lib/vector.h>
#include <std/sys/types.h>

namespace cx {
namespace markdown {

enum class SyntaxKind : u8 {
  Plain,
  Keyword,
  Type,
  Function,
  String,
  Number,
  Comment,
  Operator,
  Punctuation,
};

struct SyntaxToken {
  u32 start = 0;
  u32 end = 0;
  SyntaxKind kind = SyntaxKind::Plain;
};

// Tokenizes `code` for the fence info string `language` (the first word is the
// language; an empty or unknown name uses the generic fallback). Tokens are
// sorted and non-overlapping; whitespace and uncoloured text stay Plain.
void tokenizeCode(stl::StringView code, stl::StringView language,
                  stl::Vector<SyntaxToken> &out) noexcept;

} // namespace markdown
} // namespace cx
