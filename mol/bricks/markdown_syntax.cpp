#include <mol/bricks/markdown_syntax.h>

namespace cx {
namespace markdown {

namespace {
enum class Family : u8 {
  Generic,
  Cpp,
  Python,
  Rust,
  JavaScript,
  Go,
  Java,
  CSharp,
  Json,
  Yaml,
  Bash,
  Sql,
  Markup,
  Css,
  Ruby,
  Lua,
  Php,
  Swift,
  Kotlin,
};

constexpr const char *kKeywords[] = {
    "if",      "else",      "elif",     "for",       "foreach",  "while",
    "do",      "switch",    "case",     "default",   "break",    "continue",
    "return",  "goto",      "try",      "catch",     "finally",  "throw",
    "new",     "delete",    "class",    "struct",    "enum",     "union",
    "namespace", "using",   "template", "typename",  "typedef",  "public",
    "private", "protected", "virtual",  "override",  "const",    "constexpr",
    "static",  "extern",    "inline",   "volatile",  "mutable",  "friend",
    "operator", "this",     "sizeof",   "alignof",   "auto",     "true",
    "false",   "nullptr",   "null",     "nil",       "None",     "True",
    "False",   "let",       "var",      "fn",        "func",     "function",
    "async",   "await",     "yield",    "import",    "from",     "export",
    "as",      "in",        "is",       "and",       "or",       "not",
    "match",   "loop",      "trait",    "impl",      "pub",      "mod",
    "use",     "crate",     "self",     "Self",      "super",    "where",
    "type",    "interface", "package",  "extends",   "implements", "throws",
    "instanceof", "echo",   "require",  "include",   "define",   "range",
    "defer",   "chan",      "select",   "go",        "map",      "make",
    "append",  "copy",      "len",      "cap",       "panic",    "recover",
    "lambda",  "with",      "assert",   "pass",      "raise",    "global",
    "nonlocal", "del",      "end",      "module",    "attr_accessor",
    "local",   "then",      "elseif",   "fi",        "done",     "esac",
    "function", "export",   "local",    "readonly",  "source",   "alias",
    "unset",   "cd",        "exit",     "test",      "val",      "when",
    "object",  "companion", "data",     "sealed",    "guard",    "protocol",
    "extension", "associatedtype", "ref", "out",     "params",   "mut",
    "move",    "dyn",       "select",   "distinct",  "union",    "all",
    "join",    "left",      "right",    "inner",     "outer",    "on",
    "group",   "by",        "order",    "having",    "limit",    "offset",
    "insert",  "into",      "values",   "update",    "set",      "create",
    "alter",   "drop",      "table",    "index",     "view",     "primary",
    "key",     "foreign",   "references", "constraint", "between", "exists",
    "like",    "foreach",   "endforeach", "endif",   "print",    "puts",
};

constexpr const char *kTypes[] = {
    "void",      "bool",      "boolean",  "char",      "short",     "int",
    "long",      "float",     "double",   "signed",    "unsigned",  "size_t",
    "ssize_t",   "ptrdiff_t", "int8_t",   "int16_t",   "int32_t",   "int64_t",
    "uint8_t",   "uint16_t",  "uint32_t", "uint64_t",  "uintptr_t", "intptr_t",
    "string",    "String",    "str",      "usize",     "isize",     "i8",
    "i16",       "i32",       "i64",      "i128",      "u8",        "u16",
    "u32",       "u64",       "u128",     "f32",       "f64",       "number",
    "any",       "unknown",   "never",    "Vec",       "Option",    "Result",
    "Box",       "List",      "Dict",     "Map",       "Set",       "Array",
    "Object",    "char8_t",   "char16_t", "char32_t",  "wchar_t",
};

bool isAsciiAlpha(u8 c) noexcept {
  return (c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z');
}

bool isAsciiDigit(u8 c) noexcept { return c >= u8'0' && c <= u8'9'; }

bool isSpaceByte(u8 c) noexcept {
  return c == u8' ' || c == u8'\t' || c == u8'\n' || c == u8'\r';
}

u8 asciiLower(u8 c) noexcept {
  return c >= u8'A' && c <= u8'Z' ? static_cast<u8>(c - u8'A' + u8'a') : c;
}

bool equalsIgnoreCase(stl::StringView word, const char *lowerText) noexcept {
  const stl::StringView other(lowerText);

  if (word.length() != other.length()) {
    return false;
  }

  for (size_t i = 0; i < word.length(); ++i) {
    if (asciiLower(word[i]) != asciiLower(other[i])) {
      return false;
    }
  }

  return true;
}

template <size_t N>
bool inList(const char *const (&list)[N], stl::StringView word,
            bool ignoreCase) noexcept {
  for (size_t i = 0; i < N; ++i) {
    const stl::StringView candidate(list[i]);

    if (candidate == word) {
      return true;
    }
    if (ignoreCase && equalsIgnoreCase(word, list[i])) {
      return true;
    }
  }

  return false;
}

Family familyFor(stl::StringView language) noexcept {
  size_t end = 0;

  while (end < language.length()) {
    const u8 c = language[end];
    if (c == u8' ' || c == u8'\t' || c == u8'{' || c == u8',') {
      break;
    }
    ++end;
  }

  const stl::StringView name(language.data(), end);

  if (name.empty()) {
    return Family::Generic;
  }

  auto is = [&](const char *text) { return equalsIgnoreCase(name, text); };

  if (is("cpp") || is("c++") || is("cplusplus") || is("cc") || is("cxx") ||
      is("hpp") || is("hxx") || is("c") || is("h") || is("m") ||
      is("objc") || is("objectivec") || is("protobuf")) {
    return Family::Cpp;
  }
  if (is("python") || is("py") || is("python3")) {
    return Family::Python;
  }
  if (is("rust") || is("rs")) {
    return Family::Rust;
  }
  if (is("javascript") || is("js") || is("jsx") || is("mjs") || is("cjs") ||
      is("typescript") || is("ts") || is("tsx")) {
    return Family::JavaScript;
  }
  if (is("go") || is("golang")) {
    return Family::Go;
  }
  if (is("java") || is("scala")) {
    return Family::Java;
  }
  if (is("csharp") || is("c#") || is("cs")) {
    return Family::CSharp;
  }
  if (is("json") || is("jsonc") || is("json5")) {
    return Family::Json;
  }
  if (is("yaml") || is("yml")) {
    return Family::Yaml;
  }
  if (is("bash") || is("sh") || is("shell") || is("zsh") ||
      is("console") || is("dockerfile") || is("makefile") ||
      is("powershell") || is("perl")) {
    return Family::Bash;
  }
  if (is("sql")) {
    return Family::Sql;
  }
  if (is("html") || is("htm") || is("xml") || is("svg") || is("xhtml")) {
    return Family::Markup;
  }
  if (is("css") || is("scss") || is("sass") || is("less")) {
    return Family::Css;
  }
  if (is("ruby") || is("rb")) {
    return Family::Ruby;
  }
  if (is("lua")) {
    return Family::Lua;
  }
  if (is("php")) {
    return Family::Php;
  }
  if (is("swift")) {
    return Family::Swift;
  }
  if (is("kotlin") || is("kt") || is("kts")) {
    return Family::Kotlin;
  }
  if (is("dart")) {
    return Family::Java;
  }

  return Family::Generic;
}

bool isIdentStart(u8 c) noexcept {
  return isAsciiAlpha(c) || c == u8'_' || c >= 0x80;
}

bool isIdentContinue(u8 c) noexcept {
  return isIdentStart(c) || isAsciiDigit(c);
}

[[maybe_unused]] bool hasSlashLineComment(Family family) noexcept {
  switch (family) {
  case Family::Cpp:
  case Family::Rust:
  case Family::JavaScript:
  case Family::Go:
  case Family::Java:
  case Family::CSharp:
  case Family::Json:
  case Family::Css:
  case Family::Php:
  case Family::Swift:
  case Family::Kotlin:
  case Family::Generic:
    return true;
  default:
    return false;
  }
}

[[maybe_unused]] bool hasSlashBlockComment(Family family) noexcept {
  switch (family) {
  case Family::Cpp:
  case Family::Rust:
  case Family::JavaScript:
  case Family::Go:
  case Family::Java:
  case Family::CSharp:
  case Family::Json:
  case Family::Sql:
  case Family::Css:
  case Family::Php:
  case Family::Swift:
  case Family::Kotlin:
  case Family::Generic:
    return true;
  default:
    return false;
  }
}

bool hasHashComment(Family family) noexcept {
  switch (family) {
  case Family::Python:
  case Family::Yaml:
  case Family::Bash:
  case Family::Ruby:
  case Family::Php:
  case Family::Generic:
    return true;
  default:
    return false;
  }
}

bool hasDashComment(Family family) noexcept {
  return family == Family::Sql || family == Family::Lua;
}

bool hasBacktickString(Family family) noexcept {
  switch (family) {
  case Family::JavaScript:
  case Family::Go:
  case Family::Bash:
  case Family::Generic:
    return true;
  default:
    return false;
  }
}

bool hasSingleQuoteString(Family family) noexcept {
  return family != Family::Json && family != Family::Markup;
}

bool caseInsensitiveKeywords(Family family) noexcept {
  return family == Family::Sql;
}

bool isKeyword(Family family, stl::StringView word) noexcept {
  if (family == Family::Generic || family == Family::Markup) {
    return false;
  }

  if (family == Family::Json) {
    return equalsIgnoreCase(word, "true") || equalsIgnoreCase(word, "false") ||
           equalsIgnoreCase(word, "null");
  }

  if (family == Family::Yaml) {
    return equalsIgnoreCase(word, "true") || equalsIgnoreCase(word, "false") ||
           equalsIgnoreCase(word, "null") || equalsIgnoreCase(word, "yes") ||
           equalsIgnoreCase(word, "no") || equalsIgnoreCase(word, "on") ||
           equalsIgnoreCase(word, "off");
  }

  return inList(kKeywords, word, caseInsensitiveKeywords(family));
}

bool isType(Family family, stl::StringView word) noexcept {
  if (family == Family::Generic || family == Family::Markup ||
      family == Family::Json || family == Family::Yaml) {
    return false;
  }

  return inList(kTypes, word, caseInsensitiveKeywords(family));
}

void addToken(stl::Vector<SyntaxToken> &out, u32 start, u32 end,
              SyntaxKind kind) noexcept {
  if (end <= start || kind == SyntaxKind::Plain) {
    return;
  }

  SyntaxToken token;

  token.start = start;
  token.end = end;
  token.kind = kind;
  out.pushBack(token);
}

u32 scanQuoted(stl::StringView code, u32 at, u8 quote, bool allowNewline,
               bool triple) noexcept {
  const u32 len = static_cast<u32>(code.length());
  u32 i = at + (triple ? 3u : 1u);

  while (i < len) {
    const u8 c = code[i];

    if (triple) {
      if (c == quote && i + 2 < len && code[i + 1] == quote &&
          code[i + 2] == quote) {
        return i + 3;
      }
      ++i;
      continue;
    }

    if (c == u8'\\' && i + 1 < len) {
      i += 2;
      continue;
    }
    if (c == quote) {
      return i + 1;
    }
    if (!allowNewline && (c == u8'\n' || c == u8'\r')) {
      return i;
    }
    ++i;
  }

  return len;
}

u32 scanLineComment(stl::StringView code, u32 at) noexcept {
  const u32 len = static_cast<u32>(code.length());
  u32 i = at;

  while (i < len && code[i] != u8'\n' && code[i] != u8'\r') {
    ++i;
  }

  return i;
}

u32 scanBlockComment(stl::StringView code, u32 at) noexcept {
  const u32 len = static_cast<u32>(code.length());
  u32 i = at + 2;

  while (i + 1 < len) {
    if (code[i] == u8'*' && code[i + 1] == u8'/') {
      return i + 2;
    }
    ++i;
  }

  return len;
}

bool atLineStart(stl::StringView code, u32 at) noexcept {
  u32 i = at;

  while (i > 0) {
    const u8 c = code[i - 1];

    if (c == u8'\n' || c == u8'\r') {
      return true;
    }
    if (c != u8' ' && c != u8'\t') {
      return false;
    }
    --i;
  }

  return true;
}

void tokenizeMarkup(stl::StringView code, stl::Vector<SyntaxToken> &out) noexcept {
  const u32 len = static_cast<u32>(code.length());
  u32 i = 0;

  while (i < len) {
    if (code[i] == u8'<' && i + 3 < len && code[i + 1] == u8'!' &&
        code[i + 2] == u8'-' && code[i + 3] == u8'-') {
      const u32 start = i;
      u32 j = i + 4;

      while (j + 2 < len &&
             !(code[j] == u8'-' && code[j + 1] == u8'-' &&
               code[j + 2] == u8'>')) {
        ++j;
      }
      i = j + 2 < len ? j + 3 : len;
      addToken(out, start, i, SyntaxKind::Comment);
      continue;
    }

    if (code[i] != u8'<') {
      if (code[i] == u8'&') {
        const u32 start = i;
        u32 j = i + 1;

        while (j < len && (isAsciiAlpha(code[j]) || isAsciiDigit(code[j]) ||
                           code[j] == u8'#')) {
          ++j;
        }
        if (j < len && code[j] == u8';') {
          addToken(out, start, j + 1, SyntaxKind::Type);
          i = j + 1;
          continue;
        }
      }
      ++i;
      continue;
    }

    // Opening/closing delimiter.
    addToken(out, i, i + 1, SyntaxKind::Punctuation);
    ++i;

    if (i < len && code[i] == u8'/') {
      addToken(out, i, i + 1, SyntaxKind::Punctuation);
      ++i;
    }
    bool firstIdent = true;
    if (i < len && (code[i] == u8'!' || code[i] == u8'?')) {
      const u32 start = i;
      ++i;
      while (i < len && !isSpaceByte(code[i]) && code[i] != u8'>') {
        ++i;
      }
      addToken(out, start, i, SyntaxKind::Keyword);
    }

    while (i < len && code[i] != u8'>') {
      if (isSpaceByte(code[i])) {
        ++i;
        continue;
      }
      if (code[i] == u8'"' || code[i] == u8'\'') {
        const u32 start = i;
        i = scanQuoted(code, i, code[i], true, false);
        addToken(out, start, i, SyntaxKind::String);
        continue;
      }
      if (code[i] == u8'=') {
        addToken(out, i, i + 1, SyntaxKind::Operator);
        ++i;
        continue;
      }
      if (isIdentStart(code[i])) {
        const u32 start = i;

        while (i < len && (isIdentContinue(code[i]) || code[i] == u8'-' ||
                           code[i] == u8':')) {
          ++i;
        }
        addToken(out, start, i,
                 firstIdent ? SyntaxKind::Type : SyntaxKind::Function);
        firstIdent = false;
        continue;
      }
      if (code[i] == u8'/') {
        addToken(out, i, i + 1, SyntaxKind::Punctuation);
        ++i;
        continue;
      }
      ++i;
    }

    if (i < len && code[i] == u8'>') {
      addToken(out, i, i + 1, SyntaxKind::Punctuation);
      ++i;
    }
  }
}

void tokenizeCodeBlock(stl::StringView code, Family family,
                       stl::Vector<SyntaxToken> &out) noexcept {
  const u32 len = static_cast<u32>(code.length());
  u32 i = 0;

  while (i < len) {
    const u8 c = code[i];

    if (isSpaceByte(c)) {
      ++i;
      continue;
    }

    if (c == u8'/' && i + 1 < len && code[i + 1] == u8'/') {
      const u32 start = i;

      i = scanLineComment(code, i + 2);
      addToken(out, start, i, SyntaxKind::Comment);
      continue;
    }
    if (c == u8'/' && i + 1 < len && code[i + 1] == u8'*') {
      const u32 start = i;

      i = scanBlockComment(code, i);
      addToken(out, start, i, SyntaxKind::Comment);
      continue;
    }
    if (c == u8'#' && family == Family::Cpp && atLineStart(code, i)) {
      const u32 start = i;
      u32 j = i + 1;

      while (j < len && (isIdentContinue(code[j]))) {
        ++j;
      }
      i = j;
      addToken(out, start, i, SyntaxKind::Keyword);
      continue;
    }
    if (c == u8'#' && hasHashComment(family)) {
      const u32 start = i;

      i = scanLineComment(code, i + 1);
      addToken(out, start, i, SyntaxKind::Comment);
      continue;
    }
    if (c == u8'-' && i + 1 < len && code[i + 1] == u8'-' &&
        hasDashComment(family)) {
      const u32 start = i;

      i = scanLineComment(code, i + 2);
      addToken(out, start, i, SyntaxKind::Comment);
      continue;
    }
    if (c == u8'#' && family == Family::Css && i + 1 < len &&
        (isAsciiDigit(code[i + 1]) || isAsciiAlpha(code[i + 1]))) {
      const u32 start = i;

      ++i;
      while (i < len && (isAsciiDigit(code[i]) || isAsciiAlpha(code[i]))) {
        ++i;
      }
      addToken(out, start, i, SyntaxKind::Number);
      continue;
    }
    if (c == u8'@' && family == Family::Css && i + 1 < len &&
        isIdentStart(code[i + 1])) {
      const u32 start = i;

      ++i;
      while (i < len && isIdentContinue(code[i])) {
        ++i;
      }
      addToken(out, start, i, SyntaxKind::Keyword);
      continue;
    }
    if (c == u8'@' && (family == Family::Java || family == Family::CSharp ||
                       family == Family::JavaScript || family == Family::Kotlin)) {
      const u32 start = i;
      u32 j = i + 1;

      while (j < len && isIdentContinue(code[j])) {
        ++j;
      }
      if (j > i + 1) {
        addToken(out, start, j, SyntaxKind::Function);
        i = j;
        continue;
      }
    }
    if (c == u8'$' && (family == Family::Bash || family == Family::Php) &&
        i + 1 < len && (isIdentStart(code[i + 1]) || code[i + 1] == u8'{')) {
      const u32 start = i;

      ++i;
      if (i < len && code[i] == u8'{') {
        while (i < len && code[i] != u8'}') {
          ++i;
        }
        if (i < len) {
          ++i;
        }
      } else {
        while (i < len && isIdentContinue(code[i])) {
          ++i;
        }
      }
      addToken(out, start, i, SyntaxKind::Type);
      continue;
    }

    if (c == u8'"' || (c == u8'\'' && hasSingleQuoteString(family)) ||
        (c == u8'`' && hasBacktickString(family))) {
      const bool triple = family == Family::Python && i + 2 < len &&
                          code[i + 1] == c && code[i + 2] == c;
      const u32 start = i;

      if (c == u8'\'' && family == Family::Rust && i + 1 < len &&
          isIdentStart(code[i + 1]) &&
          !(i + 2 < len && code[i + 2] == u8'\'')) {
        // Lifetime marker rather than a char literal.
        addToken(out, i, i + 1, SyntaxKind::Punctuation);
        ++i;
        continue;
      }

      i = scanQuoted(code, i, c, c == u8'`' || triple, triple);
      addToken(out, start, i, SyntaxKind::String);
      continue;
    }

    if (isAsciiDigit(c)) {
      const u32 start = i;

      ++i;
      while (i < len && (isAsciiDigit(code[i]) || isAsciiAlpha(code[i]) ||
                         code[i] == u8'_')) {
        ++i;
      }
      if (i + 1 < len && code[i] == u8'.' && isAsciiDigit(code[i + 1])) {
        ++i;
        while (i < len && (isAsciiDigit(code[i]) || isAsciiAlpha(code[i]) ||
                           code[i] == u8'_')) {
          ++i;
        }
      }
      addToken(out, start, i, SyntaxKind::Number);
      continue;
    }

    if (isIdentStart(c)) {
      const u32 start = i;

      ++i;
      while (i < len && isIdentContinue(code[i])) {
        ++i;
      }

      const stl::StringView word(code.data() + start, i - start);
      SyntaxKind kind = SyntaxKind::Plain;

      if (family == Family::Yaml && i < len) {
        u32 k = i;

        while (k < len && (code[k] == u8' ' || code[k] == u8'\t')) {
          ++k;
        }
        if (k < len && code[k] == u8':') {
          kind = SyntaxKind::Type;
        }
      }
      if (kind == SyntaxKind::Plain && family == Family::Css) {
        u32 k = i;

        while (k < len && (code[k] == u8' ' || code[k] == u8'\t')) {
          ++k;
        }
        if (k < len && code[k] == u8':') {
          kind = SyntaxKind::Function;
        }
      }
      if (kind == SyntaxKind::Plain && isType(family, word)) {
        kind = SyntaxKind::Type;
      }
      if (kind == SyntaxKind::Plain && isKeyword(family, word)) {
        kind = SyntaxKind::Keyword;
      }
      if (kind == SyntaxKind::Plain) {
        u32 k = i;

        while (k < len && (code[k] == u8' ' || code[k] == u8'\t')) {
          ++k;
        }
        if (k < len && code[k] == u8'(') {
          kind = SyntaxKind::Function;
        }
      }
      addToken(out, start, i, kind);
      continue;
    }

    if (c == u8'+' || c == u8'-' || c == u8'*' || c == u8'/' ||
        c == u8'%' || c == u8'=' || c == u8'!' || c == u8'<' ||
        c == u8'>' || c == u8'&' || c == u8'|' || c == u8'^' ||
        c == u8'~' || c == u8'?' || c == u8':') {
      addToken(out, i, i + 1, SyntaxKind::Operator);
      ++i;
      continue;
    }

    if (c == u8'(' || c == u8')' || c == u8'{' || c == u8'}' ||
        c == u8'[' || c == u8']' || c == u8',' || c == u8';' ||
        c == u8'.') {
      addToken(out, i, i + 1, SyntaxKind::Punctuation);
      ++i;
      continue;
    }

    ++i;
  }
}
} // namespace

void tokenizeCode(stl::StringView code, stl::StringView language,
                  stl::Vector<SyntaxToken> &out) noexcept {
  out.clear();

  if (code.empty()) {
    return;
  }

  const Family family = familyFor(language);

  if (family == Family::Markup) {
    tokenizeMarkup(code, out);
    return;
  }

  // JSON strings that are object keys use the type colour; handle in a small
  // pre-pass would require lookahead state, so the main scanner does it below.
  tokenizeCodeBlock(code, family, out);

  if (family == Family::Json) {
    // Reclassify string tokens immediately followed (ignoring spaces) by ':'.
    for (size_t i = 0; i < out.length(); ++i) {
      SyntaxToken &token = out.mut(i);

      if (token.kind != SyntaxKind::String) {
        continue;
      }
      u32 j = token.end;

      while (j < code.length() && (code[j] == u8' ' || code[j] == u8'\t')) {
        ++j;
      }
      if (j < code.length() && code[j] == u8':') {
        token.kind = SyntaxKind::Type;
      }
    }
  }
}

} // namespace markdown
} // namespace cx
