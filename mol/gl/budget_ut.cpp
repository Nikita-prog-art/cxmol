#include <mol/gl/budget.h>

#include <std/tst/ut.h>

using namespace stl;

// B14: the 4K limits and the one rule that picks a GL one. The box that runs the
// gates has llvmpipe, so the hardware branch would otherwise never be exercised.
STD_TEST_SUITE(GlBudget) {
    STD_TEST(ConstantsAreTheGateNumbers) {
        STD_INSIST(cx::gl::p95Budget60fpsUs == 16600);
        STD_INSIST(cx::gl::p95BudgetSoftwareGlUs == 25000);
    }

    STD_TEST(LlvmpipeAndSoftpipeGetTheSoftwareBudget) {
        // The exact GL_RENDERER string on this box.
        STD_INSIST(cx::gl::p95BudgetUs(u8"llvmpipe (LLVM 19.1.7, 256 bits)", u8"Mesa") == cx::gl::p95BudgetSoftwareGlUs);
        STD_INSIST(cx::gl::p95BudgetUs(u8"softpipe", u8"Mesa") == cx::gl::p95BudgetSoftwareGlUs);
        // Case-insensitively, and with the token only in the vendor string.
        STD_INSIST(cx::gl::p95BudgetUs(u8"LLVMPIPE (LLVM 19.1.7, 256 bits)", u8"Mesa") == cx::gl::p95BudgetSoftwareGlUs);
        STD_INSIST(cx::gl::p95BudgetUs(u8"Mesa OffScreen", u8"SoftPipe Driver") == cx::gl::p95BudgetSoftwareGlUs);
        STD_INSIST(cx::gl::p95BudgetUs(u8"Mesa OffScreen", u8"VMware, Inc. software rasterizer") == cx::gl::p95BudgetSoftwareGlUs);
    }

    STD_TEST(HardwareGetsTheSixtyFpsBudget) {
        STD_INSIST(cx::gl::p95BudgetUs(u8"NVIDIA GeForce RTX 4090/PCIe/SSE2", u8"NVIDIA Corporation") == cx::gl::p95Budget60fpsUs);
        STD_INSIST(cx::gl::p95BudgetUs(u8"AMD Radeon Graphics (radeonsi, gfx1100)", u8"AMD") == cx::gl::p95Budget60fpsUs);
        STD_INSIST(cx::gl::p95BudgetUs(u8"Apple M2", u8"Apple Inc.") == cx::gl::p95Budget60fpsUs);
        // D3D12 on WSLg is the GPU, not a software rasterizer.
        STD_INSIST(cx::gl::p95BudgetUs(u8"D3D12 (NVIDIA GeForce RTX 4090)", u8"Microsoft Corporation") == cx::gl::p95Budget60fpsUs);
    }

    STD_TEST(EmptyStringsFallBackToHardware) {
        STD_INSIST(cx::gl::p95BudgetUs(u8"", u8"") == cx::gl::p95Budget60fpsUs);
        STD_INSIST(cx::gl::p95BudgetUs(StringView(), StringView()) == cx::gl::p95Budget60fpsUs);
        // "soft" alone is not the marker: only llvmpipe/softpipe/software are.
        STD_INSIST(cx::gl::p95BudgetUs(u8"soft", u8"") == cx::gl::p95Budget60fpsUs);
    }

    STD_TEST(ContainsIsCaseInsensitiveAndBounded) {
        STD_INSIST(cx::gl::containsAsciiNoCase(u8"abc DEF", u8"c d"));
        STD_INSIST(!cx::gl::containsAsciiNoCase(u8"abc", u8"abcd"));
        STD_INSIST(!cx::gl::containsAsciiNoCase(u8"", u8"a"));
        STD_INSIST(cx::gl::containsAsciiNoCase(u8"a", u8"a"));
        STD_INSIST(!cx::gl::containsAsciiNoCase(u8"abc", u8""));
    }
}
