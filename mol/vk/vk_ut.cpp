#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/sdl_ttf/ttf.h>
#include <mol/text/text.h>
#include <mol/vk/offscreen.h>
#include <mol/vk/renderer.h>
#include <mol/vk/vk_api.h>
#include <mol/vk/vk_model.h>
#include <mol/vk/vk_path.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>
#include <std/sys/types.h>

#include <cstring>

// B11: the Vulkan renderer.
//
// Two kinds of test live here. The `VkModel*` ones are pure CPU and always run:
// they pin the arithmetic the device has to reproduce (UNORM encoding, straight
// alpha, the SDF coverage the shader computes) and cross-check it against the
// CPU rasterizer, so a wrong attachment format or a premultiplied blend would be
// caught on a host with no Vulkan at all.
//
// The rest need an ICD and return early when there is none — the same contract
// the GL tests use for a missing EGL context. On this host lavapipe is visible
// in-process; the D3D12 device behind WSL interop needs `wsl.exe`.
using namespace stl;
using cx::f32;

namespace {
#if CX_VK_COMPILED_IN
    struct Fixture {
        cx::vk::OffscreenTarget target;
        cx::vk::VkRenderer renderer;
        i32 width = 0;
        i32 height = 0;

        bool init(i32 w, i32 h) {
            width = w;
            height = h;
            if (!target.init(w, h)) {
                return false;
            }
            if (!renderer.init(target)) {
                return false;
            }
            target.setClearColor(cx::rgb(0, 0, 0));

            return true;
        }

        // Forced path: what the classic-vs-modern identity test drives.
        bool init(i32 w, i32 h, cx::vk::route::Request request) {
            width = w;
            height = h;
            if (!target.init(w, h, request)) {
                return false;
            }
            if (!renderer.init(target)) {
                return false;
            }
            target.setClearColor(cx::rgb(0, 0, 0));

            return true;
        }

        void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) {
            renderer.draw(list, damage, damageCount);
        }

        cx::Color at(i32 x, i32 y) const {
            return target.pixel(x, y);
        }

        size_t countInk(i32 x0, i32 y0, i32 x1, i32 y1) {
            size_t count = 0;
            for (i32 y = y0; y < y1; ++y) {
                for (i32 x = x0; x < x1; ++x) {
                    const cx::Color pixel = at(x, y);
                    if (pixel.r > 16 || pixel.g > 16 || pixel.b > 16) {
                        ++count;
                    }
                }
            }

            return count;
        }
    };

#endif

    // A Vulkan API version word without the Vulkan headers (7/10/12 bits), so the
    // route tests compile on the header-free builds too.
    constexpr u32 apiVersion(u32 major, u32 minor, u32 patch) noexcept {
        return (major << 22) | (minor << 12) | patch;
    }

    // A 4x4 CPU surface, cleared to an opaque black, for the model cross-checks.
    struct CpuSurface {
        stl::Buffer pixels;
        cx::Canvas canvas;

        explicit CpuSurface(i32 width, i32 height)
            : pixels()
            , canvas{width, height, width * 4, nullptr} {
            const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
            pixels.grow(bytes);
            std::memset(pixels.mutData(), 0, bytes);
            for (size_t i = 0; i < bytes; i += 4u) {
                static_cast<u8*>(pixels.mutData())[i + 3u] = 255;
            }
            canvas.pixels = static_cast<u8*>(pixels.mutData());
        }

        u8* at(i32 x, i32 y) {
            return static_cast<u8*>(pixels.mutData()) + static_cast<size_t>(y) * static_cast<size_t>(canvas.stride) + static_cast<size_t>(x) * 4u;
        }
    };
}

STD_TEST_SUITE(MolVk) {
STD_TEST(VkModelEncodesUnormWithoutAnSrgbTransfer) {
    // The attachment is R8G8B8A8_UNORM: a shader output of v is stored as
    // round(v * 255) and read back unchanged. An sRGB attachment would apply the
    // transfer function instead, which is exactly the mistake this pins.
    STD_INSIST(cx::vk::model::encode(0.0f) == 0);
    STD_INSIST(cx::vk::model::encode(1.0f) == 255);
    STD_INSIST(cx::vk::model::encode(0.5f) == 128);
    STD_INSIST(cx::vk::model::encode(0.25f) == 64);
    STD_INSIST(cx::vk::model::encode(-1.0f) == 0);
    STD_INSIST(cx::vk::model::encode(2.0f) == 255);
}

STD_TEST(VkModelBlendsStraightAlphaInEncodedSpace) {
    // out = src * a + dst * (1 - a), on bytes. Black destination, white source.
    STD_INSIST(cx::vk::model::blend(0, 255, 255) == 255);
    STD_INSIST(cx::vk::model::blend(0, 255, 128) == 128);
    STD_INSIST(cx::vk::model::blend(0, 255, 0) == 0);
    STD_INSIST(cx::vk::model::blend(255, 0, 128) == 127);
    // The alpha of the source scales the source colour only: a translucent white
    // over white stays white.
    STD_INSIST(cx::vk::model::blend(255, 255, 64) == 255);
}

STD_TEST(VkModelBlendAgreesWithTheCpuRasterizer) {
    // The GPU path blends in the same space the CPU rasterizer does, so an
    // antialiased edge differs by the AA shape only, not by the arithmetic.
    CpuSurface surface{4, 4};
    cx::DrawList list;
    const cx::Color translucent{200, 100, 50, 128};
    list.rect(cx::Rect{0.0f, 0.0f, 4.0f, 4.0f}, translucent);
    cx::rasterize(list, surface.canvas, nullptr);

    const u8* pixel = surface.at(1, 1);
    // The CPU rasterizer rounds with a half of 127.5 in the opaque-destination
    // fast path; the model rounds at 0.5. A 1-LSB difference is the only allowed
    // divergence, and it is what the compare tolerances absorb.
    const int expectedR = cx::vk::model::blend(0, translucent.r, translucent.a);
    STD_INSIST(pixel[0] + 1 >= expectedR && pixel[0] <= expectedR + 1);
    STD_INSIST(pixel[3] == 255);
}

STD_TEST(VkModelSdfCoverageIsOneInsideAndZeroOutside) {
    const cx::Rect rect{10.0f, 10.0f, 40.0f, 40.0f};
    STD_INSIST(cx::vk::model::roundedRectCoverage(rect, 0.0f, 30.0f, 30.0f) == 1.0f);
    STD_INSIST(cx::vk::model::roundedRectCoverage(rect, 0.0f, 2.0f, 2.0f) == 0.0f);
    // One pixel of antialiasing around the edge.
    const f32 edge = cx::vk::model::roundedRectCoverage(rect, 0.0f, 10.0f, 30.0f);
    STD_INSIST(edge > 0.3f && edge < 0.7f);
}

STD_TEST(VkModelSdfRoundsTheCornersOfACircle) {
    const cx::Rect circle{0.0f, 0.0f, 40.0f, 40.0f};
    STD_INSIST(cx::vk::model::roundedRectCoverage(circle, 20.0f, 20.0f, 20.0f) == 1.0f);
    // The corner of the bounding box is outside the circle.
    STD_INSIST(cx::vk::model::roundedRectCoverage(circle, 20.0f, 1.0f, 1.0f) == 0.0f);
}

STD_TEST(VkModelTextCoverageScalesTheCommandAlpha) {
    STD_INSIST(cx::vk::model::textAlpha(255, 255) == 255);
    STD_INSIST(cx::vk::model::textAlpha(255, 0) == 0);
    STD_INSIST(cx::vk::model::textAlpha(255, 128) == 128);
    STD_INSIST(cx::vk::model::textAlpha(128, 255) == 128);
    STD_INSIST(cx::vk::model::textAlpha(0, 255) == 0);
}

// The path decision is pure arithmetic over what the device advertises, so it is
// tested with fake caps on every host: the classic path is the safe fallback,
// the modern path needs core 1.3 or both KHR extensions, and a forced choice is
// never silently replaced by the other path.
STD_TEST(VkRouteAutoPicksDynamicOnCore13) {
    cx::vk::route::Caps caps;
    caps.apiVersion = apiVersion(1, 3, 275);
    caps.coreDynamicRendering = true;
    caps.coreSynchronization2 = true;

    STD_INSIST(cx::vk::route::supported(cx::vk::route::Path::Dynamic, caps));
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, caps) == cx::vk::route::Path::Dynamic);
    STD_INSIST(std::strcmp(cx::vk::route::pathName(cx::vk::route::Path::Dynamic), "dynamic") == 0);
}

STD_TEST(VkRouteAutoPicksDynamicOn12WithExtensions) {
    // dzn's neighbour: 1.2 plus the two KHR extensions is enough. Core 1.3
    // features are reported false on such a device.
    cx::vk::route::Caps caps;
    caps.apiVersion = apiVersion(1, 2, 194);
    caps.khrDynamicRendering = true;
    caps.khrSynchronization2 = true;

    STD_INSIST(cx::vk::route::supported(cx::vk::route::Path::Dynamic, caps));
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, caps) == cx::vk::route::Path::Dynamic);
}

STD_TEST(VkRouteAutoFallsBackToClassic) {
    // Each incomplete combination falls back to the render pass, which is what
    // keeps a Vulkan 1.2 device (dzn) on the working path.
    cx::vk::route::Caps coreWithoutSync2;
    coreWithoutSync2.apiVersion = apiVersion(1, 3, 275);
    coreWithoutSync2.coreDynamicRendering = true;
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, coreWithoutSync2) == cx::vk::route::Path::Classic);

    cx::vk::route::Caps coreWithoutDynamic;
    coreWithoutDynamic.apiVersion = apiVersion(1, 3, 275);
    coreWithoutDynamic.coreSynchronization2 = true;
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, coreWithoutDynamic) == cx::vk::route::Path::Classic);

    // One KHR extension missing: still classic.
    cx::vk::route::Caps oneExtension;
    oneExtension.apiVersion = apiVersion(1, 2, 194);
    oneExtension.khrDynamicRendering = true;
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, oneExtension) == cx::vk::route::Path::Classic);

    // The KHR route starts at 1.2; a 1.1 device with the extension (impossible
    // in practice, but the decision must not invent a path) stays classic.
    cx::vk::route::Caps oldWithExtensions;
    oldWithExtensions.apiVersion = apiVersion(1, 1, 0);
    oldWithExtensions.khrDynamicRendering = true;
    oldWithExtensions.khrSynchronization2 = true;
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, oldWithExtensions) == cx::vk::route::Path::Classic);

    // A 1.2 device with no extensions is the dzn case.
    cx::vk::route::Caps dzn;
    dzn.apiVersion = apiVersion(1, 2, 194);
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, dzn) == cx::vk::route::Path::Classic);
    STD_INSIST(cx::vk::route::supported(cx::vk::route::Path::Classic, dzn));
    STD_INSIST(!cx::vk::route::supported(cx::vk::route::Path::Dynamic, dzn));
    STD_INSIST(cx::vk::route::unsupportedReason(cx::vk::route::Path::Dynamic, dzn) != nullptr);
    STD_INSIST(cx::vk::route::unsupportedReason(cx::vk::route::Path::Classic, dzn) == nullptr);
}

STD_TEST(VkRouteForcedChoiceIsHonoured) {
    cx::vk::route::Caps modern;
    modern.apiVersion = apiVersion(1, 4, 309);
    modern.coreDynamicRendering = true;
    modern.coreSynchronization2 = true;

    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Classic, modern) == cx::vk::route::Path::Classic);
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Dynamic, modern) == cx::vk::route::Path::Dynamic);

    // A forced modern path on a device that cannot record one fails instead of
    // quietly rendering through the classic path: that is what makes the gate's
    // `CX_VK_PATH=dynamic` a real claim.
    cx::vk::route::Caps classicOnly;
    classicOnly.apiVersion = apiVersion(1, 2, 194);
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Dynamic, classicOnly) == cx::vk::route::Path::None);
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Classic, classicOnly) == cx::vk::route::Path::Classic);

    // No device at all: neither path (the caller prints the SKIP reason first).
    cx::vk::route::Caps none;
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Auto, none) == cx::vk::route::Path::None);
    STD_INSIST(cx::vk::route::choose(cx::vk::route::Request::Classic, none) == cx::vk::route::Path::None);
}

STD_TEST(VkRouteParsesTheEnvironmentSpelling) {
    cx::vk::route::Request request = cx::vk::route::Request::Classic;

    STD_INSIST(cx::vk::route::parseRequest(nullptr, request));
    STD_INSIST(request == cx::vk::route::Request::Auto);
    STD_INSIST(cx::vk::route::parseRequest("", request));
    STD_INSIST(request == cx::vk::route::Request::Auto);
    STD_INSIST(cx::vk::route::parseRequest("auto", request));
    STD_INSIST(request == cx::vk::route::Request::Auto);
    STD_INSIST(cx::vk::route::parseRequest("classic", request));
    STD_INSIST(request == cx::vk::route::Request::Classic);
    STD_INSIST(cx::vk::route::parseRequest("dynamic", request));
    STD_INSIST(request == cx::vk::route::Request::Dynamic);

    // A typo is reported, not read as `auto`: the gate would otherwise claim a
    // path it never asked for.
    STD_INSIST(!cx::vk::route::parseRequest("modern", request));
    STD_INSIST(!cx::vk::route::parseRequest("CLASSIC", request));
    STD_INSIST(!cx::vk::route::parseRequest(" dynamic", request));
    STD_INSIST(std::strcmp(cx::vk::route::requestName(cx::vk::route::Request::Auto), "auto") == 0);
    STD_INSIST(std::strcmp(cx::vk::route::requestName(cx::vk::route::Request::Classic), "classic") == 0);
    STD_INSIST(std::strcmp(cx::vk::route::pathName(cx::vk::route::Path::None), "none") == 0);
}

STD_TEST(VkRouteEntrypointsNameWhatIsMissing) {
    // Fake function pointers: the check is about presence, and a fake table is
    // the only way to prove it on a host without a loader.
    int fake = 0;
    cx::vk::route::Entrypoints classic;
    classic.createRenderPass = &fake;
    classic.createFramebuffer = &fake;
    classic.beginRenderPass = &fake;
    classic.endRenderPass = &fake;
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Classic, classic, false) == nullptr);

    cx::vk::route::Entrypoints noEnd = classic;
    noEnd.endRenderPass = nullptr;
    const char* missing = cx::vk::route::missingEntrypoint(cx::vk::route::Path::Classic, noEnd, false);
    STD_INSIST(missing != nullptr && std::strcmp(missing, "vkCmdEndRenderPass") == 0);

    cx::vk::route::Entrypoints dynamic;
    dynamic.beginRendering = &fake;
    dynamic.endRendering = &fake;
    dynamic.pipelineBarrier2 = &fake;
    dynamic.queueSubmit2 = &fake;
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Dynamic, dynamic, false) == nullptr);
    // The modern path never needs a render pass; a table without one is fine.
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Dynamic, dynamic, true) != nullptr);

    dynamic.pushDescriptorSet = &fake;
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Dynamic, dynamic, true) == nullptr);

    cx::vk::route::Entrypoints noBegin = dynamic;
    noBegin.beginRendering = nullptr;
    missing = cx::vk::route::missingEntrypoint(cx::vk::route::Path::Dynamic, noBegin, false);
    STD_INSIST(missing != nullptr && std::strcmp(missing, "vkCmdBeginRendering") == 0);

    // The classic table is not enough for the modern path and vice versa.
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Dynamic, classic, false) != nullptr);
    STD_INSIST(cx::vk::route::missingEntrypoint(cx::vk::route::Path::Classic, dynamic, false) != nullptr);
}

STD_TEST(VkRouteReportsTheApiVersionAndFeaturesItUses) {
    char text[64];
    cx::vk::route::formatApiVersion(apiVersion(1, 4, 309), text, sizeof(text));
    STD_INSIST(std::strcmp(text, "1.4.309") == 0);
    cx::vk::route::formatApiVersion(apiVersion(1, 0, 0), text, sizeof(text));
    STD_INSIST(std::strcmp(text, "1.0.0") == 0);
    // Always terminated, even when the buffer is too small for the whole word.
    char tight[5];
    cx::vk::route::formatApiVersion(apiVersion(1, 4, 309), tight, sizeof(tight));
    STD_INSIST(std::strlen(tight) == sizeof(tight) - 1u);

    cx::vk::route::Caps caps;
    caps.pushDescriptors = true;
    cx::vk::route::formatFeatures(cx::vk::route::Path::Dynamic, caps, text, sizeof(text));
    STD_INSIST(std::strcmp(text, "dynamicRendering,sync2,pushDescriptors") == 0);
    caps.pushDescriptors = false;
    cx::vk::route::formatFeatures(cx::vk::route::Path::Dynamic, caps, text, sizeof(text));
    STD_INSIST(std::strcmp(text, "dynamicRendering,sync2") == 0);
    cx::vk::route::formatFeatures(cx::vk::route::Path::Classic, caps, text, sizeof(text));
    STD_INSIST(std::strcmp(text, "renderPass,framebuffer") == 0);
    cx::vk::route::formatFeatures(cx::vk::route::Path::None, caps, text, sizeof(text));
    STD_INSIST(text[0] == '\0');
}

#if CX_VK_COMPILED_IN
STD_TEST(VkBackendReportsAnHonestReason) {
    // Whatever this host has, the report says so: a device name, or the reason
    // the gate prints as SKIP. No silent "0 devices".
    if (cx::vk::available()) {
        const cx::vk::Device* device = cx::vk::device();
        STD_INSIST(device != nullptr);
        STD_INSIST(device->name[0] != '\0');
        STD_INSIST(cx::vk::api().valid());
    } else {
        const char* reason = cx::vk::unavailableReason();
        STD_INSIST(reason != nullptr && reason[0] != '\0');
    }
}

STD_TEST(VkRectInteriorAndOutside) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{10.0f, 10.0f, 20.0f, 20.0f}, cx::rgb(255, 0, 0));
    fixture.draw(list);

    const cx::Color inside = fixture.at(20, 20);
    STD_INSIST(inside.r == 255 && inside.g == 0 && inside.b == 0);
    const cx::Color outside = fixture.at(2, 2);
    STD_INSIST(outside.r == 0 && outside.g == 0 && outside.b == 0);
    const cx::Color far = fixture.at(40, 40);
    STD_INSIST(far.r == 0 && far.g == 0 && far.b == 0);
}

STD_TEST(VkRoundCornersAreTransparent) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.round(cx::Rect{10.0f, 10.0f, 40.0f, 40.0f}, 20.0f, cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.at(30, 30).r > 200);
    STD_INSIST(fixture.at(12, 12).r < 40);
    STD_INSIST(fixture.at(47, 47).r < 40);
}

STD_TEST(VkTextStubPaintsInk) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{10.0f, 40.0f}, u8"AB", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.countInk(8, 22, 40, 44) > 20);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 2u);
    STD_INSIST(fixture.renderer.atlasSize() == 1024u);
}

STD_TEST(VkTextTtfPaintsInk) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    cx::SdlTtfBackend backend;

    if (!backend.valid()) {
        return;
    }
    fixture.renderer.setTextBackend(&backend);
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{6.0f, 40.0f}, u8"Hi", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.countInk(0, 16, 60, 48) > 10);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 1u);
}

STD_TEST(VkAtlasKeyIncludesContentScale) {
    Fixture fixture;
    if (!fixture.init(200, 200)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{10.0f, 40.0f}, u8"A", cx::rgb(255, 255, 255));
    fixture.draw(list);
    const u32 atUnit = fixture.renderer.atlasGlyphs();
    STD_INSIST(atUnit >= 1u);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>('A')) > 0);

    fixture.renderer.setContentScale(2.0f);
    STD_INSIST(fixture.renderer.contentScale() == 2.0f);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>('A')) == 0);
    fixture.draw(list);
    // A new key for the same glyph: the atlas holds one entry per density.
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u * atUnit);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>('A')) > 0);
}

STD_TEST(VkClipRestrictsEachCommandGroup) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.clip(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f});
    list.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, cx::rgb(0, 255, 0));
    list.unclip();
    fixture.draw(list);

    STD_INSIST(fixture.at(5, 5).g == 255);
    STD_INSIST(fixture.at(60, 60).g == 0);
    STD_INSIST(fixture.renderer.drawCalls() == 1u);
}

STD_TEST(VkDamageOnlyTouchesTheDamagedRegion) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 200.0f, 150.0f}, cx::rgb(0, 0, 255));

    // Only the damage rect may be painted: the rest keeps the clear colour, which
    // is the scissor contract the seam's `draw(list, damage, count)` promises.
    const cx::Rect damage{10.0f, 10.0f, 20.0f, 20.0f};
    fixture.draw(list, &damage, 1);

    STD_INSIST(fixture.at(15, 15).b == 255);
    STD_INSIST(fixture.at(100, 100).b == 0);
    STD_INSIST(fixture.renderer.drawCalls() == 1u);
}

STD_TEST(VkTwoFramesAreByteIdentical) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    cx::SdlTtfBackend backend;
    if (backend.valid()) {
        fixture.renderer.setTextBackend(&backend);
    }
    fixture.target.setClearColor(cx::rgb(16, 18, 24));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f}, cx::rgb(40, 44, 52));
    list.round(cx::Rect{20.0f, 60.0f, 60.0f, 30.0f}, 8.0f, cx::rgb(90, 160, 220));
    list.text(cx::Point{20.0f, 110.0f}, u8"determinism", cx::rgb(255, 255, 255));

    fixture.draw(list);
    stl::Buffer first;
    const size_t bytes = static_cast<size_t>(fixture.width) * static_cast<size_t>(fixture.height) * 4u;
    first.grow(bytes);
    std::memcpy(first.mutData(), fixture.target.pixels(), bytes);

    fixture.draw(list);
    STD_INSIST(std::memcmp(fixture.target.pixels(), first.data(), bytes) == 0);
}

STD_TEST(VkClassicAndDynamicProduceTheSameBytes) {
    // The two paths record the same pipeline state, the same draws and the same
    // clear; only the recording API differs. So the readback must be
    // byte-identical, not merely inside the CPU-vs-GPU tolerance: a difference
    // here is a bug in a transition or a load/store operation, not a rounding
    // policy. A device without dynamic rendering (dzn is Vulkan 1.2) runs the
    // classic path only, and that SKIP is honest.
    const cx::vk::route::Caps caps = cx::vk::deviceCaps();
    if (!cx::vk::available() || !cx::vk::route::supported(cx::vk::route::Path::Dynamic, caps)) {
        return;
    }

    constexpr i32 width = 160;
    constexpr i32 height = 120;
    const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    cx::SdlTtfBackend backend;

    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 160.0f, 24.0f}, cx::rgb(40, 44, 52));
    list.round(cx::Rect{12.0f, 40.0f, 48.0f, 32.0f}, 8.0f, cx::rgb(90, 160, 220));
    list.rect(cx::Rect{80.0f, 44.0f, 60.0f, 24.0f}, cx::rgba(200, 120, 60, 160));
    list.text(cx::Point{12.0f, 92.0f}, u8"path identity", cx::rgb(255, 255, 255));

    stl::Buffer classicPixels;
    u32 classicCalls = 0;
    u32 classicVertices = 0;
    {
        Fixture classic;
        STD_INSIST(classic.init(width, height, cx::vk::route::Request::Classic));
        if (backend.valid()) {
            classic.renderer.setTextBackend(&backend);
        }
        classic.target.setClearColor(cx::rgb(16, 18, 24));
        classic.draw(list);
        classicPixels.grow(bytes);
        std::memcpy(classicPixels.mutData(), classic.target.pixels(), bytes);
        classicCalls = classic.renderer.drawCalls();
        classicVertices = classic.renderer.vertexCount();
    }

    Fixture modern;
    STD_INSIST(modern.init(width, height, cx::vk::route::Request::Dynamic));
    if (backend.valid()) {
        modern.renderer.setTextBackend(&backend);
    }
    modern.target.setClearColor(cx::rgb(16, 18, 24));
    modern.draw(list);

    STD_INSIST(std::memcmp(modern.target.pixels(), classicPixels.data(), bytes) == 0);
    // The two paths must also agree on the batch they recorded, or "identical"
    // would only mean "both painted nothing".
    STD_INSIST(classicVertices > 0u);
    STD_INSIST(modern.renderer.drawCalls() == classicCalls);
    STD_INSIST(modern.renderer.vertexCount() == classicVertices);
}

STD_TEST(VkBatchCountIsStableAcrossFrames) {
    Fixture fixture;
    if (!fixture.init(200, 150)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 200.0f, 150.0f}, cx::rgb(20, 20, 20));
    list.clip(cx::Rect{10.0f, 10.0f, 50.0f, 50.0f});
    list.round(cx::Rect{10.0f, 10.0f, 40.0f, 40.0f}, 6.0f, cx::rgb(200, 200, 200));
    list.unclip();

    fixture.draw(list);
    const u32 capacity = fixture.renderer.vertexCapacity();
    const u32 calls = fixture.renderer.drawCalls();
    fixture.draw(list);
    STD_INSIST(fixture.renderer.vertexCapacity() == capacity);
    STD_INSIST(fixture.renderer.drawCalls() == calls);
    STD_INSIST(calls == 2u);
    STD_INSIST(fixture.renderer.vertexCount() == 8u);
}

STD_TEST(VkRendersIntoA4KSurface) {
    Fixture fixture;
    if (!fixture.init(3840, 2160)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 3840.0f, 2160.0f}, cx::rgb(0, 0, 128));
    list.rect(cx::Rect{100.0f, 100.0f, 200.0f, 200.0f}, cx::rgb(255, 255, 0));
    fixture.draw(list);

    STD_INSIST(fixture.at(150, 150).r == 255 && fixture.at(150, 150).g == 255);
    STD_INSIST(fixture.at(3830, 2150).b == 128);
}

STD_TEST(VkBlendMatchesThePipelineModel) {
    Fixture fixture;
    if (!fixture.init(64, 64)) {
        return;
    }
    // An opaque clear: with alpha 0 the straight-alpha blend would also scale the
    // destination alpha, and this test is about the colour arithmetic.
    const cx::Color clear{0, 0, 0, 255};
    fixture.target.setClearColor(clear);
    const cx::Color translucent{200, 100, 50, 128};
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 64.0f, 64.0f}, translucent);
    fixture.draw(list);

    const cx::Color pixel = fixture.at(32, 32);
    // One device LSB of tolerance: the driver is free to round its blend
    // differently, the contract is the arithmetic, not the last bit.
    const int expectedR = cx::vk::model::blend(0, translucent.r, translucent.a);
    const int expectedG = cx::vk::model::blend(0, translucent.g, translucent.a);
    const int expectedB = cx::vk::model::blend(0, translucent.b, translucent.a);
    STD_INSIST(pixel.r + 1 >= expectedR && pixel.r <= expectedR + 1);
    STD_INSIST(pixel.g + 1 >= expectedG && pixel.g <= expectedG + 1);
    STD_INSIST(pixel.b + 1 >= expectedB && pixel.b <= expectedB + 1);
    // GL's BlendFunc(SrcAlpha, OneMinusSrcAlpha) uses the same factors for alpha,
    // so the destination alpha is blended too — the Vulkan state has to match it
    // rather than the usual ONE/ONE_MINUS_SRC_ALPHA alpha pair. A mismatch here is
    // exactly what a premultiplied or half-configured blend state looks like.
    const int expectedA = cx::vk::model::blend(clear.a, translucent.a, translucent.a);
    STD_INSIST(pixel.a + 1 >= expectedA && pixel.a <= expectedA + 1);
}

STD_TEST(VkFrameResizeKeepsTheSceneReadable) {
    Fixture fixture;
    if (!fixture.init(100, 100)) {
        return;
    }
    fixture.target.setClearColor(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, cx::rgb(0, 255, 0));
    fixture.draw(list);
    STD_INSIST(fixture.at(50, 50).g == 255);

    fixture.target.resize(300, 200);
    fixture.renderer.resize(300, 200);
    cx::DrawList resized;
    resized.rect(cx::Rect{0.0f, 0.0f, 300.0f, 200.0f}, cx::rgb(0, 255, 0));
    fixture.draw(resized);
    STD_INSIST(fixture.target.width() == 300 && fixture.target.height() == 200);
    STD_INSIST(fixture.at(250, 150).g == 255);
}
#endif
}
