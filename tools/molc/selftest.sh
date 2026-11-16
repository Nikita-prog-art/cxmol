#!/bin/sh
# molc acceptance: determinism, C++ type safety of the generated wiring,
# line/column diagnostics, and a stable localization catalog.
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
mkdir -p "$work/a/gen" "$work/b/gen" "$work/bad" "$work/unknown" "$work/happy"

molc() { python3 tools/molc/molc.py "$@"; }

# 1. Two generations of the same trees are byte-identical.
molc gen --root tools/molc/tests --out "$work/a/gen" >/dev/null
molc gen --root tools/molc/tests --out "$work/b/gen" >/dev/null
diff -r "$work/a/gen" "$work/b/gen" >/dev/null || fail "two generations differ"
say "determinism: two generations are byte-identical"

# 2. The catalog is valid JSON with sorted keys and the expected mapping.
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
PY
say "catalog: loc.json is stable, sorted and populated"

# 3. The happy-path header compiles (the test binary also instantiates it).
cat > "$work/happy/main.cpp" <<'CPP'
#include <tools/molc/tests/stub_base.h>

#include <gen/Happy.view.h>

void instantiate() {
    cx::ViewRoot root;
    auto* happy = root.make<Happy>();
    root.setRoot(happy);
    happy->input()->invokeClick();
}
CPP
"$cxx" -std=c++26 -fsyntax-only -W -Wall \
    -I"$root" -I"$root/third_party/stdwin" -I"$work/a" \
    "$work/happy/main.cpp" || fail "generated header does not compile"
say "happy path: generated header compiles against a stub base"

# 4. An unknown property must fail C++ compilation and name the property.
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

# 5. A malformed tree is rejected with a line:column diagnostic.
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

say "OK"
