#version 450
// The Vulkan half of the shared scene shader (mol/render/scene.h). Vertex layout,
// modes and maths are the same as mol/gl/renderer.cpp's GLSL; only the API
// conventions differ: Vulkan's NDC y points down, so the scene's top-left origin
// maps to y = -1 without the GL flip, and the scene size arrives as a push
// constant instead of a uniform.

layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_rect;
layout(location = 4) in vec2 a_params;

layout(push_constant) uniform Scene {
    vec2 u_size;
} scene;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_pos;
layout(location = 2) out vec4 v_color;
layout(location = 3) out vec4 v_rect;
layout(location = 4) out float v_radius;
layout(location = 5) out float v_mode;

void main() {
    v_uv = a_uv;
    v_pos = a_pos;
    v_color = a_color;
    v_rect = a_rect;
    v_radius = a_params.x;
    v_mode = a_params.y;
    vec2 ndc = vec2(a_pos.x / scene.u_size.x * 2.0 - 1.0, a_pos.y / scene.u_size.y * 2.0 - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
