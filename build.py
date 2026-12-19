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
    # Errors are values and preconditions are enforced, never unwound: cxmol
    # does not throw, and the compiler is asked to keep it that way. (stdwin is
    # the standard library and may still throw internally; nothing of ours
    # catches.)
    "-fno-exceptions",
]
if build.target.startswith("x86_64"):
    build.cxxflags += ["-mcx16"]

# The Windows target is cross-compiled with the nix mingw-clang toolchain (see
# dev/win.sh). System libraries come from that toolchain, so pkg-config is only
# consulted for the native build; optional backends guard themselves with
# __has_include and degrade to stubs when their headers are absent.
system_deps = []
# Optional embedding toolkits (mol/host/qt6, mol/host/qt5, mol/host/gtk4). All
# stay out of the Windows cross build: pkg-config describes host libraries
# there, and the adapters guard themselves with __has_include, so without the
# toolkit the headers degrade to inert stubs and no flag reaches the compiler.
qt6 = None
qt5 = None
gtk4 = None
# Toolkit libraries are linked into test binaries only: their *_ut.cpp files
# exercise the adapters. App binaries must not have GTK in their DT_NEEDED —
# on Wayland SDL's libdecor dlopens GTK3 for client-side decorations, and a
# preloaded GTK4 in the same process deadlocks in GType registration before the
# first window is mapped (B15). Header flags stay global so the adapters compile.
toolkit_link_deps = []
if target_is_windows:
    # dev/win.sh builds stdwin for Windows into third_party/stdwin/.build-win
    # and exports CX_STDWIN_LIB; default to it so a bare ./build (and ./build
    # --list) works once that cache exists.
    if not os.environ.get("CX_STDWIN_LIB"):
        default_libstd = os.path.join(
            root, "third_party", "stdwin", ".build-win", "libstd.a")
        if os.path.isfile(default_libstd):
            os.environ["CX_STDWIN_LIB"] = default_libstd
    # Vulkan headers are platform independent (nixpkgs `vulkan-headers`), so the
    # cross build can have them too: dev/win.sh exports the include dir and
    # mol/vk stops compiling itself out. Nothing links libvulkan either way —
    # the module opens vulkan-1.dll at run time — so the only thing the headers
    # buy is the real struct layouts, which is exactly what a hand-declared copy
    # would get wrong.
    vk_include = os.environ.get("CX_VK_INCLUDE", "")

    if vk_include:
        build.cxxflags.append(f"-I{vk_include}")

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
        # UI Automation provider + client (mol/host/win32_uia.cpp and the
        # in-process client assertions in mol/host/win32_ut.cpp).
        "-luiautomationcore",
        "-lole32",
        "-loleaut32",
        "-luuid",
    ]
else:
    qt6 = pkg_config("Qt6Widgets", required=False)
    # Qt5 and Qt6 install the same <QtCore/...> header names (and export the
    # same C++ symbols with different ELF versions), so they cannot share one
    # binary. Qt5 gets its own test program below, compiled with Qt5 flags only.
    qt5 = pkg_config("Qt5Widgets", required=False)
    gtk4 = pkg_config("gtk4", required=False)
    system_deps = [
        pkg_config("sdl3", required=False),
        pkg_config("freetype2", required=False),
        pkg_config("sdl3-ttf", required=False),
        pkg_config("egl", required=False),
        pkg_config("glesv2", required=False),
        pkg_config("pango", required=False),
        pkg_config("pangoft2", required=False),
        pkg_config("dbus-1", required=False),
        pkg_config("atspi-2", required=False),
        pkg_config("harfbuzz", required=False),
    ]
    # stdwin's hash.cpp picks the system xxhash header when it is installed, so
    # libstd.a then carries XXH3_64bits references. The library has no pkg-config
    # file here; the plain -lxxhash is what the linker needs (same rule as the
    # mini-llm-chat app build).
    if os.path.exists("/usr/include/xxhash.h") or os.path.exists("/usr/local/include/xxhash.h"):
        system_deps.append(dependency(ldflags=["-lxxhash"]))
    # The defines are dependencies (public compile flags), not plain cflags, so
    # the test binary sees them too: its *_ut.cpp files include the adapter
    # headers and need to know which toolkit this build actually has. They are
    # emitted only when pkg-config found the toolkit, so an absent Qt6/GTK4
    # leaves the build's flags exactly as they were before this track. The
    # toolkit libraries themselves stay out of every app binary (see
    # toolkit_link_deps): only their headers/flags are global. Qt5 is the
    # exception: its flags are private to .build/tst/test-qt5, never global.
    if qt6:
        system_deps.append(dependency(cflags=qt6.public_cflags))
        system_deps.append(dependency(cflags=["-DCX_WITH_QT6=1"]))
        toolkit_link_deps.append(qt6)
    if gtk4:
        system_deps.append(dependency(cflags=gtk4.public_cflags))
        system_deps.append(dependency(cflags=["-DCX_WITH_GTK4=1"]))
        toolkit_link_deps.append(gtk4)

    # Linux AT-SPI2 adapter (mol/a11y/atspi) in two independent halves: libdbus
    # for the provider and libatspi for the live client check of
    # `app/todo --atspi`. The macros go into the global C++ flags so every
    # translation unit sees the same guarded declarations; a missing package
    # leaves that half out instead of failing the build (mingw has neither).
    if pkg_config("dbus-1", required=False):
        system_deps.append(dependency(cflags=["-DCX_WITH_ATSPI=1"]))
    if pkg_config("atspi-2", required=False):
        system_deps.append(dependency(cflags=["-DCX_WITH_ATSPI_CLIENT=1"]))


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


def check_stdwin_archive(archive):
    # stdwin is linked as a prebuilt archive, so a change *inside* it (a header
    # even more than a source) is invisible to this build: the runner hashes our
    # sources, finds nothing new and links the old archive. That turns a fix into
    # "still broken" and the compiler cannot help. Fail loudly instead.
    stdwin_root = os.path.dirname(os.path.dirname(os.path.abspath(archive)))
    std = os.path.join(stdwin_root, "std")

    if not os.path.isdir(std):
        return

    # The archive is a link into the build's content-addressed store, and a build
    # that changes nothing keeps the same target file: the link's own timestamp is
    # what says "the library was rebuilt after this source was edited".
    stamp = os.lstat(archive).st_mtime
    newest = None

    for dirpath, _, names in os.walk(std):
        for name in names:
            if not name.endswith((".h", ".cpp")):
                continue

            path = os.path.join(dirpath, name)

            if newest is None or os.path.getmtime(path) > os.path.getmtime(newest):
                newest = path

    if newest is not None and os.path.getmtime(newest) > stamp:
        raise SystemExit(
            f"build.py: {archive} is older than {newest}\n"
            f"build.py: rebuild the library first: cd {stdwin_root} && ./build libstd"
            " (add --target/-B for a cross build), then build again"
        )


libstd = stdwin_library()
check_stdwin_archive(libstd)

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
# Localization catalogs and the generator itself are inputs too: editing
# loc/<locale>.json or molc.py must rerun the generator even when no tree
# changed.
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
    inputs=view_trees + localization_catalogs +
    [os.path.join(root, "tools", "molc", "molc.py")],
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

# ---- embedded font blob ------------------------------------------------------
# The committed DejaVuSans.ttf is rendered into a C++ byte array in $(B)/gen and
# compiled into libmol, so every binary carries its font: the SDL_ttf backend
# loads the bytes and CX_FONT_PATH remains an experiment knob instead of the only
# way to get text. Generation is a pure function of the font bytes (tools/embed_font.py),
# so the source is reproducible and, like the molc headers, not committed.
font_source = "$(S)/mol/text/sdl_ttf/DejaVuSans.ttf"
font_label = "mol/text/sdl_ttf/DejaVuSans.ttf"
font_source_output = "$(B)/gen/DejaVuSans_ttf.cpp"
font_blob = command(
    name="font",
    inputs=[font_source],
    outputs=[font_source_output],
    cmd=[
        "python3",
        "$(S)/tools/embed_font.py",
        "gen",
        "--input",
        font_source,
        "--label",
        font_label,
        "--output",
        font_source_output,
    ],
    cwd="$(S)",
    descr="FN",
)

# ---- generated Vulkan shader blob --------------------------------------------
# The GLSL sources in mol/vk/shaders are the source of truth; this compiles them
# to SPIR-V and embeds the words in a translation unit (tools/embed_spv.py), so
# mol/vk needs no shader compiler and no `.spv` file at run time. A host without
# glslangValidator still builds: the blob is empty and VkRenderer::init() reports
# SKIP instead of the build failing.
spv_sources = [
    "$(S)/mol/vk/shaders/scene.vert",
    "$(S)/mol/vk/shaders/scene.frag",
]
spv_source_output = "$(B)/gen/vk_spv.cpp"
spv_blob = command(
    name="spv",
    inputs=spv_sources,
    outputs=[spv_source_output],
    cmd=[
        "python3",
        "$(S)/tools/embed_spv.py",
        "gen",
        "--root",
        "$(S)",
        "--output",
        spv_source_output,
    ],
    cwd="$(S)",
    descr="VK",
)

# Recursive: a module may nest (mol/text/sdl_ttf), one flat directory per
# module is the norm. Tests are picked up by suffix and share one binary.
#
# The Qt6/GTK4 embedding adapters are compiled only when pkg-config found their
# toolkit; without it the headers still provide inert stubs, so apps and tests
# that mention the classes keep building. Their *_ut.cpp files are always
# compiled: the pure key/geometry mapping is toolkit-free and tested everywhere.
#
# Qt5 is never part of the glob. Its adapter and tests are sources of the
# separate test-qt5 program below, because its pkg-config include root names the
# same <QtCore/...> paths as Qt6's: in this one binary Qt5's flags would either
# lose (qt5.cpp built against Qt6 headers) or win for both (qt6.cpp built against
# Qt5 headers). qt5_ut.cpp is still compiled into the main suite, where
# CX_WITH_QT5 is undefined: there it contributes the toolkit-free map tests and
# the honest skip line.
toolkit_sources = {
    "$(S)/mol/host/qt6.cpp": bool(qt6),
    "$(S)/mol/host/gtk4.cpp": bool(gtk4),
    "$(S)/mol/host/qt5.cpp": False,
    "$(S)/mol/host/qt5_ut.cpp": False,
}
mol_sources = [
    source
    for source in sorted(build.glob("$(S)/mol/**/*.cpp"))
    if toolkit_sources.get(source, True)
]
mol_unit_sources = [source for source in mol_sources if source.endswith("_ut.cpp")]
mol_library_sources = [source for source in mol_sources if not source.endswith("_ut.cpp")]

# The generated blob is a library source, not a glob match. Its `inputs` pin the
# committed font and the hand-written header so either one recompiles it; the
# explicit `font_blob` dependency keeps the producer in the graph.
mol_library_sources.append({
    "src": font_source_output,
    "inputs": [font_source, "$(S)/mol/text/sdl_ttf/embedded_font.h"],
})

# Same for the shader blob: the sources and the hand-written declaration header
# are its inputs, and the explicit `spv_blob` dependency keeps the producer in
# the graph.
mol_library_sources.append({
    "src": spv_source_output,
    "inputs": [*spv_sources, "$(S)/mol/vk/spv.h"],
})

libmol = library(
    name="libmol",
    srcs=mol_library_sources,
    output="$(B)/libmol.a",
    includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
    deps=[generate, font_blob, spv_blob, *system_deps],
)

test = program(
    name="test",
    srcs=[
        "$(S)/tst/test.cpp",
        *mol_unit_sources,
        # Compiled here without CX_WITH_QT5 (stubs): the map tests run in every
        # build and the suite prints an honest skip when Qt5 is absent.
        "$(S)/mol/host/qt5_ut.cpp",
        *sorted(build.glob("$(S)/app/*/*_ut.cpp")),
    ],
    output=f"$(B)/tst/test{exe_suffix}",
    deps=[libmol, *toolkit_link_deps],
    ldflags=[libstd],
    # The main suite compiles qt5_ut.cpp with the inert stubs: this define only
    # tells that file the adapter has its own binary, so it neither repeats the
    # honest skip nor claims Qt5 is missing. It carries no include paths.
    cflags=["-DCX_TEST_WITH_QT5=1"] if qt5 else [],
    includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
)

# Qt5 adapter gate: its own binary because Qt5 and Qt6 cannot share a process.
# Qt5 comes first in `deps` so its include root wins over the Qt6 flags libmol
# carries; the Qt6 pkg target is deliberately absent, so only libQt5* reach the
# link. Apps never see either. dev/build.sh runs this binary next to the suite
# and prints SKIPPED when pkg-config found no Qt5Widgets.
qt5_test = None
if qt5:
    qt5_test = program(
        name="test-qt5",
        srcs=[
            "$(S)/tst/test.cpp",
            "$(S)/mol/host/qt5.cpp",
            "$(S)/mol/host/qt5_ut.cpp",
        ],
        output=f"$(B)/tst/test-qt5{exe_suffix}",
        deps=[qt5, libmol],
        ldflags=[libstd],
        cflags=["-DCX_WITH_QT5=1"],
        includes=["$(S)", "$(S)/third_party/stdwin", "$(B)"],
    )

# Every app directory provides exactly one entry point. `main_win32.cpp` is the
# Windows-only spelling: it is discovered only for a Windows target, so the
# native build never tries to compile it (app/uia_client, the external UI
# Automation client of dev/uia.sh, is that case — it must stay a separate
# process with no cxmol code in it).
app_mains = sorted(build.glob("$(S)/app/*/main.cpp"))
if target_is_windows:
    app_mains += sorted(build.glob("$(S)/app/*/main_win32.cpp"))
app_mains.sort()

apps = []
for main_source in app_mains:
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

install(libmol, test, *([qt5_test] if qt5_test else []), *apps)
