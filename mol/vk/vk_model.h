#pragma once

#include <mol/paint/geom.h>
#include <std/sys/types.h>

// The Vulkan pipeline's arithmetic as pure functions.
//
// The backend decisions that are easy to get subtly wrong — an sRGB attachment
// instead of a plain UNORM one, blending on premultiplied instead of straight
// alpha, rounding instead of truncating a coverage value — are invisible on a
// machine with no ICD, so they are modelled here and asserted by tests that need
// no GPU. The GPU tests then compare real readback pixels against the same model,
// which is what ties the model to the device.
namespace cx::vk::model {
    // 8-bit UNORM encoding of a 0..1 float, rounded half away from zero and
    // clamped. The colour attachment is R8G8B8A8_UNORM, i.e. exactly this
    // quantisation and no sRGB transfer function — the same space mol/raster
    // blends in, so an antialiased edge does not have to be converted.
    u8 encode(f32 value) noexcept;

    // Straight-alpha "source over destination" on encoded 8-bit values, the blend
    // the Vulkan pipeline state and GL's BlendFunc(SrcAlpha, OneMinusSrcAlpha)
    // both implement. Not premultiplied, not linear: the blend happens on the
    // stored bytes.
    u8 blend(u8 destination, u8 source, u8 alpha) noexcept;

    // Signed-distance coverage of a rounded rectangle, the fragment shader's
    // formula for mode 0: one pixel of antialiasing around the edge. `x`, `y` are
    // pixel centres in the same logical coordinates as `rect`.
    f32 roundedRectCoverage(Rect rect, f32 radius, f32 x, f32 y) noexcept;

    // Shader coverage for a textured glyph texel: the atlas is R8, so the sample
    // is a 0..1 coverage that scales the command's alpha.
    u8 textAlpha(u8 colorAlpha, u8 coverage) noexcept;
}
