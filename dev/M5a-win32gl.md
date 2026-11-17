# M5a — interactive Win32 + GL: windowed WGL surface, GL idle/shot gates

Track: Win32-GL. Branch `wt-5b-win32gl`, base master `224e3a4`. Scope: finish the
interactive Win32 OpenGL path that M4e left as a documented deviation.
`app/todo --gl` on Windows now opens the normal interactive loop on the host's
own HWND through a windowed WGL 3.3-core surface, `--win32-idle --gl` runs the
scripted sequence through the real GL present path, and `--win32-shot=<path>
--gl` captures the GL frame with `glReadPixels` before `SwapBuffers`.

Everything is additive to M0–M4e: the CPU present path stays the default and is
untouched when `--gl` is absent, no scene/layout code changed, and
`./dev/accept.sh` still prints `M0 ACCEPTED` / `M1 ACCEPTED`.

## 1. API

### `Win32Host` (`mol/host/win32.h/.cpp`)

`Win32Host` overrides the three `Host` GL hooks (the same interface SDL3Host
implements, so `app/todo` stays host-agnostic):

| API | Contract |
| --- | --- |
| `bool enableGl() noexcept override` | Creates the WGL context on first use (`ensureGl()`), wraps the host HWND/DC/context in a `Win32WindowGlSurface`, loads the `gl::Api` table through the surface. Idempotent; false when the window is gone or WGL is unavailable. The CPU path keeps working after a false. |
| `gl::GlSurface* glSurface() noexcept override` | The host-owned windowed surface, null before `enableGl()`/on failure. Lives until the host is destroyed. |
| `bool glReady() const noexcept override` | True when the surface exists and the WGL context is current-able. |
| `bool readGlPixels(stl::Buffer& rgba) noexcept` | Reads the **default framebuffer 0** back buffer with `glReadPixels(0, 0, w, h, RGBA, UNSIGNED_BYTE)` and flips the rows in place, so `rgba` is a top-down RGBA8 image of exactly `pixelSize()`. False without a current GL surface, an empty extent, or a GL error. Capture helper, not a frame-path call. |
| `u64 glSwapCount() const noexcept` | Number of `SwapBuffers` calls (`glSwapBuffers()`), so a test can prove an idle window swaps nothing. |

`WM_PAINT` no longer blits the retained CPU DIB once `enableGl()` succeeded:
that DIB is a stale CPU frame and would paint over the GL window. A host that
never enabled GL is unchanged.

The new class lives in `mol/host/win32_gl.h/.cpp` next to the offscreen
`Win32GlSurface`:

| `Win32WindowGlSurface` | Contract |
| --- | --- |
| `explicit Win32WindowGlSurface(Win32Host&)` | Borrows the host; does not own the HWND, DC or context. |
| `bool init() noexcept` | `host.ensureGl()` plus a non-empty client rectangle. |
| `makeCurrent()` | `host.glMakeCurrent()` (`wglMakeCurrent` on the host DC/context). |
| `getProcAddress()` | The same `wglGetProcAddress` + `opengl32` export resolver the offscreen surface uses. |
| `width()/height()` | Physical client pixels (`pixelSize()`). |
| `framebuffer()` | `0` — the window, not a private FBO. |
| `present(Rect)` | No-op; the GL frame reaches the screen through `swap()`. |
| `swap()` | `host.glSwapBuffers()` = `SwapBuffers(windowDc)`. |

### `GlRenderer` (`mol/gl/renderer.h/.cpp`)

| API | Contract |
| --- | --- |
| `void setContentScale(f32)` / `f32 contentScale()` | Scale between the draw list's logical coordinates and the surface's physical pixels. `draw()` keeps `u_size` (and therefore the ortho projection, damage rects and clips) in logical units and multiplies only the viewport and the scissor conversion by the scale. Default `1.0`; values outside `(0, 8]` reset to 1. Offscreen FBOs and the SDL path (scale 1) are unaffected. |

## 2. WGL setup

`ensureGl()` was already in place for the offscreen checks and is reused
unchanged: `opengl32.dll` loaded with `LoadLibraryW`, `wgl*` entry points from
its export table, `ChoosePixelFormat`/`SetPixelFormat` on the host window DC
(`PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER`, 32-bit RGBA,
24-bit depth, 8-bit stencil), a legacy `wglCreateContext` first, then
`wglCreateContextAttribsARB` asking for 3.3 core (forward-compatible first,
core-only as fallback). The legacy context stays current when the driver
declines `glCore() == false`; both cases work for the renderer (the shader is
`#version 300 es`, accepted by a 3.3 core context and by drivers exposing
ARB_ES3_compatibility; the box here reports a real 3.3+ core context).

The windowed surface adds no GL setup of its own: the context, DC, pixel format
and resize handling all belong to `Win32Host`. A hidden window (`WS_VISIBLE`
off) creates and makes current a context normally, and `SwapBuffers` on a hidden
double-buffered window succeeds — the context's default framebuffer exists
regardless of visibility. That is what makes the gates work without a window on
the user's desktop.

## 3. Interactive loop and DPI

`app/todo/main.cpp` `runInteractive(host, useGl)` no longer has a `_WIN32`
carve-out: it calls `host.enableGl()` + `host.glSurface()`, initializes
`GlRenderer`, sets the bricks text backend, and paints each frame with

```
scene.arrange(host.size())        // logical points
root.paint(drawList)              // top-left logical coordinates
root.takeDamage(damage)
glRenderer.draw(drawList, damage.rects(), damage.count())   // scissored
host.glSurface()->swap()          // SwapBuffers
```

Idling is unchanged: `host.wait(root.frame().nextDeadline())`, so the Win32
message pump (`MsgWaitForMultipleObjectsEx`) blocks and `--gl` costs 0 % CPU
while idle — the same path as the CPU window.

Because a Win32 client area is `size() * dpiScale()` physical pixels while the
scene is laid out in logical points, `runInteractive` sets
`glRenderer.setContentScale(host.dpiScale())` after `init()` and after every
`Resize` event (which is also how `WM_DPICHANGED` arrives). The renderer then
covers the whole physical client area with a logical coordinate space, so layout
does not shrink on a 125 % display. If a host cannot give a GL surface, the app
prints one note and keeps the CPU present path; it no longer exits.

## 4. `todo --win32-idle --gl`

The M4e scripted sequence (focus the input, type `buy milk`, submit with Enter,
click Add with an empty draft, toggle, delete) runs unchanged through a real
hidden `Win32Host`; only the per-frame present differs: `GlRenderer::draw` +
`swap()` instead of `rasterize` + `present()`. Frames are counted by the same
`pump()` closure, so the 1..2-frames-per-interaction budget is still enforced,
and the idle window additionally asserts that no GL swap happened.

One machine-readable line, and nothing else on stdout:

```
todo win32-idle ok frames=6 idle_frames=0 idle_actions=0 click_frames=1..1 idle_pool_alloc_delta=0 renderer=win32+gl
```

- `renderer=win32+gl` (the same identity `--compare`/`--bench4k` print) instead
  of `renderer=win32`; the CPU run is byte-identical to M4e.
- `idle_frames=0 idle_actions=0 idle_pool_alloc_delta=0` are required, as
  before, and `glSwapCount()` must not move during the idle wait.
- Any failed scripted assertion, a frame outside 1..2, idle work, a swap while
  idle, or a missing GL surface exits non-zero (the GL variant returns 2 when
  the windowed surface cannot be created — the gate then fails loudly instead of
  silently exercising CPU).

## 5. `todo --win32-shot=<path> --gl`

The deterministic six-row scene is arranged, painted and drawn through
`GlRenderer` into the default framebuffer of the hidden window. The capture then
reads the **back buffer** with `glReadPixels` (via `Win32Host::readGlPixels`)
**before** `SwapBuffers`, flips the rows to top-down RGBA8 and writes the same
24-bit bottom-up BI_RGB BMP the CPU path writes (`Win32Host::writeBmp`). A
windowed GL surface is the compositor's, not GDI's, so a `BitBlt` of the window
DC would read a stale or black surface and is not used.

```
todo win32-shot ok path=C:\Users\pc\AppData\Local\Temp\cxmol-gl-2\todo-shot-gl.bmp width=1250 height=875 nonblank=950650 capture=backbuffer renderer=win32+gl
```

- The line keeps the CPU shape (`path`, `width`, `height`, `nonblank`) and
  appends `renderer=win32+gl`; the CPU line is unchanged (`capture=window` or
  `capture=dib`, no renderer field).
- `width`/`height` are physical client pixels (1250×875 for the 1000×700
  logical default at 125 % DPI), the same extent the GDI capture reports.
- `nonblank` counts pixels whose RGB differs from the top-left pixel (pixel
  variety, not merely one colour); a uniformly coloured frame exits non-zero.
- The window stays hidden for the GL shot: the back buffer does not need a
  visible window, and no `WM_PAINT` blit can mix a stale CPU frame into the
  capture. It is closed by the host destructor.
- `--win32-shot --gl --text=dwrite` also works: the renderer uses
  `bricksTextBackend()`, so the DirectWrite track's glyph masks flow through the
  GL atlas.

Visual check of `.tmp/win32-shot-gl.bmp`: page background, title block, input,
blue Add button, six rows with toggle/delete buttons. With the default cross
build the glyphs are the deterministic stub's tofu blocks (no SDL_ttf), exactly
like the CPU capture; with `--text=dwrite` they are real glyphs.

## 6. Gates (`dev/win.sh`)

The M4e gates (test.exe incl. DirectWrite staging and the whole suite, the
dwrite `--win32-idle`/`--win32-shot` pair with the different-pixels check,
`--compare`, `--bench4k`, hello, UIA suites) are untouched. One isolated block is
added after the DirectWrite shot, with its own Windows temp directory and log
files so another track can add its own block without conflict:

```
todo.exe --gl --win32-idle
    requires `^todo win32-idle ok `, renderer=win32+gl, idle_frames=0,
    idle_actions=0, idle_pool_alloc_delta=0, click_frames within 1..2,
    and no "using the CPU path" note on stderr.

todo.exe --gl --win32-shot=<%TEMP%\cxmol-gl-<pid>\todo-shot-gl.bmp>
    requires `^todo win32-shot ok path=`, renderer=win32+gl, positive
    width/height/nonblank, a `C:\...` path, copies the BMP into
    .tmp/win32-shot-gl.bmp, checks the `BM` header and size > 1000 bytes,
    then removes the Windows temp dir.
```

`CX_NO_TEST=1 ./dev/win.sh` still skips the native runs.

## 7. Unit tests

- `mol/host/win32_ut.cpp`, `HostWin32::HiddenWindowGlSurfaceUsesTheDefaultFramebuffer`
  — hidden 160×120 host: `glSurface()` is null before, `enableGl()` true,
  `glReady()` true, `framebuffer() == 0`, `makeCurrent()`, `glClear` into the
  default framebuffer and a `glReadPixels` of the centre pixel, then
  `readGlPixels()` into a top-down buffer (same colour), one counted `swap()`,
  `glGetError() == 0`, and `enableGl()` is idempotent. The window keeps
  `WS_VISIBLE` off for the whole test.
- `mol/host/win32_ut.cpp`, `HostWin32::GlIdleWaitRunsNoFrames` — GL host with an
  empty queue: one `wait(now + 60 ms)` blocks out the deadline and changes no
  present count, no swap count, no `frameNeeded()`; `poll()` finds nothing.
- `mol/host/headless_ut.cpp`, `HostHeadless::NoGlSurfaceKeepsTheCpuPath` — the
  native (Linux) guard: a host without a GL surface reports
  `enableGl() == false`, `glSurface() == nullptr`, `glReady() == false` through
  the `Host` interface and still presents through the CPU path, so
  `todo --gl` falls back instead of failing.

The Win32 tests are `#if defined(_WIN32)` and only run in the cross-built
`test.exe`; the native suite stays byte-identical across runs.

## 8. Verification (this box, Intel Iris Xe, 125 % scale)

```
JOBS=4 ./dev/build.sh     # OK: 321 (native), 0 ERR
./dev/accept.sh           # accept: suite: OK: 321, M0 ACCEPTED / M1 ACCEPTED, suite byte-identical 3x
JOBS=4 ./dev/win.sh       # green, "Windows gate passed"
```

Windows gate summary lines:

```
test.exe: OK: 306
test.exe: win32host: window gl=200x150 swaps=1
test.exe: win32host: gl idle presents=0 swaps=0
todo.exe: todo compare ok renderer=cpu,win32+gl canvas=800x600 pixels=480000 mean_abs_diff=0.428 diff_fraction=0.0041 gl=3.3.0 - Build 32.0.101.7088
todo.exe: todo bench ok renderer=win32+gl ... p50_us=1373 p95_us=2536 max_us=3823
todo.exe (gl):   todo win32-idle ok frames=6 idle_frames=0 idle_actions=0 click_frames=1..1 idle_pool_alloc_delta=0 renderer=win32+gl
todo.exe (gl):   todo win32-shot ok path=C:\Users\pc\AppData\Local\Temp\cxmol-gl-3\todo-shot-gl.bmp width=1250 height=875 nonblank=950650 capture=backbuffer renderer=win32+gl
win32-shot (gl): .tmp/win32-shot-gl.bmp (3283054 bytes, 1250x875 nonblank=950650)
Windows gate passed
```

The GL BMP is 3 283 054 bytes (54-byte header + 875 rows × 3752 bytes), the
same size as the CPU capture of the same extent (`nonblank=950706`) and the
DirectWrite capture (`nonblank=949743`); the GL/CPU difference is antialiasing
on the SDF edges, the same magnitude `--compare` already tolerates.

## 9. Deviations and gotchas

- **Text is magnified, not re-rasterized, at non-100 % DPI.** The renderer's
  glyph atlas is built from `TextBackend` masks at the logical style size; with
  content scale 1.25 the quads are sampled 1.25× larger, so glyph edges are
  slightly softer than a native-resolution raster. Shapes are SDF-based and stay
  crisp. Building a DPI-scaled atlas (scale the mask size, keep the logical quad)
  is the follow-up, not part of this mission.
- **The renderer gained one additive method.** `GlRenderer::setContentScale` is
  the minimal way to draw a logical-coordinate scene into a physical window;
  without it a 125 % display would either shrink the layout or draw only the
  bottom-left 1000×700 of the 1250×875 window. Default 1.0 keeps every existing
  gate bit-identical.
- **The GL shot reads the back buffer, so `SwapBuffers` comes after the read.**
  Reading after the swap would capture the previous frame (or an undefined one);
  the app therefore swaps only at the end of the capture. On a hidden window the
  swap has no visible effect.
- **`WM_PAINT` is suppressed once GL is enabled.** Otherwise the retained CPU
  DIB would be blitted over the GL window on every expose (`showNoActivate`,
  occlusion, resize). A `--gl` run that falls back to CPU never calls
  `enableGl()`, so its `WM_PAINT` still blits.
- **No automatic gate opens the interactive `--gl` window.** That loop runs until
  a quit event; the gate uses the same pump/render/swap code through
  `--win32-idle --gl` (hidden) and the real GL capture through
  `--win32-shot --gl`. A human `todo.exe --gl` is the visual check.
- **Hidden windows and WGL.** A hidden window creates a context, renders to its
  default framebuffer and reads the back buffer back correctly on this driver.
  The gates rely on that; a driver that refuses it makes `enableGl()`/the capture
  fail loudly (non-zero, distinct messages) rather than silently producing a
  blank BMP.
- **WSL interop.** A `.exe` started from WSL cannot open `\\wsl.localhost`
  paths; Windows paths and `%TEMP%` are used, and env vars reach the Windows
  process only through `WSLENV`. Hand-built probe `.exe` files must link
  `-static` (missing `libc++.dll` otherwise).
- **Ownership.** Only `mol/host/win32.h/.cpp`, `mol/host/win32_gl.h/.cpp`,
  `mol/host/win32_ut.cpp`, `mol/host/headless_ut.cpp`, `mol/gl/renderer.h/.cpp`,
  `app/todo/main.cpp`, `dev/win.sh` and this file were edited. No merge, push or
  README/PLAN/AGENTS/`dev/win.sh`-existing-gate changes.
