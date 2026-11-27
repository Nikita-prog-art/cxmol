#pragma once

// The 4K (3840x2160) frame budgets and the one rule that picks a GL one.
//
// A hardware GL renderer has to hold 60 fps: 16 600 µs. A software GL
// rasterizer (Mesa's llvmpipe or softpipe, or a driver that calls itself
// "software") fills 4K with the CPU and is gated at 25 000 µs instead. That used
// to be an ad-hoc `search("llvmpipe")` inside the benchmark and a hard-coded
// 16 600 in dev/accept.sh; both numbers and the selection now live here, the
// app prints `budget: renderer=<...> p95_limit_us=<...>` from this rule, and
// dev/accept.sh asserts the limit the app reported. docs/ARCH.md section 13 has
// the table and mol/gl/budget_ut.cpp is the gate for the selection.
//
// The decision is made from the *actual* renderer: GL_RENDERER and GL_VENDOR
// (`gl::api().GetString(gl::Renderer)` / `gl::Vendor`), matched
// case-insensitively, because the driver may put the token in either string
// ("llvmpipe (LLVM 19.1.7, 256 bits)" / "Mesa", "Mesa software rasterizer").

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx::gl {
    // 60 fps, the gate for real hardware and for the CPU rasterizer at 4K.
    inline constexpr u64 p95Budget60fpsUs = 16600;
    // A CPU rasterizer at 4K: one order slower than a GPU, gated at 25 ms.
    inline constexpr u64 p95BudgetSoftwareGlUs = 25000;

    // ASCII case-insensitive substring search, no allocation: the needle is one
    // of three short literals and the haystack is a driver string.
    inline bool containsAsciiNoCase(stl::StringView haystack, stl::StringView needle) noexcept {
        if (needle.empty() || needle.length() > haystack.length()) {
            return false;
        }

        const auto fold = [](u8 ch) noexcept {
            return ch >= u8'A' && ch <= u8'Z' ? static_cast<u8>(ch - u8'A' + u8'a') : ch;
        };

        const size_t last = haystack.length() - needle.length();

        for (size_t i = 0; i <= last; ++i) {
            size_t k = 0;

            while (k < needle.length() && fold(haystack[i + k]) == fold(needle[k])) {
                ++k;
            }

            if (k == needle.length()) {
                return true;
            }
        }

        return false;
    }

    // True when GL_RENDERER or GL_VENDOR names a software rasterizer.
    inline bool isSoftwareGl(stl::StringView renderer, stl::StringView vendor) noexcept {
        stl::StringView const markers[] = {u8"llvmpipe", u8"softpipe", u8"software"};

        for (auto const marker : markers) {
            if (containsAsciiNoCase(renderer, marker) || containsAsciiNoCase(vendor, marker)) {
                return true;
            }
        }

        return false;
    }

    // The p95 limit for a GL renderer: software gets 25 000 µs, everything else
    // the 60 fps 16 600 µs.
    inline u64 p95BudgetUs(stl::StringView renderer, stl::StringView vendor) noexcept {
        return isSoftwareGl(renderer, vendor) ? p95BudgetSoftwareGlUs : p95Budget60fpsUs;
    }
}
