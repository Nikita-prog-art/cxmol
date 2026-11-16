# cxmol

A native C++26 UI toolkit built on [stdwin](third_party/stdwin), with the
reactive model of `$mol` (atoms, fibers, display lists) implemented as
composited library code. No CSS, no runtime DOM, no golden screenshots: layout
and paint are deterministic and verified by invariants, display-list dumps and
frame/allocation counters.

Status: **M0** — a window-less (and optionally SDL3) counter app with a
clickable button, zero frames and zero allocations while idle.

## Requirements

Debian 13 packages only, no nix:

- `clang-22`, `llvm-ar-22`, `python3` (build and tests)
- `libsdl3-dev` (optional: the interactive host and the real window)
- `libfreetype-dev` (wired through pkg-config for later text backends)

`third_party/stdwin` is a submodule; its prebuilt `libstd.a` is required
(`clang-22` is the reference compiler; `clang-23` from nix is not used because
nix-glibc and apt libraries cannot be mixed safely at runtime).

## Build and test

```sh
./build                 # everything: libmol.a, .build/tst/test, app binaries
./dev/build.sh          # build + run the whole suite
./.build/tst/test       # run the suite directly (filter: -f MolMem)
./hello                 # prints hello from cxmol
./counter --headless    # the M0 slice as a self-check (exit 0 = gates hold)
./counter               # real SDL3 window, when SDL3 and a display exist
./dev/accept.sh         # the full M0 acceptance gate
```

`./dev/build.sh` resolves stdwin's `libstd.a` locally, or copies it from the
main worktree when run inside a linked worktree (see below).

## Layout

| Path | Contents |
| --- | --- |
| `mol/mem` | `Mem<T>` atoms with lazy/deduplicating recompute, `Pool` lifetimes, subscriptions, `same()` equality cutoff, `Fiber` (64–256 KB stack tasks) |
| `mol/action`, `mol/frame` | non-memoized `Action`, frame queue, `schedule(deadline)`, `request_frame()`, frame/action counters |
| `mol/paint` | frozen `geom.h`/`canvas.h`, `DrawList` (`rect`, `round`, `clip`, `text`, `image`) and its deterministic dump |
| `mol/raster` | CPU RGBA8 rasterizer: exact rect coverage, 8×8 sampled AA rounds, clip scissor, zero allocation per command |
| `mol/text` | `TextBackend` interface and a deterministic stub (8/10/4/16 metrics, greedy line breaking) |
| `mol/host` | `Host` interface, scriptable `HeadlessHost`, `SDL3Host` (compile-time guarded) |
| `mol/view` | view tree, manual `bind()`, measure/arrange/paint, hit testing, event bubbling, dirty→one-frame coalescing |
| `mol/time` | frozen shared monotonic clock (`nowUs`, `foreverUs`, `noWaitUs`) |
| `app/hello`, `app/counter` | the smoke binary and the M0 vertical slice |
| `dev/M0.md` | the M0 working contract: ownership, public surface, invariants, gates |

Unit tests are `*_ut.cpp` next to the code, using stdwin's `STD_TEST_SUITE` /
`STD_TEST` with inline expectations. Golden files are forbidden.

## Worktrees

Parallel work uses linked worktrees with submodules populated from the local
gitdir (offline):

```sh
dev/wt.sh .wt/feature feature   # creates .wt/feature on a new branch
cd .wt/feature
./dev/build.sh                  # copies libstd.a from the main worktree
```

## Documentation

- [PLAN.md](PLAN.md) — the milestone plan (M0…M3) and project bans.
- [dev/M0.md](dev/M0.md) — the M0 contract and acceptance gates.
- [STYLE_PRJ.md](STYLE_PRJ.md) — project style deviations (namespace `cx`, `CX_`
  macros, `stl::` containers, `StringView` over `std::string`).
- [third_party/stdwin/STYLE.md](third_party/stdwin/STYLE.md) — the shared style.

## Known M0 limits

- `mol/raster` does not draw text yet: text commands live in the display list
  and are rasterized when a real `TextBackend`-aware rasterizer lands (M1).
- Clip edges are whole-pixel scissors, not antialiased.
- Hex editor aside: only one host (headless/SDL3) and one renderer (CPU) exist;
  the GL/Win32 seam is M2.
- The reference compiler is apt `clang-22` (the plan's original command used nix
  `clang-23`; nix cannot be mixed with apt SDL3/glibc at runtime).
