import os

import build

root = os.path.dirname(os.path.abspath(__file__))

build.cxxflags += [
    "-std=c++26",
    "-W",
    "-Wall",
    "-O2",
    "-g",
    "-fno-omit-frame-pointer",
]

build.includes = [
    "$(S)",
    "$(S)/third_party/stdwin",
]

# System libraries are discovered once here, so module owners never edit this
# file to add a dependency. Disabled interfaces contribute no flags; sources
# guard themselves with __has_include.
sdl3 = pkg_config("sdl3", required=False)
freetype = pkg_config("freetype2", required=False)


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

mol_sources = sorted(build.glob("$(S)/mol/*/*.cpp"))
mol_unit_sources = [source for source in mol_sources if source.endswith("_ut.cpp")]
mol_library_sources = [source for source in mol_sources if not source.endswith("_ut.cpp")]

libmol = library(
    name="libmol",
    srcs=mol_library_sources,
    output="$(B)/libmol.a",
    includes=["$(S)", "$(S)/third_party/stdwin"],
    deps=[sdl3, freetype],
)

test = program(
    name="test",
    srcs=[
        "$(S)/tst/test.cpp",
        *mol_unit_sources,
        *sorted(build.glob("$(S)/app/*/*_ut.cpp")),
    ],
    output="$(B)/tst/test",
    deps=[libmol],
    ldflags=[libstd],
    includes=["$(S)", "$(S)/third_party/stdwin"],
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
        output=f"$(B)/app/{name}",
        deps=[libmol],
        ldflags=[libstd],
        includes=["$(S)", "$(S)/third_party/stdwin"],
    ))

install(libmol, test, *apps)
