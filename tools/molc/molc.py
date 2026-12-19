#!/usr/bin/env python3
"""molc: compile `.view.tree` component descriptions into C++ headers.

The tree language is fixed by docs/ARCH.md section 11:

    $TodoApp $cx_page
        title @ \\Todos
        <= Input $cx_string
            hint @ \\What needs doing?
            value? <=> draft
        <= Add $cx_button
            label @ \\Add
            click? => add

`gen` scans a source root for `**/*.view.tree`, writes one class per root
declaration to `<out>/<Class>.view.h`, and writes the sorted localization
catalog to `<out>/loc.h` and `<out>/loc.json`. The default catalog is built
from every `@ \\Text`; an optional `<tree dir>/loc/<locale>.json` catalog next
to the tree adds a table for that locale (`{"<Class>.<prop>": "text"}`).
A catalog key that no tree in its directory declares is an error: stale
translations never survive a generation. The output is deterministic: same
tree and catalog bytes give byte-identical files, no timestamps, no source
paths.

Usage:
    python3 tools/molc/molc.py gen [--root DIR] [--out DIR]

    --root  source root to scan (default: the current directory)
    --out   generation directory (default: <root>/.build/gen)

Python 3 standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

# One indentation level is four columns; a tab advances to the next stop.
INDENT_WIDTH = 4

IDENT = r"[A-Za-z_][A-Za-z0-9_]*"

ROOT_RE = re.compile(rf"\$({IDENT})[ \t]+\$({IDENT})\Z")
CHILD_RE = re.compile(rf"<=[ \t]+({IDENT})[ \t]+\$({IDENT})\Z")
INT_RE = re.compile(r"-?[0-9]+\Z")


class MolcError(Exception):
    """A diagnostic with an exact source position."""

    def __init__(self, path: str, line: int, column: int, message: str):
        super().__init__(message)
        self.path = path
        self.line = line
        self.column = column
        self.message = message

    def render(self) -> str:
        return f"{self.path}:{self.line}:{self.column}: {self.message}"


class SourceLine:
    __slots__ = ("number", "width", "offset", "content")

    def __init__(self, number: int, width: int, offset: int, content: str):
        self.number = number
        self.width = width
        self.offset = offset
        self.content = content


class Prop:
    __slots__ = ("name", "kind", "value", "line", "column")

    def __init__(self, name: str, kind: str, value, line: int, column: int):
        self.name = name
        self.kind = kind
        self.value = value
        self.line = line
        self.column = column


class Node:
    __slots__ = ("name", "base", "parent", "children", "props", "prop_names", "line", "column")

    def __init__(self, name: str, base: str, parent, line: int, column: int):
        self.name = name
        self.base = base
        self.parent = parent
        self.children = []
        self.props = []
        self.prop_names = set()
        self.line = line
        self.column = column

    def is_root(self) -> bool:
        return self.parent is None


def pascal(token: str) -> str:
    """`todo_list` -> `TodoList`, `Happy` -> `Happy` (case is preserved)."""
    return "".join(part[:1].upper() + part[1:] for part in token.split("_") if part)


def cpp_type(ref: str) -> str:
    """Map a tree type reference to a C++ type name.

    `cx_foo` is the only qualified form (`cx::Foo`); every other reference is a
    type visible in the including translation unit (`TodoList`).
    """
    parts = ref.split("_")
    if parts[0] == "cx":
        if len(parts) == 1:
            raise ValueError("a type reference cannot be just `cx`")
        return "cx::" + "".join(pascal(part) for part in parts[1:])
    return "".join(pascal(part) for part in parts)


def cpp_text(text: str) -> str:
    """A `u8"..."` literal with deterministic, charset-independent escapes."""
    out = []
    for byte in text.encode("utf-8"):
        if byte == 0x5C:
            out.append("\\\\")
        elif byte == 0x22:
            out.append('\\"')
        elif 0x20 <= byte <= 0x7E:
            out.append(chr(byte))
        else:
            out.append(f"\\{byte:03o}")
    return 'u8"' + "".join(out) + '"'


def indent_of(line: str):
    width = 0
    offset = 0
    for char in line:
        if char == " ":
            width += 1
        elif char == "\t":
            width = (width // INDENT_WIDTH + 1) * INDENT_WIDTH
        else:
            break
        offset += 1
    return width, offset


class TreeParser:
    def __init__(self, path: str):
        self.path = path

    def fail(self, line: SourceLine, column: int, message: str):
        raise MolcError(self.path, line.number, column, message)

    def parse(self, text: str) -> Node:
        if text.startswith("\ufeff"):
            text = text[1:]
        raw = text.replace("\r\n", "\n").replace("\r", "\n").split("\n")
        lines = []
        for number, text_line in enumerate(raw, start=1):
            stripped = text_line.rstrip()
            if not stripped.strip():
                continue
            width, offset = indent_of(stripped)
            lines.append(SourceLine(number, width, offset, stripped[offset:]))

        if not lines:
            raise MolcError(self.path, 1, 1, "empty tree; expected `$Class $Base`")

        head = lines[0]
        if head.width != 0:
            self.fail(head, 1, "the root declaration must start at column 1")
        if not head.content.startswith("$"):
            self.fail(head, 1, "expected `$Class $Base`")

        match = ROOT_RE.match(head.content)
        if match is None:
            self.fail(head, 1, self._header_problem(head))

        if match.group(2) == "cx":
            self.fail(head, head.content.rindex("$") + 1, "`cx` needs a type after the underscore")
        root = Node(match.group(1), match.group(2), None, head.number, 1)
        seen_names = {root.name}

        index = 1
        if index < len(lines):
            if lines[index].width == 0:
                self.fail(lines[index], 1, "only the first line may declare the root `$Class $Base`")
            if lines[index].width != INDENT_WIDTH:
                self.fail(lines[index], 1, f"expected one indentation level ({INDENT_WIDTH} columns), found {lines[index].width}")
            index = self._parse_body(lines, index, root, INDENT_WIDTH, seen_names)

        if index < len(lines):
            self.fail(lines[index], lines[index].offset + 1, "unexpected line after the root body")

        return root

    def _header_problem(self, head: SourceLine) -> str:
        content = head.content
        class_match = re.match(rf"\$({IDENT})", content)
        if class_match is None:
            return "expected a class name after `$`"
        rest = content[class_match.end():]
        if not rest.strip():
            return f"expected `$Base` after `${class_match.group(1)}`"
        if not rest.lstrip().startswith("$"):
            return "expected `$Base` after the component class"
        base = re.match(rf"\$({IDENT})", rest.lstrip())
        if base is None:
            return "expected a base name after `$`"
        if rest.lstrip()[base.end():].strip():
            return f"unexpected text after `${base.group(1)}`"
        return "expected `$Class $Base`"

    def _parse_body(self, lines, index: int, owner: Node, level: int, seen_names) -> int:
        while index < len(lines):
            line = lines[index]
            if line.width < level:
                return index
            if line.width > level:
                self.fail(line, line.offset + 1, f"unexpected indentation; expected {level} columns")
            if line.content.startswith("$"):
                self.fail(line, line.offset + 1, "only the first line may declare the root `$Class $Base`")
            if line.content.startswith("<="):
                index = self._parse_child(lines, index, owner, level, seen_names)
                continue
            self._parse_prop(line, owner)
            index += 1

        return index

    def _parse_child(self, lines, index: int, owner: Node, level: int, seen_names) -> int:
        line = lines[index]
        content = line.content
        match = CHILD_RE.match(content)
        if match is None:
            self.fail(line, line.offset + 3, self._child_problem(content))

        name = match.group(1)
        column = line.offset + content.index(name) + 1
        if name in seen_names:
            self.fail(line, column, f"duplicate child name `{name}`")
        seen_names.add(name)

        if match.group(2) == "cx":
            self.fail(line, line.offset + content.rindex("$") + 1, "`cx` needs a type after the underscore")
        child = Node(name, match.group(2), owner, line.number, column)
        owner.children.append(child)

        index += 1
        if index < len(lines) and lines[index].width > level:
            if lines[index].width != level + INDENT_WIDTH:
                self.fail(
                    lines[index],
                    1,
                    f"expected one indentation level ({INDENT_WIDTH} columns), found {lines[index].width}",
                )
            index = self._parse_body(lines, index, child, level + INDENT_WIDTH, seen_names)

        return index

    def _child_problem(self, content: str) -> str:
        rest = content[2:]
        if not rest or rest[0] not in " \t":
            return "expected a child name after `<=`"
        name_match = re.match(rf"[ \t]+({IDENT})", rest)
        if name_match is None:
            return "expected a child name after `<=`"
        after = rest[name_match.end():]
        if not after.strip():
            return f"expected `$Base` after child `{name_match.group(1)}`"
        if not after.lstrip().startswith("$"):
            return "expected `$Base` after the child name"
        base = re.match(rf"[ \t]+\$({IDENT})", after)
        if base is None:
            return "expected a base name after `$`"
        if after[base.end():].strip():
            return f"unexpected text after `${base.group(1)}`"
        return "expected `<= Name $Base`"

    def _parse_prop(self, line: SourceLine, owner: Node):
        content = line.content
        name_match = re.match(IDENT, content)
        if name_match is None:
            self.fail(line, line.offset + 1, "expected a property name")

        name = name_match.group(0)
        column = line.offset + 1
        rest = content[name_match.end():]
        marker = False
        if rest.startswith("?"):
            marker = True
            rest = rest[1:]

        leading = len(rest) - len(rest.lstrip(" \t"))
        value_column = line.offset + name_match.end() + (1 if marker else 0) + leading + 1
        value = rest.lstrip(" \t")

        if marker:
            self._parse_binding(line, owner, name, value, value_column)
            return

        if not value:
            self.fail(line, value_column, f"property `{name}` needs a value")

        prop = self._literal(line, name, value, value_column)
        self._add_prop(line, owner, prop)

    def _parse_binding(self, line: SourceLine, owner: Node, name: str, value: str, column: int):
        if value.startswith("<=>"):
            peer = value[3:].strip()
            if not peer:
                self.fail(line, column + 3, "expected the owner property after `<=>`")
            if re.match(rf"{IDENT}\Z", peer) is None:
                self.fail(line, column + 3 + value[3:].index(peer[0]), "expected a property name after `<=>`")
            if owner.is_root():
                self.fail(line, column, "a `<=>` binding needs a child node; the root has no owner property")
            self._add_prop(line, owner, Prop(name, "mem", peer, line.number, column))
            return

        if value.startswith("=>"):
            peer = value[2:].strip()
            if not peer:
                self.fail(line, column + 2, "expected the owner method after `=>`")
            if re.match(rf"{IDENT}\Z", peer) is None:
                self.fail(line, column + 2 + value[2:].index(peer[0]), "expected a method name after `=>`")
            if owner.is_root():
                self.fail(line, column, "a `=>` binding needs a child node; the root has no owner method to call")
            self._add_prop(line, owner, Prop(name, "action", peer, line.number, column))
            return

        self.fail(line, column, f"property `{name}?` needs a binding (`<=>` or `=>`)")

    def _literal(self, line: SourceLine, name: str, value: str, column: int) -> Prop:
        if value.startswith("<=>") or value.startswith("=>"):
            self.fail(line, column, "a binding needs the `name?` form")

        if value.startswith("@") or value.startswith("\\"):
            localized = value.startswith("@")
            if localized:
                after = value[1:]
                leading = len(after) - len(after.lstrip(" \t"))
                after = after.lstrip(" \t")
                text_column = column + 1 + leading
                if not after.startswith("\\"):
                    self.fail(line, text_column, "expected `\\Text` after `@`")
                text = after[1:]
                if not text:
                    self.fail(line, text_column + 1, "expected text after `@ \\`")
            else:
                text = value[1:]
                text_column = column + 1
                if not text:
                    self.fail(line, text_column, "expected text after `\\`")
            return Prop(name, "localized" if localized else "string", text, line.number, column)

        if INT_RE.match(value):
            return Prop(name, "int", int(value), line.number, column)
        if value == "true":
            return Prop(name, "bool", True, line.number, column)
        if value == "false":
            return Prop(name, "bool", False, line.number, column)

        self.fail(
            line,
            column,
            "expected a literal (`\\text`, `@ \\text`, an integer, true or false) or a `name?` binding",
        )

    def _add_prop(self, line: SourceLine, owner: Node, prop: Prop):
        if prop.name in owner.prop_names:
            self.fail(line, prop.column, f"duplicate property `{prop.name}`")
        owner.prop_names.add(prop.name)
        owner.props.append(prop)


def parse_tree(text: str, path: str) -> Node:
    return TreeParser(path).parse(text)


# The locale of the built-in catalog: the language the trees are written in.
# It is not a file; `@ \Text` values are its entries.
DEFAULT_LOCALE = "en"


def catalog_key_position(text: str, key: str, start: int = 0):
    """Locate the object-key token `"<key>"` at or after `start`.

    Returns `(line, column, end)` with a 1-based position and the index just
    past the following colon, or `None` when the token is not found (the caller
    then reports 1:1). Object keys are unique strings in a flat catalog, so
    searching in file order pairs each JSON pair with its own token.
    """
    quoted = re.escape(json.dumps(key, ensure_ascii=False))
    match = re.compile(quoted + r"[ \t\r\n]*:").search(text, start)
    if match is None:
        return None
    index = match.start()
    line = text.count("\n", 0, index) + 1
    column = index - text.rfind("\n", 0, index)
    return line, column, match.end()


def load_catalog(path: Path, relative: str):
    """Parse one `<locale>.json` catalog into `[(key, text, line, column)]`.

    The format is a flat JSON object of string values. Every diagnostic points
    at the catalog file with a real line and column: a broken or mistyped
    translation must never pass silently.
    """
    try:
        text = path.read_text(encoding="utf-8")
    except UnicodeDecodeError as error:
        raise MolcError(relative, 1, 1, f"invalid UTF-8: {error.reason}")

    pairs = []

    def collect(items):
        pairs.extend(items)
        return dict(items)

    try:
        value = json.loads(text, object_pairs_hook=collect)
    except json.JSONDecodeError as error:
        raise MolcError(relative, error.lineno, error.colno, f"invalid JSON: {error.msg}")

    if not isinstance(value, dict):
        raise MolcError(relative, 1, 1, 'expected a JSON object of "<Class>.<prop>": "text" pairs')

    for key, entry in value.items():
        if not isinstance(entry, str):
            position = catalog_key_position(text, key)
            line, column = position[:2] if position else (1, 1)
            raise MolcError(relative, line, column, f"catalog key `{key}` must map to a string")

    entries = []
    first_seen = {}
    cursor = 0
    for key, entry in pairs:
        position = catalog_key_position(text, key, cursor)
        if position is None:
            line, column = 1, 1
        else:
            line, column, cursor = position
        if key in first_seen:
            first_line, first_column = first_seen[key]
            raise MolcError(
                relative,
                line,
                column,
                f"duplicate catalog key `{key}` (first defined at {relative}:{first_line}:{first_column})",
            )
        first_seen[key] = (line, column)
        entries.append((key, entry, line, column))

    return entries


class Generator:
    def __init__(self, root: Node, class_name: str):
        self.root = root
        self.class_name = class_name
        self.localized = {}

    def children(self):
        result = []

        def walk(node: Node, path):
            for child in node.children:
                result.append((child, path + (child.name,)))
                walk(child, path + (child.name,))

        walk(self.root, ())
        return result

    def _brick_includes(self):
        mapping = {
            "Page": "page.h",
            "Row": "row.h",
            "Button": "button.h",
            "Label": "label.h",
            "List": "list.h",
            "ListRow": "list.h",
            "Scroll": "scroll.h",
            "String": "string.h",
            "TextArea": "text_area.h",
            "Paragraph": "paragraph.h",
            "MarkdownView": "markdown.h",
        }
        out = []
        for node in [self.root] + [child for child, _ in self.children()]:
            if not node.base.startswith("cx_"):
                continue
            type_name = cpp_type(node.base).removeprefix("cx::")
            header = mapping.get(type_name)
            if header and header not in out:
                out.append(header)
        return [f"#include <mol/bricks/{header}>" for header in out]

    def header(self) -> str:
        brick_includes = self._brick_includes()
        out = [
            "// Generated by tools/molc/molc.py; do not edit.",
            "#pragma once",
            "",
            "#include <gen/loc.h>",
            "",
            "#include <mol/prop/prop.h>",
            "#include <mol/view/view.h>",
            "",
            *brick_includes,
            "",
            "#include <std/dbg/insist.h>",
            "",
            f"class {self.class_name}: public {self._base(self.root)} {{",
            "public:",
            "    void bind() override;",
            "",
        ]

        children = self.children()
        for child, _ in children:
            type_name = self._base(child)
            out.extend([
                f"    {type_name}* {child.name}() {{",
                f"        return {child.name}_;",
                "    }",
                "",
                f"    const {type_name}* {child.name}() const {{",
                f"        return {child.name}_;",
                "    }",
                "",
            ])

        peers = self._peers()
        for peer in peers:
            out.append(f"    virtual void {peer}();")
        if peers:
            out.append("")

        out.append("private:")
        for child, _ in children:
            out.append(f"    {self._base(child)}* {child.name}_ = nullptr;")
        if not children:
            out.append("    // This component has no children.")
        out.extend(["};", ""])

        out.extend(self._bind())
        for peer in peers:
            out.extend([f"inline void {self.class_name}::{peer}() {{", "}", ""])

        return "\n".join(out) + "\n"

    def _base(self, node: Node) -> str:
        return cpp_type(node.base)

    def _peers(self):
        seen = []
        for node, _ in [(self.root, ())] + self.children():
            for prop in node.props:
                if prop.kind == "action" and prop.value not in seen:
                    seen.append(prop.value)
        return seen

    def _bind(self):
        out = [f"inline void {self.class_name}::bind() {{"]
        body = []
        self._wire_props(body, self.root, "")
        self._wire_children(body, self.root)
        while body and not body[-1]:
            body.pop()
        out.extend(("    " + line) if line else "" for line in body)
        out.extend(["}", ""])
        return out

    def _wire_children(self, body, node: Node):
        for child in node.children:
            body.append(f"if ({child.name}_ == nullptr) {{")
            body.append("    STD_INSIST(root() != nullptr);")
            body.append(f"    {child.name}_ = root()->make<{self._base(child)}>();")
            body.append(f"    {self._parent_expr(child)}addChild({child.name}_);")
            body.append("}")
            self._wire_props(body, child, f"{child.name}_->")
            self._wire_children(body, child)
            body.append("")

    def _parent_expr(self, child: Node) -> str:
        if child.parent.is_root():
            return ""
        return f"{child.parent.name}_->"

    def _wire_props(self, body, node: Node, target: str):
        key_path = self._key_path(node)
        for prop in node.props:
            setter = "set" + pascal(prop.name)
            if prop.kind == "int":
                body.append(f"{target}{setter}({prop.value});")
            elif prop.kind == "bool":
                body.append(f"{target}{setter}({'true' if prop.value else 'false'});")
            elif prop.kind == "string":
                body.append(f"{target}{setter}(stl::StringView({cpp_text(prop.value)}));")
            elif prop.kind == "localized":
                key = ".".join(key_path + (prop.name,))
                self.localized[key] = prop.value
                body.append(f"{target}{setter}(cx::tr({cpp_text(key)}));")
            elif prop.kind == "mem":
                body.append(f"{target}bind{pascal(prop.name)}(this->{pascal(prop.value)}Mem());")
            elif prop.kind == "action":
                body.append(f"{target}{setter}(cx::actionOf<&{self.class_name}::{prop.value}>(this));")

    def _key_path(self, node: Node):
        path = []
        current = node
        while current.parent is not None:
            path.append(current.name)
            current = current.parent
        return (self.class_name,) + tuple(reversed(path))


def emit_entries(out, symbol: str, entries: dict):
    keys = sorted(entries)
    if not keys:
        out.extend([
            f"        inline const Entry* const {symbol} = nullptr;",
            f"        inline constexpr size_t {symbol}Count = 0;",
            "",
        ])
        return
    out.append(f"        inline const Entry {symbol}[] = {{")
    for key in keys:
        out.append(f"            {{stl::StringView({cpp_text(key)}), stl::StringView({cpp_text(entries[key])})}},")
    out.extend([
        "        };",
        f"        inline constexpr size_t {symbol}Count = sizeof({symbol}) / sizeof({symbol}[0]);",
        "",
    ])


def generate_loc(entries: dict, catalogs: dict) -> str:
    locales = sorted(catalogs)
    out = [
        "// Generated by tools/molc/molc.py; do not edit.",
        "#pragma once",
        "",
        "#include <std/str/view.h>",
        "",
        "namespace cx {",
        "    namespace loc_detail {",
        "        struct Entry {",
        "            stl::StringView key;",
        "            stl::StringView text;",
        "        };",
        "",
        "        struct Table {",
        "            stl::StringView name;",
        "            const Entry* entries;",
        "            size_t count;",
        "        };",
        "",
        "        // The source catalog: every `@ \\Text` in the trees.",
    ]
    emit_entries(out, "defaultEntries", entries)

    if locales:
        out.append("        // `<tree dir>/loc/<locale>.json` catalogs, sorted by locale name.")
    for index, locale in enumerate(locales):
        emit_entries(out, f"locale{index}Entries", catalogs[locale])

    if locales:
        out.append("        inline const Table tables[] = {")
        for index, locale in enumerate(locales):
            out.append(
                f"            {{stl::StringView({cpp_text(locale)}), locale{index}Entries, locale{index}EntriesCount}},"
            )
        out.extend([
            "        };",
            "        inline constexpr size_t tableCount = sizeof(tables) / sizeof(tables[0]);",
            "",
        ])
    else:
        out.extend([
            "        inline const Table* const tables = nullptr;",
            "        inline constexpr size_t tableCount = 0;",
            "",
        ])

    out.extend([
        "        // stl::StringView comparison is out of line in libstd; comparing bytes",
        "        // here keeps the generated header self-contained and byte-deterministic.",
        "        inline int compare(stl::StringView l, stl::StringView r) noexcept {",
        "            const size_t shared = l.length() < r.length() ? l.length() : r.length();",
        "            for (size_t i = 0; i < shared; ++i) {",
        "                if (l[i] != r[i]) {",
        "                    return l[i] < r[i] ? -1 : 1;",
        "                }",
        "            }",
        "            if (l.length() == r.length()) {",
        "                return 0;",
        "            }",
        "            return l.length() < r.length() ? -1 : 1;",
        "        }",
        "",
        "        inline const Entry* find(const Entry* entries, size_t count, stl::StringView key) noexcept {",
        "            size_t lo = 0;",
        "            size_t hi = count;",
        "            while (lo < hi) {",
        "                const size_t mid = lo + (hi - lo) / 2;",
        "                const int order = compare(entries[mid].key, key);",
        "                if (order == 0) {",
        "                    return entries + mid;",
        "                }",
        "                if (order < 0) {",
        "                    lo = mid + 1;",
        "                } else {",
        "                    hi = mid;",
        "                }",
        "            }",
        "            return nullptr;",
        "        }",
        "",
        "        inline const Table* findTable(stl::StringView name) noexcept {",
        "            size_t lo = 0;",
        "            size_t hi = tableCount;",
        "            while (lo < hi) {",
        "                const size_t mid = lo + (hi - lo) / 2;",
        "                const int order = compare(tables[mid].name, name);",
        "                if (order == 0) {",
        "                    return tables + mid;",
        "                }",
        "                if (order < 0) {",
        "                    lo = mid + 1;",
        "                } else {",
        "                    hi = mid;",
        "                }",
        "            }",
        "            return nullptr;",
        "        }",
        "",
        f"        inline const stl::StringView defaultLocale = stl::StringView({cpp_text(DEFAULT_LOCALE)});",
        "        inline stl::StringView currentLocale = defaultLocale;",
        "    }",
        "",
        "    // Selects the catalog tr() reads. An empty name selects the default",
        "    // locale again; a name without a generated catalog keeps tr() on the",
        "    // default catalog, so a typo shows source text instead of blanks.",
        "    inline void setLocale(stl::StringView value) noexcept {",
        "        loc_detail::currentLocale = value.empty() ? loc_detail::defaultLocale : value;",
        "    }",
        "",
        f"    // The active locale name; `{DEFAULT_LOCALE}` until setLocale() selects a generated catalog.",
        "    inline stl::StringView locale() noexcept {",
        "        return loc_detail::currentLocale;",
        "    }",
        "",
        "    // The text for a catalog key: the active locale first, then the default",
        "    // catalog built from `@ \\Text`, then the key itself, so a missing",
        "    // translation stays visible.",
        "    inline stl::StringView tr(stl::StringView key) noexcept {",
        "        const loc_detail::Table* table = loc_detail::findTable(loc_detail::currentLocale);",
        "        if (table != nullptr) {",
        "            const loc_detail::Entry* entry = loc_detail::find(table->entries, table->count, key);",
        "            if (entry != nullptr) {",
        "                return entry->text;",
        "            }",
        "        }",
        "        const loc_detail::Entry* entry =",
        "            loc_detail::find(loc_detail::defaultEntries, loc_detail::defaultEntriesCount, key);",
        "        if (entry != nullptr) {",
        "            return entry->text;",
        "        }",
        "        return key;",
        "    }",
        "}",
    ])
    return "\n".join(out) + "\n"


def find_trees(root: Path, skip: Path):
    """Every project `*.view.tree`, sorted. Hidden and vendored directories are
    not project sources: `.build` holds generated state and third_party has its
    own, unrelated `.view.tree` dialect."""
    found = []
    for directory, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(
            name for name in dirnames
            if not name.startswith(".")
            and name != "third_party"
            and (Path(directory) / name).resolve() != skip
        )
        for name in sorted(filenames):
            if name.endswith(".view.tree"):
                found.append(Path(directory) / name)
    return sorted(found)


def listing(args) -> int:
    """Print the files `gen` writes, one per line, for build graph wiring."""
    root = Path(args.root).resolve()
    if not root.is_dir():
        print(f"molc: source root does not exist: {root}", file=sys.stderr)
        return 1

    out = Path(args.out).resolve() if args.out else root / ".build" / "gen"
    names = []
    for tree_path in find_trees(root, out):
        relative = tree_path.relative_to(root).as_posix()
        try:
            text = tree_path.read_text(encoding="utf-8")
            tree = parse_tree(text, relative)
        except UnicodeDecodeError as error:
            print(f"{relative}:1:1: invalid UTF-8: {error.reason}", file=sys.stderr)
            return 1
        except MolcError as error:
            print(error.render(), file=sys.stderr)
            return 1
        names.append(pascal(tree.name))

    lines = [f"gen/{name}.view.h" for name in sorted(names)]
    lines.extend(["gen/loc.h", "gen/loc.json"])
    for line in sorted(lines):
        print(line)
    return 0


def generation(args) -> int:
    root = Path(args.root).resolve()
    out = Path(args.out).resolve() if args.out else root / ".build" / "gen"

    if not root.is_dir():
        print(f"molc: source root does not exist: {root}", file=sys.stderr)
        return 1

    out.mkdir(parents=True, exist_ok=True)
    for stale in sorted(out.iterdir()):
        if stale.is_file() and (stale.name.endswith(".view.h") or stale.name in ("loc.h", "loc.json")):
            stale.unlink()

    trees = find_trees(root, out)
    errors = []
    generated = []
    declared = {}
    localized = {}
    # Catalog scope is the tree's own directory: a key there must be used by a
    # tree in that same directory. Every parsed tree remembers its keys.
    used_by_dir = {}
    dir_ok = {}

    for tree_path in trees:
        directory = tree_path.parent
        used_by_dir.setdefault(directory, set())
        dir_ok.setdefault(directory, True)

        relative = tree_path.relative_to(root).as_posix()
        try:
            text = tree_path.read_text(encoding="utf-8")
        except UnicodeDecodeError as error:
            errors.append(f"{relative}:1:1: invalid UTF-8: {error.reason}")
            dir_ok[directory] = False
            continue
        try:
            tree = parse_tree(text, relative)
            class_name = pascal(tree.name)
            if class_name in declared:
                raise MolcError(
                    relative,
                    tree.line,
                    tree.column,
                    f"duplicate component class `{class_name}` (also declared in {declared[class_name]})",
                )
            declared[class_name] = relative
            generator = Generator(tree, class_name)
            header = generator.header()
        except MolcError as error:
            errors.append(error.render())
            dir_ok[directory] = False
            continue

        generated.append(class_name)
        localized.update(generator.localized)
        used_by_dir[directory].update(generator.localized)
        (out / f"{class_name}.view.h").write_text(header, encoding="utf-8", newline="\n")

    catalogs = {}
    catalog_sources = {}
    for directory in sorted(used_by_dir):
        catalog_dir = directory / "loc"
        if not catalog_dir.is_dir():
            continue
        if not dir_ok[directory]:
            # The trees did not parse, so no key set exists to validate against.
            continue
        used = used_by_dir[directory]
        for catalog_path in sorted(catalog_dir.glob("*.json")):
            locale = catalog_path.stem
            relative = catalog_path.relative_to(root).as_posix()
            try:
                entries = load_catalog(catalog_path, relative)
            except MolcError as error:
                errors.append(error.render())
                continue
            for key, text, line, column in entries:
                if key not in used:
                    errors.append(
                        f"{relative}:{line}:{column}: catalog key `{key}` is not used by any"
                        " `@ \\Text` property in this directory"
                    )
                    continue
                previous = catalog_sources.get((locale, key))
                if previous is not None:
                    errors.append(
                        f"{relative}:{line}:{column}: catalog key `{key}` for locale `{locale}`"
                        f" is already defined in {previous}"
                    )
                    continue
                catalog_sources[(locale, key)] = relative
                catalogs.setdefault(locale, {})[key] = text

    (out / "loc.h").write_text(generate_loc(localized, catalogs), encoding="utf-8", newline="\n")
    catalog = json.dumps(localized, indent=2, sort_keys=True, ensure_ascii=False) + "\n"
    (out / "loc.json").write_text(catalog, encoding="utf-8", newline="\n")

    if errors:
        for error in errors:
            print(error, file=sys.stderr)
        return 1

    print(f"molc: generated {len(generated)} component(s) from {len(trees)} tree(s)")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="molc", description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    gen = commands.add_parser("gen", help="generate .build/gen from **/*.view.tree")
    gen.add_argument("--root", default=".", help="source root to scan (default: .)")
    gen.add_argument("--out", default=None, help="generation directory (default: <root>/.build/gen)")
    gen.set_defaults(run=generation)

    outputs = commands.add_parser("outputs", help="print the files `gen` writes")
    outputs.add_argument("--root", default=".", help="source root to scan (default: .)")
    outputs.add_argument("--out", default=None, help="generation directory (default: <root>/.build/gen)")
    outputs.set_defaults(run=listing)

    args = parser.parse_args(argv)
    try:
        return args.run(args)
    except OSError as error:
        print(f"molc: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
