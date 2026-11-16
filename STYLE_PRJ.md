# Project style settings

Per-project settings that the shared [STYLE.md](third_party/stdwin/STYLE.md)
delegates here.

- **Namespace.** Library code lives in namespace `cx`. Program code (`app/`) is
  not wrapped in a namespace, as the shared style says.
- **Macro prefix.** Project-owned macros use `CX_` (`CX_INSIST`, `CX_ASSERT`,
  `CX_NEVER`, ...). Third-party spellings (`STD_TEST_SUITE`, `STD_TEST`,
  `STD_INSIST`) keep their `STD_` prefix because they come from stdwin.
- **Formatter.** The root [.clang-format](.clang-format) is stdwin's formatter
  adapted to the apt clang-format 19: `BinPackParameters` and `ReflowComments`
  became booleans (`false`, matching one-parameter-per-line and no comment
  reflow), and three keys clang-format 19 does not know
  (`BinPackLongBracedList`, `RemoveEmptyLinesInUnwrappedLines`,
  `AllowShortNamespacesOnASingleLine`) were dropped. Re-sync it with stdwin's
  file once a clang-format 21+ binary is available. Run `clang-format -i` on
  every touched C++ file; the configuration is validated against clang-format
  19. stdwin's `style.py` post-pass is not copied, so the constructor brace rule
  (`:` on its own line, initializer list one per line, body brace on its own
  line) stays a review rule.
- **Tests.** Unit tests are `*_ut.cpp` files next to the code they cover, using
  `STD_TEST_SUITE` / `STD_TEST` from `<std/tst/ut.h>` with
  `using namespace stl;` at the top. Expectations are inline (`STD_INSIST`);
  golden files are forbidden.

## Deviations

- **C++26.** The build compiles with `-std=c++26`; the formatter file keeps
  stdwin's `Standard: c++17` setting, which only affects formatting decisions.
- **`stl::StringView` instead of `std::string`.** All text crossing a module
  boundary is `stl::StringView` (non-owning); use `u8"..."` literals. Ownership
  is explicit: whoever owns the bytes keeps them alive, or the text is built
  into a caller-provided `stl::Buffer`.
- **stl containers and pools instead of the C++ standard library.** No
  `std::string`, `std::vector`, `std::map`, `std::function`, `std::unique_ptr`,
  `std::shared_ptr`, `std::iostream` or `std::algorithm`. Use
  `stl::Buffer`, `stl::Vector`, `stl::StringBuilder`, the `stl::*Map`
  containers, `stl::ObjPool` / `stl::MemoryPool`, and `stl::IntrusivePtr`.
  This mirrors stdwin and is not a project-specific invention.
- **No exceptions in hot paths.** Frame, layout, paint and raster code never
  throws and never catches. Allocation comes from pools created before the
  frame, so an ordinary frame performs zero heap allocations. Fatal programmer
  errors use stdwin's `STD_INSIST` / `raiseError` and end the session; there is
  no recoverable-error control flow in the render loop.
- **`cx::f32`.** stdwin's `<std/sys/types.h>` has integer aliases only
  (`u8` is `char8_t`), so the frozen geometry header defines
  `using f32 = float;` in namespace `cx`. Use `cx::f32` for geometry and layout
  scalars instead of bare `float`.
- **Header-only value types.** `mol/paint/geom.h` and `mol/paint/canvas.h` are
  frozen, header-only `constexpr` value APIs shared by paint, raster, host and
  view. Their paired `.cpp` files exist so each header compiles on its own, as
  the shared style requires; they contain no logic. A `cx::Canvas` is a
  non-owning RGBA8 view; it never allocates.
