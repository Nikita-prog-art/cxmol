# cxmol — backlog

## Done

Closed by a merged gate; numbers come from the merge run. A done item keeps only
what the gate proves — the historical detail lives in the commit.

- **B23 — One matrix gate**
  `dev/matrix.sh` runs build → accept → win → atspi → molc, writes one log per
  step plus `report.md` with the numbers, prints PASS/FAIL naming the failed
  step, WARNs when 1-min load exceeds nproc/2, flags `--quick`, `--no-win`,
  `--no-atspi`, `--jobs N`. Quick 21.6 s, full matrix 50.7 s
  (agent run); merge run on a quiet machine: 354 native tests, 0 ERR, bench
  1440p p50 1521 µs / p95 2148 µs (max 2953), pango 1430/2136, 4K cpu p95
  3480 µs, sdl+gl 10782 µs, compare mean 0.837 / fraction 0.0208. Windows side
  of the matrix run: 333 tests, 0 ERR; 4K cpu p95 1927 µs, win32+gl 9911 µs;
  compare mean 0.428 / fraction 0.0041. Not covered: the macOS gate; `--compare` prints no
  `max_abs_diff`; `--quick` still runs the AT-SPI client inside `accept.sh`.

- **B12 — Damage refinement**
  Overflow no longer collapses to `bounds()`: the pair of stored rects with the
  smallest area growth is united, `absorb()` takes the rects the grown box now
  touches, and `overflow()` still counts every capacity event. 9 edits keep
  1000 px² stored vs 1700 for `bounds()` and 4000 for the window; 13 edits in
  96×64 store 2112 px² vs a 6144 px² full repaint and the damaged render is
  byte-identical to the full one; 40 edits store 12384 vs 76800. `sizeof(Damage)`
  is still 152 bytes, NaN components are ignored. Gate: 6 new tests (9, 40 and
  13-edit cases, a 200-iteration seeded property over coverage/disjointness/
  determinism, raster pixel equality, fixed size) that fail on the old
  implementation (ERR 5). Not covered: multi-rect damage through a real GL
  context; the eviction is greedy, not globally optimal.

- **B26 — Property-test coverage**
  Seeded property tests for the a11y snapshot diff (3 seeds × 60 random trees:
  every event justified by a changed channel, count and focus→pre-order order
  exact; idempotence; overflow stops exactly at 256) and for GL batching
  (3×80 random lists: one batch per non-empty scissor run, 4 vertices per
  command, no empty batches; 2×60: a per-row pixel model over a 128×96 readback
  matches command order and clip bounds). Injections prove the gates: a spurious
  `NameChanged` gives 9 ERR, no flush on a clip change gives 1 ERR, ignoring the
  per-command scissor gives 3 ERR. No production bugs found. Not covered: a
  texture-change flush (the GL path has one shader/atlas), text in the pixel
  model, AA edges.

- **B9 — sdl_ttf metrics and font embedding**
  `TextBackend::lineAdvance()` is the seam: the default stays
  `metrics().advance` per code point, `sdl_ttf` overrides it with the shaped
  advances (kerning pairs included) so it is bit-identical to `measure()` and
  the size stamp is untouched. 12×`i` at 16 px is 48 px, not the nominal 168, so
  it is one line instead of four; 10×`W` on a 112 px line gives 7+3 instead of
  128 px of overflowing ink. The committed DejaVuSans is embedded:
  `tools/embed_font.py` renders it into `.build/gen/DejaVuSans_ttf.cpp`
  (759720 bytes, FNV-1a `0x4e78cd30`, never committed, double generation
  compared in `accept.sh`), `FT_New_Memory_Face` + `TTF_OpenFontIO` open the
  bytes, `CX_FONT_PATH` is only an override, and the file path is not opened by
  `sdl_ttf` at all. Gate: red before (ERR 2 for breaking, 15 for the file-only
  loader), 7 new tests. Not covered: Pango still breaks with the nominal
  advance; kerning across a word/space boundary is not in the line width; the
  default `todo` still opens the TTF because the Pango backend is built eagerly.

- **B19 — Cross-process UIA verification**
  `app/uia_client` is a separate `uia_client.exe` (Windows SDK only, no
  stdwin/libmol) that finds the provider window by pid, walks the tree,
  subscribes to focus / Name / Value / IsEnabled / structure and writes the edit
  value through `IValueProvider`. `todo --uia-provider` publishes, prints its pid
  and HWND, and applies queued requests on the app thread. The provider needed
  `IRawElementProviderAdviseEvents` and an extra
  `UiaRaiseAutomationEvent(UIA_StructureChangedEventId)`, because the dedicated
  structure handler never fires out of process and
  `UiaRaiseStructureChangedEvent` only accepts a null runtime id here.
  `dev/uia.sh` asserts distinct pids, `nodes=10` and all five channels (focus,
  name, value, enabled, structure) and fails otherwise: provider alone exits 3,
  a foreign pid exits 2, no structure route gives `structure=0`. Not covered:
  cross-process `Invoke` (the provider drains it, the client does not drive it),
  a `Text_TextChanged` subscription (B22), the gate is not wired into
  `dev/matrix.sh`, and it depends on the nix toolchain and stdwin's
  `.build-win`.

- **B24 — win.sh staging fragility**
  Staging is primary inside the worktree (`.tmp/win-stage`, `CX_STAGE_DIR`
  overrides), handed to Windows as a `\\wsl.localhost\<distro>\…` path through
  `WSLENV` and verified from the Windows side with `cmd.exe /c dir /b` before it
  is used, so `/mnt/c` is only read. Both fallbacks stay and were exercised: a
  `%TEMP%` copy made by `cmd.exe` itself and the committed font's UNC path. Every
  interop call runs from `/mnt/c`, so `cmd.exe` never starts in a UNC cwd and the
  banner is gone at the source; BMP outputs stay in `%TEMP%`. The gate prints
  `staging: dir=… windows=… source=worktree|temp|worktree-source window_cwd=…`.

- **B8 — String editing gaps**
  `Key` carries printable punctuation and `cx::keyAscii(key, mods)` /
  `keyFromAscii()` is the one US-layout table every ASCII backend maps through
  (SDL3, Qt6, GTK4, Win32 `VK_OEM_*`); a host that knows the character fills
  `Event::text` and the widget prefers it. `setValue()`, the composition preview
  and insertions truncate on an editing-cluster boundary, so `Value()` never ends
  mid-sequence. Home/End are logical line edges, Delete removes the next cluster,
  selection is an anchor+caret drawn as one translucent `Rect`
  (`Theme::selection`), and `Ctrl+A/C/X/V` go through the process-wide
  `mol/host/clipboard.h` seam (4096 bytes, SDL3/Win32 system backends). The cursor
  moved to `mol/host` (`Host::setCursor`, no-op default; SDL3 caches `SDL_Cursor`,
  Win32 re-applies on `WM_SETCURSOR`). Gate: 40 new native tests (26 String edit,
  4 key, 4 clipboard, 3 cursor, host mappers), red before per part (5/5/4/10/3/1
  ERR), suite 3× byte-identical. Two host bugs fell out: SDL3 inserted ASCII
  twice (`KEY_DOWN` + `TEXT_INPUT`) and Windows VK values collide with ASCII
  (`VK_DELETE = 0x2E = '.'`), so named keys resolve before the printable
  fallback. Not covered: a visible SDL3 cursor (the offscreen driver refuses
  system cursors), the Win32 clipboard round trip through another application,
  mixed-direction selection, mouse drag/double-click/Ctrl+arrows, a system
  clipboard for Qt6/GTK4, keypad and non-US OEM keys, selection in a11y (B18).

- **B5 — DPI-scaled GL glyph atlas**
  The GL atlas key is (text backend epoch, `style.size × contentScale` in 1/64
  physical px, code point); on a miss the run is shaped and rasterized at the
  physical em and quads are placed with `floor(point × em) + glyph.x`, while the
  scene stays logical and viewport/scissor physical. A backend whose metrics do
  not respond to `TextStyle::size` (the stub) keeps its logical mask and is
  magnified instead of shrinking. `todo --compare --scale=1.25|1.5|2.0` renders
  the CPU list at that density with a scaled text backend against a physical GL
  FBO, and `accept.sh` runs all three. Gate mean ≤ 4/255, fraction ≤ 3 %:
  1.00 0.723 / 2.00 %, 1.25 0.692 / 1.78 %, 1.50 0.552 / 1.67 %, 2.00 0.561 /
  1.39 % (was 0.837 / 0.0208 at 1.0). 4 new unit tests; red before re-rasterizing
  (1 ERR). Honest limit: a magnified atlas still fits the 3 % compare budget, so
  the unit test is the hard gate; the SDF AA band is still one logical pixel,
  masks are per code point (no kerning inside a mask), `--scale` is [1, 4], and
  the Windows gate still compares at 1.0 only.

- **B15 — Live interactive GL on a real display**
  `dev/live.sh` opens a visible SDL3+GL window on WSLg's Wayland (960×600), counts
  4 frames / 4 swaps, captures a non-blank back buffer (487 598 differing pixels,
  500 colors, BMP→PNG under `.tmp/`) and samples idle CPU from `/proc/<pid>/stat`:
  0 ticks over 3 004 ms = 0.00 % (1 s settle). The Windows half runs
  `--win32-idle --gl` and `--win32-shot --gl` through WSL interop in the Console
  session (frames=6, swaps=7, idle 0/0/0, 950 650 non-blank pixels). Two real
  bugs surfaced: SDL refuses a GL context on a window created without
  `SDL_WINDOW_OPENGL` (the offscreen driver had masked it for every headless GL
  gate), and linking GTK4 into app binaries deadlocks SDL's libdecor (which
  dlopens GTK3) — toolkits now link into `test` only. Red before: no `dev/live.sh`,
  `--live-idle` unknown, the SDL probe returns nil, the app hangs on Wayland.
  Not covered: the gate does not "look with eyes" (a visible window, real swaps
  and a non-blank buffer are the proof), Windows idle CPU is counters only,
  HiDPI > 1.0 and the live damage path are not exercised.

- **B20 — AT-SPI cache**
  `Cache.GetItems` returns one item per accessible object in the current
  at-spi2-core signature `a((so)(so)(so)iiassusau)`, plus a `version` property and
  the `/org/a11y/atspi/cache` introspection object; `AddAccessible`/`RemoveAccessible`
  are emitted from the publish diff (identity is path + `View*`, a middle pre-order
  shift sends remove then add, the first publish is a baseline). The cache is built
  on the app thread inside `publish()` from the same snapshot, outside the snapshot
  mutex; `GetItems` only serializes it under the lock, so a warmed libatspi walk
  makes 0 provider calls against 23 per-property calls on 5 items. `stop()` clears
  snapshot and cache. A parked virtualized row now sets `View::a11yIgnored()`, so a
  deleted row leaves the accessible tree (its stale text was visible in
  `todo --a11y`). Gate: a second libdbus client on the private bus compares every
  item with per-property `GetRole/GetName/GetIndexInParent/ChildCount/Parent`,
  parses both cache signals and checks the removed path is gone:
  `cache_items=5 cache_after_add=9 cache_after_remove=5 cache_adds=4
  cache_removes=4 cache_getitems=6 cache_builds=13 cache_walk_calls=0
  cache_property_calls=23`; red before (empty `GetItems` -> exit 1). 8 new tests.
  Not covered: `Cache.Ready`/version 2, incremental item updates (the cache is
  rebuilt per publish, O(nodes) on the app thread), a 512-node `GetItems` bench,
  and a middle-of-tree path shift beyond the unit test.

- **B3 — SDL3 host on Windows has no UIA provider**
  Resolved as the backlog's documented rule, with the reason measured: SDL3 is
  not in the Windows target at all (the nix mingw-clang 23 sysroot has no
  `<SDL3/SDL.h>`, pkg-config only finds the native ABI, `dev/win.sh` links no
  SDL3), so `mol/host/sdl3.cpp` is the inert stub and there is no window to wrap.
  `HostSDL3::WindowsBuildHasNoSdl3Window` asserts `!hasSDL3()`/`!available()` and
  prints `sdl3: windows compiled=0 uia=win32-only`, and `dev/win.sh` fails unless
  that exact line survives — a future Windows build cannot silently gain an
  unprovidored SDL3 window. The correct wrapping for that day is also recorded:
  `SDL_SetWindowsMessageHook` is pump-level and never sees a *sent*
  `WM_GETOBJECT`, so the host must subclass the wndproc and answer with
  `UiaReturnRawElementProvider`. Not covered: the subclass path itself is
  untestable while SDL3 is absent from the cross target.

- **B22 — UIA text-changed assertion**
  Both UIA clients now subscribe to `UIA_Text_TextChangedEventId` through the
  generic `AddAutomationEventHandler` route (no dedicated handler exists) and
  assert arrival after the `IValueProvider::SetValue` write: `test.exe` reports a
  `textEvents` delta and `structure_rid_len=`, `uia_client.exe` counts `text` and
  `dev/uia.sh` fails on `text=0`. The null structure runtime id is a provider-side
  limitation, pinned rather than fixed: the provider must pass null and UIA hands
  the in-process handler its own empty SAFEARRAY, so the limitation is invisible to
  clients — both raises stay and the test asserts the event plus
  `StructureChangeType_ChildAdded`. Red before: omitting either subscription makes
  `win.sh`/`uia.sh` fail. Not covered: cross-process text pairs coalesce
  (`text=1..2`, only `>= 1` asserted); the provider raises text events
  unconditionally.

- **B16 — IME beyond composition**
  Qt6 bridges `QInputMethodEvent` into the `EmbedHost` queue (preedit, commit,
  and the `Cursor` attribute as `Event::textCaret` in UTF-8 bytes) and answers
  `inputMethodQuery` (`ImCursorRectangle`/`ImSurroundingText`/`ImCursorPosition`)
  from the published `String::caretRect()`; GTK4 bridges `GtkIMContext`
  preedit/commit, converts its character cursor to bytes and filters keys through
  the IM context. `String` snaps the preview caret to an editing cluster, paints
  it and commits the whole preview in one frame. Gate: `test EmbedIme` (7: 4 Qt,
  3 GTK) — preedit visible, commit inserted, published caret equals the painted
  one, exactly one frame per commit; four injections (no Qt bridge, no GTK
  bridge, no caret, no wheel delta) turn it red. Not covered: a live system IME
  (ibus/fcitx), a real `GtkIMContext` without a display, GTK preedit attributes
  and surrounding text, and a candidate window.

- **B25 — Ungated GTK controller field reads** (partially closed)
  The Qt half is gated with real toolkit events: `QWheelEvent` (direction and
  exactly one notch), `QMouseEvent` (hover + focus), `QKeyEvent` (typing,
  Backspace) through the widget into `ViewRoot`, with a wheel-delta injection
  proving the gate. The GTK half stays ungated by API, not by effort: GTK4 has no
  public `GdkEvent` constructors, so the ~10 lines per controller that read fields
  off a `GdkEvent` cannot be driven from a test — the `dispatch*` entry points are
  covered and the field reads are compile-checked only (recorded in §15).

- **B10 — Pango glyph raster cache**
  `rasterize()` no longer reloads every glyph: A8 rasters are cached by (face
  identity, 26.6 size, glyph id | codepoint, with `byCodepoint` in the key so an
  id and a codepoint never collide). Capacity is fixed — 256 entries in a
  256 KiB arena of 1 KiB cells (first fit, backward-shift deletion, no
  tombstones), strict LRU, eviction frees cells in place, no allocation on a hit,
  and the cold and warm paths share one `blendMask()` so byte equality holds by
  construction. `GlyphCacheStats`/`clearGlyphCache()` expose it. Gate: warm draws
  make `rasterLoads == 0`; 320 ids keep `entries <= 256` and `bytes <= 262144`
  with `evictions >= 64`; the whole shape corpus × {16, 24} px is byte-identical
  cold, warm and after a clear; a 640×320 DrawList frame is identical cold vs
  warm with `allocations == 0`; 5 new tests, red before (4 of 5). Numbers: pango
  1440p p95 2072/2267 → 1141/1104/1233 µs (accept 1205, gate 4500), 4K cpu p95
  3784 → 2354/2504 µs; the 57-glyph microbench goes 123 µs cold → 3–5 µs warm
  with 0 FT loads on 400 warm draws. Not covered: dwrite (Pango is Linux-only),
  rasters bigger than the whole arena and non-GRAY FreeType modes bypass the
  cache, and RSS is bounded by fixed arrays rather than measured.

- **B13 — GL atlas parity**
  The GL atlas key is (font epoch, physical em ×64, shaped glyph id + kind tag):
  each shaped glyph is rasterized from its own id through a one-glyph
  `ShapedText`, with a 2 px left / 1 px right overhang cell carried into the
  quad, and quads come from the run's `glyph.x`/advance, so kerning, ligatures
  and RTL order match the CPU. `noGlyphId` keeps the pre-B13 codepoint path
  byte-identically (stub, sdl_ttf); the 1024² R8 atlas and its 4096-entry table
  stay bounded (4500 distinct ids keep it under 4096). `--script-scene` renders a
  ligature/Arabic/vocalized/mixed-bidi/Hebrew panel and `accept.sh` gates it
  through Pango at scale 1 and 1.25: 1.118 / 0.0125 → 0.751 / 0.0108 and
  1.019 / 0.0103 → 0.588 / 0.0083, while the sdl_ttf fallback stays 0.723 /
  0.0200. 5 new tests; red before (a codepoint key fails the two key tests). Not
  covered: SDF edges and linear filtering are unchanged by design, a fractional
  `glyph.x` is not snapped like the CPU's truncation, ink outside the cell margin
  is clipped, and the DWrite/Win32 GL compare was not run here.

- **B17 — Windowed GL gates**
  `--win32-shot --gl` keeps the window hidden and reads the default framebuffer
  with `glReadPixels` strictly before `swap()`; hidden and shown-non-activating
  captures measured byte-identical, so `showNoActivate()` left the GL path (the
  CPU/GDI path still needs it). `dev/win.sh` now requires `capture=backbuffer`,
  `swaps >= 1` after the read, and runs the shot twice demanding byte-identical
  BMPs (`win32-shot-gl2.bmp is byte-identical`, 3 283 054 bytes). `dev/shot.sh`
  turns a BMP into a PNG plus one PNG per `x,y,w,h` crop under `.tmp/` with
  python3 `zlib`/`struct` only (no ImageMagick CLI, no netpbm; ffmpeg and PIL are
  present but are not project requirements) and prints
  `size/pixels/differing/nonblank_share/colors`; it fails on a missing,
  unreadable, truncated, empty or flat BMP, and `--selftest` (7 cases) runs in
  `accept.sh`. Real numbers: Win32 1250×875, 950 650 differing, share 0.8692,
  56 colors; crop `0,0,640,120` → 0.4952; Wayland 960×600 → share 0.8465.
  README's release checklist carries the human-look recipe. Not covered: the eye
  (the script proves "not a flat frame"), Linux hardware GL (WSLg gives
  llvmpipe), HiDPI and multi-monitor.

- **B14 — Software-GL budget**
  One policy place, `mol/gl/budget.h`: `p95Budget60fpsUs = 16600`,
  `p95BudgetSoftwareGlUs = 25000`, `p95BudgetUs(renderer, vendor)` matching
  `llvmpipe`/`softpipe`/`software` case-insensitively; the ad-hoc `search(...)`
  branch in `runBench` and the hard-coded 16 600 in `accept.sh` are gone, and
  `todo --bench4k` prints `budget: renderer=<...> p95_limit_us=<...>` per
  renderer while `accept.sh` asserts against the app-reported limit. Hardware
  limits are unchanged. Gate: `budget_ut.cpp` (5 tests, both branches,
  case-insensitivity, the "soft" false positive); the hardware branch also runs
  live on Windows — `renderer=win32+gl p95_limit_us=16600` with
  `gl_renderer="Intel(R) Iris(R) Xe Graphics"`, p95 4142 µs. Honest limit: a
  software driver that does not name itself (e.g. "Microsoft Basic Render
  Driver") is gated at 16 600.

- **B21 — State sources and coordinates**
  `Disabled` moved from `Button` to `View`, so `a11yEnabled() == !Disabled()` is
  the one state source: `canFocus()` and `scrollable()` consult it and
  `setDisabled(true)` blurs, which makes Tab, clicks, `focus()` and the wheel skip
  any disabled node. `String` gives it meaning (no typing/IME/accessible write,
  no Tab stop, arrow cursor, muted paint, no caret), `List`/`Scroll` stop being
  wheel targets and drop the scroll indicator while keeping rows and offset.
  AT-SPI now refuses `Action.DoAction` on a disabled button (it used to reply
  true and silently drop the queued activation) and `EditableText.SetTextContents`,
  and `Application.GetApplicationBusAddress` returns the named empty constant
  `cx::atspiApplicationBusAddress` pinned by a test. Coordinates are pinned to
  paint: a paint probe records `bounds()` inside the production `ViewRoot::paint`
  and `paintTree()`, and those equal the display-list rect and the snapshot bounds
  with root origin 0,0 (client area); Win32 UIA adds `ClientToScreen` on its side.
  Gate: 6 new tests, red before (a "Button-only" patch gives 4 ERR plus a failing
  `atspi.sh`); live AT-SPI checks a disabled entry's `StateChanged/enabled=0`,
  refused edit and refused action; `win.sh` checks `IsEnabled=false`,
  `IsKeyboardFocusable=false`, a refused `ValuePattern.SetValue` and the restore.
  Not covered: a disabled list does not propagate to its rows, keyboard scrolling
  does not exist yet, and a disabled list is only unit/snapshot-tested, not live.

- **B6 — Full UAX#9 for mixed runs, mirroring, alignment**
  The text layer carries its own bidi: a compact `BidiClass` table,
  `bidiParagraphLevel()`, `bidiLevels()` (P2/P3, W1–W7, N1/N2, I1/I2, L1, no
  allocation — the caller's level array doubles as scratch), `lineVisualOrder()`
  and `reorderLine()` for whole-line L2, and `mirroredCodepoint()` for L4
  (~130 bracket/quote/math pairs). Stub and `sdl_ttf` resolve levels, reorder,
  restore logical order inside a cluster, recompute cumulative `x` and mirror
  odd-level code points; Pango takes `PangoItem::analysis.level`, reorders items
  through `lineVisualOrder` (falling back to `pango_reorder_items` past 64 runs)
  and stamps `Glyph::level`. `TextAlign{Start,End,Center}` plus
  `textAlignOffset()` is a brick property (`Label`/`String`/`Page` Start,
  `Button` Center) where Start/End follow the paragraph direction, and the
  `String` caret/selection map the logical byte offset through shaped
  `glyph.x` + `glyph.level` (one `shape()` into a 128-glyph stack scratch;
  `measure(prefix)` only remains for longer hints). Gate: 22 new tests
  (`TextBidi`, `TextBidiRules`, `BricksBidiAlign`, `BricksStringBidi`, Pango mixed
  runs), red before (6 ERR with the behaviour tests alone); `Glyph` is 28 bytes
  with no padding, so the Pango cache `memcmp` and determinism tests stay green,
  and the script compare scene is unchanged at 0.751/0.0108 and 0.588/0.0083.
  Counts: 557 native, 493 windows. Not covered: the full Bidi_Class and
  BidiMirroring tables (compact ranges plus a block fallback), explicit
  embeddings/overrides/isolates (treated as BN), the N0 bracket-pair rule, and
  DirectWrite shapes level 0, so Windows `--text=dwrite` does not reorder mixed
  RTL.

- **B27 — Vulkan 1.4+ path (dynamic rendering)**
  `mol/vk` now has two recorders behind one seam: the **classic** path (render
  pass + framebuffer + `vkQueueSubmit`, what a Vulkan 1.2 driver such as dzn
  needs) and the **modern** path (1.3 core `dynamicRendering` + `synchronization2`
  enabled through `VkPhysicalDeviceVulkan13Features` in the device-create pNext
  chain, `vkCmdBeginRendering`/`vkCmdEndRendering` with a
  `VkPipelineRenderingCreateInfo` colour format and no `VkRenderPass` or
  `VkFramebuffer` at all, explicit `vkCmdPipelineBarrier2` transitions
  (`UNDEFINED -> ATTACHMENT_OPTIMAL`, `ATTACHMENT_OPTIMAL -> TRANSFER_SRC_OPTIMAL`)
  because dynamic rendering has no implicit ones, `vkQueueSubmit2`, and push
  descriptors when the driver has them). The choice is by capability, not by
  platform: `mol/vk/vk_path.{h,cpp}` picks modern when the device reports either
  1.3 core dynamic rendering + sync2, or 1.2 with both KHR extensions, and
  `CX_VK_PATH=classic|dynamic|auto` forces a path (`auto` is the default; a
  forced-but-unsupported path is a named SKIP, never a silent fallback). Byte
  identity between the two paths is the contract, not a tolerance: an in-suite
  test, `todo --vk-identity` and a `--vk-dump` + `cmp` step in `dev/accept.sh`
  and `dev/win.sh` all require `diff=0`. Measured: lavapipe 1.4.359 runs
  `vk_path=dynamic` with `dynamicRendering,sync2,pushDescriptors` and
  `0.718/0.0200` (scale 1.5: `0.622/0.0188`), the Windows Intel Iris Xe runs the
  same path on 1.4.323 at `0.427/0.0041`, and both classic-vs-dynamic dumps are
  identical (1,920,000 bytes). Gate line keeps its prefix and appends
  `vk_path=`, `vk_api=`, `vk_features=`. Traps worth knowing: a promoted entry
  point resolves on a 1.4 loader even when the feature is off, so the unused
  spelling must be nulled or the call jumps to address 0;
  `vkEnumerateDeviceExtensionProperties` returns `VK_INCOMPLETE` and treating only
  `VK_SUCCESS` as success hides every extension; and the instance `apiVersion`
  bounds what may legally be used. A real **Vulkan 1.2** device is covered too:
  Mesa's dzn (ICD in `/usr/local/share/vulkan/icd.d`, `/dev/dxg` reachable only
  through `wsl.exe`) reports 1.2.359 and advertises `VK_KHR_dynamic_rendering` +
  `VK_KHR_synchronization2`, so `auto` takes the modern path (`0.717/0.0200`),
  `CX_VK_PATH=classic` records the render-pass path on the same hardware, and
  `--vk-identity` reports `diff=0`; `dev/accept.sh` runs all three and skips
  honestly without dzn. Counts: 565 native, 514 windows. Not covered: a 1.2
  device *without* those two KHR extensions (that fallback is fake-caps
  unit-tested only), the 1.4-core push-descriptor spelling (implemented, not
  exercised — both drivers advertise the KHR extension), and windowed Vulkan
  present/swapchain stays out of scope.

- **B2 — Qt5 embedding adapter**
  `mol/host/qt5.{h,cpp}` mirrors the Qt6 adapter on `EmbedHost`: a `QWidget`
  without `Q_OBJECT`/signals, `QImage::Format_RGBA8888` (byte-ordered, **not**
  premultiplied — a `widget->grab()` pixel check proves green=200, alpha=255),
  damage-limited present by copy, resize/DPI, mouse/wheel/key/focus through
  `cx::keyAscii`/`keyFromAscii`, `QInputMethodEvent` → `Composition*` with the
  `Cursor` attribute as `textCaret`, and `inputMethodQuery` from `setImeState()`.
  The real finding is packaging: Qt5 and Qt6 cannot share a process (the same C++
  symbols differ only in ELF version, and unversioned references resolve to
  whichever library loaded first — a probe SIGSEGVs in `QString::arg`), so Qt5
  links only into a separate `test-qt5` program (`build.py` keeps its flags
  private, `dev/build.sh` runs both) while the main suite compiles `qt5_ut.cpp`
  against inert stubs for the toolkit-free map tests. Gate: 21 `test-qt5` tests
  (9 map + 8 real-event adapter + 4 IME) plus the map tests in the main suite;
  red before (a disabled adapter gives `OK: 9, ERR: 12`); apps still carry no Qt
  in `DT_NEEDED` (`ldd`). Counts: 523 native, 463 windows, accept green. Not
  covered: a real Qt5 platform plugin (everything is `QT_QPA_PLATFORM=offscreen`),
  a system clipboard backend, preedit attributes, and live HiDPI.

- **B11 — Vulkan renderer**
  `mol/render` carries the renderer seam (`Renderer`/`Surface`) and one shared
  `SceneBuilder` (vertex batching, clip groups, R8 glyph atlas, `GlyphSink`);
  `GlRenderer`/`GlSurface` moved onto it with byte-identical output (same
  compare numbers, same test list). `mol/vk` is a headless Vulkan backend: one
  pipeline for SDF/round/text/fill, damage as scissor, offscreen `VkImage` with
  mapped readback, optional loader/headers (`__has_include`, `dlopen`), SPIR-V
  embedded at build time by `tools/embed_spv.py`. `todo --compare --vk` shares the
  comparison body with GL and prints an honest SKIP when no ICD is visible.
  Measured on lavapipe in-process: 0.717/0.0200 at 800×600 (GL 0.723/0.0200),
  0.620/0.0187 at scale 1.5; and on the real GPU through `wsl.exe` + dzn —
  `Microsoft Direct3D12 (Intel(R) Iris(R) Xe Graphics)`, **Vulkan 1.2**, which is
  why the backend uses a classic render pass instead of dynamic rendering (a
  1.3-only design looked green on lavapipe and dead on hardware). Merged on top of
  B13, so the shared builder keys the atlas by shaped glyph id (B13 semantics
  ported, `mol/gl` keeps no duplicated atlas code) and the script scene still
  measures 0.751/0.0108 and 0.588/0.0083. Gate: 31 new tests (12 `MolRender` + 19
  `MolVk`), the `--compare --vk` steps in `accept.sh`, and the deterministic
  SPIR-V blob check. Not covered: windowed present/swapchain (offscreen only), a
  Vulkan benchmark, validation layers, and on Windows mingw has no Vulkan headers,
  so the backend compiles to its SKIP path and only the GPU-free `VkModel` tests
  run there.

- **B18 — Caret, selection and granular edits**
  `EditableText.InsertText`/`DeleteText`, `Text.SetCaretOffset` and the five
  selection methods are served instead of refused: the provider validates, converts
  character offsets (code points) to bytes at the queue boundary and queues one
  `A11yTextEdit`; the app loop applies it through the `View::a11y*` seam, clamps to
  editing clusters (insert/caret round down, delete/selection grow to whole
  clusters), refuses on a disabled node and costs one frame. `TextChanged` now
  carries the minimal changed span (common prefix/suffix) plus the text, and
  `TextCaretMoved`/`TextSelectionChanged` are new event kinds; the snapshot carries
  `caret`/`selectionStart`/`selectionEnd`. UIA got a real though minimal
  `ITextProvider`/`ITextRangeProvider` (DocumentRange, GetSelection, GetText,
  bounds, CompareEndpoints, Move/MoveEndpointByUnit, ExpandToEnclosingUnit,
  Select/AddToSelection/RemoveFromSelection through `takeUiaSelection`). Two gaps
  the merge exposed and fixed: the `a11y*` edit seam bypassed B21's disabled state
  (now refused, pinned by the disabled-field test), and a varargs mismatch in the
  client summary (13 conversions, 14 arguments) crashed it with 0xC0000005. Gate:
  12 new tests, atspi `insert=4+5 delete=4+5 caret=8->3 selection=0,3->0
  edit_frames=8 spans=insert:4+5,delete:4+5` plus the B20 cache assertions and
  events `caret,selection`, uia `text=1 document=1 selection=1 caret=1
  selection_text="hello" document_text="hello from client"` with
  `applied_select=2`; red before (the methods answered false and the TextPattern
  was off). Counts: 535 native, 475 windows. Not covered: UIA has no
  InsertText/DeleteText and no caret event (caret maps to selection-changed),
  `CopyText`/`CutText`/`PasteText`/`SetAttributes` still refused, one selection
  slot, word/line/paragraph units are no-ops on a single-line field, and a refused
  edit on a disabled node is only unit-tested, not asserted live.

- **B7 — UAX#14 line breaking and cluster-aware splits**
  `breakLines` is one greedy pass over clusters with a last-opportunity record:
  an LB7/LB9/LB12/LB13/LB14/LB21/LB8a/LB28 subset, space runs skipped as whole
  clusters, forced splits keep base + marks + ZWJ sequences together and absorb a
  trailing hyphen/closer. O(n), no heap, deterministic. Gate: 12 new tests
  (TextBreak + a Pango Arabic case) that fail on the old implementation
  (ERR 10); a 400k-case scratch fuzz (not committed) found 0 invariant
  violations. Not covered: LB25 numbers, dictionary rules (Thai/Indic), the CJK
  ID class, mandatory BK/CR/LF breaks, a hyphen glyph at a soft break, LB19
  quotes, only ASCII SP is a delimiter; proportional backends still measure
  advance per code point.

- **B4 — Shaped-glyph ink**
  `Glyph` carries `u32 glyph` (last field, defaults to `noGlyphId`), so shaper
  indices survive into `rasterize()`: Pango stamps `pango_glyph_string` ids
  behind a font-program guard (`checkSumAdjustment`), DirectWrite stamps
  analyzer indices, stub/sdl_ttf keep the codepoint path byte-identically.
  `InkStats` counts glyph vs codepoint loads. Gate: recording tests (3 glyph /
  0 codepoint loads for "سلام"), joined vs isolated ink differs by ~30 % of
  pixels and repeats byte-identically, "لا" and "fi" collapse to one glyph at
  the same width; 7 new tests, red before (ERR 4); window gate `test.exe` 337.
  Not covered: the GL atlas is still keyed by codepoint (B13), sdl_ttf has no
  shaper, an id is only valid for the same font program, DWrite has no visual
  joined-form check, bidi stays at B6.

## Backlog

### Platform coverage

**B1 — CoreText backend and macOS run** · blocked on hardware
`mol/text/coretext` (`CTLine`/`CTRun` shaping, A8 ink), a native macOS suite and
`dev/mac.sh` becoming a real gate. `dev/mac.sh` already fails honestly without
the toolchain. macOS windowing goes through unchanged `SDL3Host`; document the
`SDL_WINDOW_METAL` vs `SDL_WINDOW_OPENGL` choice. Done when the suite runs on
macOS and `todo` opens a window there.

## How a backlog item is closed

Every item above needs, in this order:

1. a gate that fails before the change and passes after it — a new counter, a new
   assertion or a new line in `accept.sh`/`win.sh`/`atspi.sh`, never a stored image;
2. a run of the whole matrix on an unloaded machine, with the numbers pasted into
   the change report;
3. a note on what is still not covered (the honest-limitations section of the
   original track document);
4. no regression in: idle = 0 frames, ≤ 2 frames per interaction, 0 pool
   allocations per frame, byte-identical suite over three runs.
