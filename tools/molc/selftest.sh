#!/bin/sh
# molc acceptance: determinism, C++ type safety of the generated wiring,
# line/column diagnostics, and a stable localization catalog with per-locale
# overlays and no stale translations.
#
# Runs from a checkout with no build needed (python3 + the project compiler).
# Fixtures live in tools/molc/tests/; the happy-path fixture is also generated
# and exercised by the normal test binary (mol/prop/molc_view_ut.cpp).
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"

cxx=${CXX:-clang++-22}
work=.tmp/molc-selftest

say() { printf 'molc selftest: %s\n' "$*" >&2; }
fail() {
    say "FAIL: $*"
    exit 1
}

command -v python3 >/dev/null 2>&1 || fail "python3 is not in PATH"
command -v "$cxx" >/dev/null 2>&1 || fail "$cxx is not in PATH"

rm -rf "$work"
mkdir -p "$work/a/gen" "$work/b/gen" "$work/bad" "$work/unknown" "$work/happy" \
    "$work/lookup" "$work/stale/loc" "$work/broken/loc"

molc() { python3 tools/molc/molc.py "$@"; }

# 1. Two generations of the same trees (default and ru locales) are identical.
molc gen --root tools/molc/tests --out "$work/a/gen" >/dev/null
molc gen --root tools/molc/tests --out "$work/b/gen" >/dev/null
diff -r "$work/a/gen" "$work/b/gen" >/dev/null || fail "two generations differ"
grep -q 'inline const Entry defaultEntries\[\]' "$work/a/gen/loc.h" \
    || fail "loc.h has no default catalog"
grep -q 'stl::StringView(u8"ru")' "$work/a/gen/loc.h" \
    || fail "loc.h has no ru table"
say "determinism: two generations are byte-identical (default + ru)"

# 2. The default catalog is valid JSON with sorted keys and the expected mapping.
python3 - "$work/a/gen/loc.json" <<'PY' || fail "loc.json is not a stable sorted catalog"
import json
import sys

with open(sys.argv[1], encoding="utf-8") as stream:
    catalog = json.load(stream)
if not isinstance(catalog, dict):
    raise SystemExit("catalog is not an object")
if list(catalog) != sorted(catalog):
    raise SystemExit("catalog keys are not sorted")
if catalog.get("Happy.title") != "Hello there":
    raise SystemExit(f"unexpected catalog: {catalog!r}")
if "Happy.input.hint" not in catalog:
    raise SystemExit(f"missing hint catalog entry: {catalog!r}")
PY
say "catalog: loc.json is stable, sorted and populated"

# 3. The happy-path header compiles, together with setLocale/locale/tr.
cat > "$work/happy/main.cpp" <<'CPP'
#include <tools/molc/tests/stub_base.h>

#include <gen/Happy.view.h>

#include <gen/loc.h>

void instantiate() {
    cx::ViewRoot root;
    auto* happy = root.make<Happy>();
    root.setRoot(happy);
    happy->input()->invokeClick();
}

void localize() {
    cx::setLocale(u8"ru");
    stl::StringView name = cx::locale();
    stl::StringView text = cx::tr(u8"Happy.title");
    (void)name;
    (void)text;
    cx::setLocale(u8"");
}
CPP
"$cxx" -std=c++26 -fsyntax-only -W -Wall \
    -I"$root" -I"$root/third_party/stdwin" -I"$work/a" \
    "$work/happy/main.cpp" || fail "generated header does not compile"
say "happy path: generated loc.h and Happy.view.h compile against a stub base"

# 4. Lookup semantics: default text, ru overlay, default fallback, key fallback.
cat > "$work/lookup/main.cpp" <<'CPP'
#include <gen/loc.h>

#include <std/str/view.h>

#include <stdio.h>

namespace {
    int expect(stl::StringView got, stl::StringView want, char const* what) {
        if (cx::loc_detail::compare(got, want) == 0) {
            return 0;
        }
        printf("lookup mismatch: %s\n", what);
        return 1;
    }
}

int main() {
    int failed = 0;
    failed += expect(cx::locale(), stl::StringView(u8"en"), "default locale name");
    failed += expect(cx::tr(u8"Happy.title"), stl::StringView(u8"Hello there"), "default title");
    failed += expect(cx::tr(u8"Happy.input.hint"), stl::StringView(u8"Type here"), "default hint");
    failed += expect(cx::tr(u8"Happy.absent"), stl::StringView(u8"Happy.absent"), "unknown key");

    cx::setLocale(u8"ru");
    failed += expect(cx::locale(), stl::StringView(u8"ru"), "active locale name");
    failed += expect(cx::tr(u8"Happy.title"), stl::StringView(u8"Привет"), "ru title");
    failed += expect(cx::tr(u8"Happy.input.hint"), stl::StringView(u8"Type here"), "ru missing key falls back to default");
    failed += expect(cx::tr(u8"Happy.absent"), stl::StringView(u8"Happy.absent"), "ru unknown key");

    cx::setLocale(u8"xx");
    failed += expect(cx::locale(), stl::StringView(u8"xx"), "requested locale name");
    failed += expect(cx::tr(u8"Happy.title"), stl::StringView(u8"Hello there"), "unknown locale falls back");

    cx::setLocale(u8"");
    failed += expect(cx::locale(), stl::StringView(u8"en"), "empty locale resets to default");
    failed += expect(cx::tr(u8"Happy.title"), stl::StringView(u8"Hello there"), "reset title");
    return failed == 0 ? 0 : 1;
}
CPP
"$cxx" -std=c++26 -W -Wall \
    -I"$root/third_party/stdwin" -I"$work/a" \
    -o "$work/lookup/lookup" "$work/lookup/main.cpp" \
    || fail "the lookup harness does not compile"
"$work/lookup/lookup" || fail "default/ru/fallback lookup semantics are wrong"
say "lookup: default, ru overload, default fallback, key fallback, unknown locale"

# 5. An unknown property must fail C++ compilation and name the property.
cp tools/molc/tests/unknown_prop.tree "$work/unknown/Unknown.view.tree"
molc gen --root "$work/unknown" --out "$work/unknown/gen" >/dev/null \
    || fail "the unknown-property fixture must still generate C++"
cat > "$work/unknown/main.cpp" <<'CPP'
#include <tools/molc/tests/stub_base.h>

#include <gen/Unknown.view.h>
CPP
if "$cxx" -std=c++26 -fsyntax-only -W -Wall \
        -I"$root" -I"$root/third_party/stdwin" -I"$work/unknown" \
        "$work/unknown/main.cpp" >"$work/unknown/compile.log" 2>&1; then
    fail "an unknown property compiled"
fi
grep -qi "nope" "$work/unknown/compile.log" \
    || fail "the compile error does not name the unknown property"
say "unknown property: C++ compilation fails and names the property"

# 6. A malformed tree is rejected with a line:column diagnostic.
cp tools/molc/tests/bad_syntax.tree "$work/bad/Syntax.view.tree"
if molc gen --root "$work/bad" --out "$work/bad/gen" >"$work/bad/out.log" 2>"$work/bad/err.log"; then
    fail "a malformed tree was accepted"
fi
grep -Eq 'Syntax\.view\.tree:[0-9]+:[0-9]+: ' "$work/bad/err.log" \
    || {
        cat "$work/bad/err.log" >&2
        fail "no line:column diagnostic"
    }
say "malformed tree: $(head -n 1 "$work/bad/err.log")"

# 7. A catalog key no tree property uses is a generation error at its line:col.
cp tools/molc/tests/Happy.view.tree "$work/stale/Happy.view.tree"
cp tools/molc/tests/stale_catalog.json "$work/stale/loc/ru.json"
if molc gen --root "$work/stale" --out "$work/stale/gen" \
        >"$work/stale/out.log" 2>"$work/stale/err.log"; then
    fail "a stale catalog key was accepted"
fi
grep -Eq 'loc/ru\.json:3:3: catalog key `Happy\.removed` is not used' "$work/stale/err.log" \
    || {
        cat "$work/stale/err.log" >&2
        fail "no path:line:col diagnostic for the stale key"
    }
say "stale key: $(head -n 1 "$work/stale/err.log")"

# 8. Malformed catalog JSON is rejected with a precise line:column.
cp tools/molc/tests/Happy.view.tree "$work/broken/Happy.view.tree"
cp tools/molc/tests/malformed_catalog.json "$work/broken/loc/ru.json"
if molc gen --root "$work/broken" --out "$work/broken/gen" \
        >"$work/broken/out.log" 2>"$work/broken/err.log"; then
    fail "malformed catalog JSON was accepted"
fi
grep -Eq 'loc/ru\.json:[0-9]+:[0-9]+: invalid JSON: ' "$work/broken/err.log" \
    || {
        cat "$work/broken/err.log" >&2
        fail "no path:line:col diagnostic for malformed catalog JSON"
    }
say "malformed catalog: $(head -n 1 "$work/broken/err.log")"

say "OK"
