#version 450
// Same three modes and the same SDF as the GL shader (mol/gl/renderer.cpp):
// 2 = plain fill, 1 = R8 glyph coverage, 0 = rounded-rect SDF. The atlas is
// R8_UNORM sampled with a linear filter and clamped edges, which is exactly the
// GL sampler state, so both backends blend the same coverage.

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_pos;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec4 v_rect;
layout(location = 4) in float v_radius;
layout(location = 5) in float v_mode;

layout(binding = 0) uniform sampler2D u_texture;

layout(location = 0) out vec4 out_color;

void main() {
    if (v_mode > 1.5) {
        // Large axis-aligned fill: no edge work, the quad covers whole pixels.
        out_color = v_color;
        return;
    }
    if (v_mode > 0.5) {
        float coverage = texture(u_texture, v_uv).r;
        out_color = vec4(v_color.rgb, v_color.a * coverage);
        return;
    }
    vec2 half_size = v_rect.zw * 0.5;
    vec2 p = v_pos - (v_rect.xy + half_size);
    vec2 q = abs(p) - (half_size - vec2(v_radius));
    float distance_to_edge = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - v_radius;
    float coverage = clamp(0.5 - distance_to_edge, 0.0, 1.0);
    out_color = vec4(v_color.rgb, v_color.a * coverage);
}
