import os
import subprocess
import sys

import build

root = os.path.dirname(os.path.abspath(__file__))

target_is_windows = "windows" in build.target or "mingw" in build.target
# clang names linked binaries <output>.exe for a windows-gnu triple, so the
# declared outputs (and the paths dev/win.sh runs) carry the suffix.
exe_suffix = ".exe" if target_is_windows else ""

build.cxxflags += [
    "-std=c++26",
    "-W",
    "-Wall",
    "-O2",
    "-g",
    "-fno-omit-frame-pointer",
]
if build.target.startswith("x86_64"):
    build.cxxflags += ["-mcx16"]

# The Windows target is cross-compiled with the nix mingw-clang toolchain (see
# dev/win.sh). System libraries come from that toolchain, so pkg-config is only
# consulted for the native build; optional backends guard themselves with
# __has_include and degrade to stubs when their headers are absent.
system_deps = []
if target_is_windows:
    # dev/win.sh builds stdwin for Windows into third_party/stdwin/.build-win
    # and exports CX_STDWIN_LIB; default to it so a bare ./build (and ./build
    # --list) works once that cache exists.
    if not os.environ.get("CX_STDWIN_LIB"):
        default_libstd = os.path.join(
            root, "third_party", "stdwin", ".build-win", "libstd.a")
        if os.path.isfile(default_libstd):
            os.environ["CX_STDWIN_LIB"] = default_libstd
    build.cxxflags += [
        "-D_WIN32_WINNT=0x0A00",
        "-DWIN32_LEAN_AND_MEAN",
        "-DNOMINMAX",
        "-D_CRT_SECURE_NO_WARNINGS",
    ]
    # Static libc++/libunwind: the produced .exe must run on Windows (and WSL
    # interop) without shipping MinGW runtime DLLs.
    build.ldflags += [
        "-static",
        "-lws2_32",
        "-liphlpapi",
        "-ldbghelp",
        "-lopengl32",
        "-lgdi32",
        "-limm32",
        "-ldwrite",
        "-luser32",
    ]
else:
    system_deps = [
        pkg_config("sdl3", required=False),
        pkg_config("freetype2", required=False),
        pkg_config("sdl3-ttf", required=False),
        pkg_config("egl", required=False),
        pkg_config("glesv2", required=False),
        pkg_config("pango", required=False),
        pkg_config("pangoft2", required=False),
    ]


def stdwin_library():
    override = os.environ.get("CX_STDWIN_LIB")
    if override:
        if not os.path.isfile(override):
            raise SystemExit(f"build.py: CX_STDWIN_LIB does not exist: {override}")
        return os.path.abspath(override)
    for directory in (".build-c22", ".build-nix", ".build"):
        path = os.path.join(root, "third_party", "stdwin", directory, "libstd.a")
        if os.path.isfile(path):
            return os.path.abspath(path)
    raise SystemExit(
        "build.py: third_party/stdwin/libstd.a not found; run ./dev/build.sh,"
        " which resolves a prebuilt library or builds stdwin with clang"
    )


libstd = stdwin_library()

# ---- generated view trees (molc) -------------------------------------------
# One command compiles every *.view.tree into $(B)/gen. Apps consume the result
# as <gen/Class.view.h>, so $(B) (the parent of gen/) is the include root. The
# explicit per-file outputs let the runner see which target produced a generated
# header, so editing a tree recompiles exactly the sources that include it. With
# no trees the command still succeeds and emits only the empty catalog.


def molc_outputs():
    result = subprocess.run(
        [sys.executable, os.path.join(root, "tools", "molc", "molc.py"), "outputs", "--root", root],
        cwd=root,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise SystemExit(result.stderr.strip() or "molc outputs failed")

    return result.stdout.split()


view_trees = [
    tree
    for tree in sorted(build.glob("$(S)/**/*.view.tree"))
    if not tree.startswith("$(S)/third_party/")
]
# Localization catalogs are inputs too: editing loc/<locale>.json must rerun
# molc even when no tree changed.
localization_catalogs = [
    path
    for path in sorted(build.glob("$(S)/**/loc/*.json"))
    if not path.startswith("$(S)/third_party/")
]

gen_outputs = ["$(B)/gen"]
if view_trees:
    gen_outputs += [f"$(B)/{name}" for name in molc_outputs()]

generate = command(
    name="gen",
    inputs=view_trees + localization_catalogs,
    outputs=gen_outputs,
    cmd=[
        "python3",
        "$(S)/tools/molc/molc.py",
        "gen",
        "--root",
        "$(S)",
        "--out",
        "$(B)/gen",
    ],
    cwd="$(S)",
    descr="GN",
)

# Recursive: a module may nest (mol/text/sdl_ttf), one flat directory per
# module is the norm. Tests are picked up by suffix and share one binary.
mol_sources = sorted(build.glob("$(S)/mol/**/*.cpp"))
mol_unit_sources = [source for source in mol_sources if source.endswith("_ut.cpp")]
mol_library_sources = [source for source in mol_sources if not source.endswith("_ut.cpp")]

libmol = library(
    name="libmol",
    srcs=mol_library_sources,
    output="$(B)/libmol.a",
    includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
    deps=[generate, *system_deps],
)

test = program(
    name="test",
    srcs=[
        "$(S)/tst/test.cpp",
        *mol_unit_sources,
        *sorted(build.glob("$(S)/app/*/*_ut.cpp")),
    ],
    output=f"$(B)/tst/test{exe_suffix}",
    deps=[libmol],
    ldflags=[libstd],
    includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
)

apps = []
for main_source in sorted(build.glob("$(S)/app/*/main.cpp")):
    name = os.path.basename(os.path.dirname(main_source))
    sources = [
        source
        for source in sorted(build.glob(f"$(S)/app/{name}/*.cpp"))
        if not source.endswith("_ut.cpp")
    ]
    apps.append(program(
        name=name,
        srcs=sources,
        output=f"$(B)/app/{name}{exe_suffix}",
        deps=[libmol],
        ldflags=[libstd],
        includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
    ))

install(libmol, test, *apps)
