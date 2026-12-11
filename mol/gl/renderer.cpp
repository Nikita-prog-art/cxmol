#include <mol/gl/renderer.h>

#include <std/alg/destruct.h>
#include <new>

#include <mol/gl/gl_api.h>
#include <mol/render/scene.h>

#include <std/lib/vector.h>
#include <std/sys/types.h>

#include <cstdio>

namespace cx::gl {
    GlSurface::~GlSurface() noexcept = default;

    namespace {
        constexpr char vertexSource[] = R"(#version 300 es
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_rect;
layout(location = 4) in vec2 a_params;
uniform vec2 u_size;
out vec2 v_uv;
out vec2 v_pos;
out vec4 v_color;
out vec4 v_rect;
out float v_radius;
out float v_mode;
void main() {
    v_uv = a_uv;
    v_pos = a_pos;
    v_color = a_color;
    v_rect = a_rect;
    v_radius = a_params.x;
    v_mode = a_params.y;
    vec2 ndc = vec2(a_pos.x / u_size.x * 2.0 - 1.0, 1.0 - a_pos.y / u_size.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

        constexpr char fragmentSource[] = R"(#version 300 es
precision mediump float;
in vec2 v_uv;
in vec2 v_pos;
in vec4 v_color;
in vec4 v_rect;
in float v_radius;
in float v_mode;
uniform sampler2D u_texture;
out vec4 out_color;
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
)";

        using cx::render::Group;
        using cx::render::Vertex;

        GLuint compile(GLenum type, char const* source, char const* label) noexcept {
            Api& gl = api();
            const GLuint shader = gl.CreateShader(type);
            const GLchar* sources[] = {source};
            gl.ShaderSource(shader, 1, sources, nullptr);
            gl.CompileShader(shader);

            GLint status = 0;
            gl.GetShaderiv(shader, CompileStatus, &status);
            if (status == 0) {
                char log[512] = {};
                GLsizei length = 0;
                gl.GetShaderInfoLog(shader, static_cast<GLsizei>(sizeof(log) - 1), &length, log);
                std::fprintf(stderr, "gl: %s shader failed: %s\n", label, log);
                gl.DeleteShader(shader);

                return 0;
            }

            return shader;
        }
    }

    // The GL half of the renderer: the objects, and the atlas sink the shared
    // scene builder writes masks through. Everything about *what* to draw lives
    // in the builder; this is only *how* on this API.
    struct GlRenderer::Impl: public cx::render::GlyphSink {
        GlSurface* surface = nullptr;
        cx::render::SceneBuilder scene;

        u32 program = 0;
        u32 vao = 0;
        u32 vbo = 0;
        u32 ebo = 0;
        GLint uniformSize = -1;
        GLint uniformTexture = -1;

        i32 width = 0;
        i32 height = 0;
        u32 atlasTexture = 0;
        u32 calls = 0;

        Impl() noexcept: scene(this) {}

        void uploadGlyph(u32 x, u32 y, i32 glyphWidth, i32 glyphHeight, u8 const* mask) noexcept override {
            Api& gl = api();
            gl.PixelStorei(UnpackAlignment, 1);
            gl.TexSubImage2D(Texture2D, 0, static_cast<GLint>(x), static_cast<GLint>(y), glyphWidth, glyphHeight, Red, UnsignedByte, mask);
        }

        void clearAtlas() noexcept override {
            api().TexSubImage2D(Texture2D, 0, 0, 0, 1, 1, Red, UnsignedByte, nullptr);
        }
    };

    GlRenderer::GlRenderer() noexcept
        : GlRenderer(OwnPool{}) {
    }

    GlRenderer::GlRenderer(OwnPool) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    GlRenderer::GlRenderer(stl::ObjPool* pool) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    void GlRenderer::init() noexcept {
        impl_ = new (pool_->allocate(sizeof(Impl))) Impl();
    }

    GlRenderer::~GlRenderer() noexcept {
        if (impl_ == nullptr) {
            return;
        }
        if (impl_->surface != nullptr && impl_->surface->makeCurrent() && api().valid()) {
            Api& gl = api();
            if (impl_->atlasTexture != 0u) {
                gl.DeleteTextures(1, &impl_->atlasTexture);
            }
            if (impl_->ebo != 0u) {
                gl.DeleteBuffers(1, &impl_->ebo);
            }
            if (impl_->vbo != 0u) {
                gl.DeleteBuffers(1, &impl_->vbo);
            }
            if (impl_->vao != 0u) {
                gl.DeleteVertexArrays(1, &impl_->vao);
            }
            if (impl_->program != 0u) {
                gl.DeleteProgram(impl_->program);
            }
        }
        // The implementation owns GPU objects that must go while the context is
        // alive: its destructor runs here, the memory stays in the pool.
        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    bool GlRenderer::init(GlSurface& surface) noexcept {
        if (!surface.makeCurrent()) {
            return false;
        }
        if (!ensureLoaded(surface.getProcAddress())) {
            return false;
        }

        impl_->surface = &surface;
        Api& gl = api();

        const GLuint vertexShader = compile(VertexShader, vertexSource, "vertex");
        const GLuint fragmentShader = compile(FragmentShader, fragmentSource, "fragment");
        if (vertexShader == 0u || fragmentShader == 0u) {
            return false;
        }

        impl_->program = gl.CreateProgram();
        gl.AttachShader(impl_->program, vertexShader);
        gl.AttachShader(impl_->program, fragmentShader);
        gl.LinkProgram(impl_->program);
        gl.DeleteShader(vertexShader);
        gl.DeleteShader(fragmentShader);

        GLint linked = 0;
        gl.GetProgramiv(impl_->program, LinkStatus, &linked);
        if (linked == 0) {
            char log[512] = {};
            GLsizei length = 0;
            gl.GetProgramInfoLog(impl_->program, static_cast<GLsizei>(sizeof(log) - 1), &length, log);
            std::fprintf(stderr, "gl: program link failed: %s\n", log);
            return false;
        }

        impl_->uniformSize = gl.GetUniformLocation(impl_->program, "u_size");
        impl_->uniformTexture = gl.GetUniformLocation(impl_->program, "u_texture");

        gl.GenVertexArrays(1, &impl_->vao);
        gl.BindVertexArray(impl_->vao);
        gl.GenBuffers(1, &impl_->vbo);
        gl.BindBuffer(ArrayBuffer, impl_->vbo);
        gl.GenBuffers(1, &impl_->ebo);
        gl.BindBuffer(ElementArrayBuffer, impl_->ebo);

        const GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
        gl.EnableVertexAttribArray(0);
        gl.VertexAttribPointer(0, 2, Float, 0, stride, reinterpret_cast<void*>(offsetof(Vertex, x)));
        gl.EnableVertexAttribArray(1);
        gl.VertexAttribPointer(1, 2, Float, 0, stride, reinterpret_cast<void*>(offsetof(Vertex, u)));
        gl.EnableVertexAttribArray(2);
        gl.VertexAttribPointer(2, 4, Float, 0, stride, reinterpret_cast<void*>(offsetof(Vertex, r)));
        gl.EnableVertexAttribArray(3);
        gl.VertexAttribPointer(3, 4, Float, 0, stride, reinterpret_cast<void*>(offsetof(Vertex, rectX)));
        gl.EnableVertexAttribArray(4);
        gl.VertexAttribPointer(4, 2, Float, 0, stride, reinterpret_cast<void*>(offsetof(Vertex, radius)));

        gl.GenTextures(1, &impl_->atlasTexture);
        gl.BindTexture(Texture2D, impl_->atlasTexture);
        gl.TexImage2D(Texture2D, 0, static_cast<GLint>(R8), static_cast<GLsizei>(impl_->scene.atlasSize()), static_cast<GLsizei>(impl_->scene.atlasSize()), 0, Red, UnsignedByte, nullptr);
        gl.TexParameteri(Texture2D, TextureMinFilter, static_cast<GLint>(Linear));
        gl.TexParameteri(Texture2D, TextureMagFilter, static_cast<GLint>(Linear));
        gl.TexParameteri(Texture2D, TextureWrapS, static_cast<GLint>(ClampToEdge));
        gl.TexParameteri(Texture2D, TextureWrapT, static_cast<GLint>(ClampToEdge));

        gl.Disable(DepthTest);
        gl.Enable(Blend);
        gl.BlendFunc(SrcAlpha, OneMinusSrcAlpha);
        gl.UseProgram(impl_->program);
        gl.Uniform1i(impl_->uniformTexture, 0);
        gl.ActiveTexture(Texture0);

        resize(surface.width(), surface.height());

        return true;
    }

    bool GlRenderer::valid() const noexcept {
        return impl_ != nullptr && impl_->program != 0u && impl_->surface != nullptr;
    }

    void GlRenderer::resize(i32 width, i32 height) noexcept {
        impl_->width = width > 0 ? width : 0;
        impl_->height = height > 0 ? height : 0;
    }

    void GlRenderer::setContentScale(f32 scale) noexcept {
        impl_->scene.setContentScale(scale);
    }

    f32 GlRenderer::contentScale() const noexcept {
        return impl_->scene.contentScale();
    }

    void GlRenderer::setTextBackend(cx::TextBackend* backend) noexcept {
        impl_->scene.setTextBackend(backend);
    }

    cx::TextBackend* GlRenderer::textBackend() const noexcept {
        return impl_->scene.textBackend();
    }

    void GlRenderer::draw(cx::DrawList const& list, cx::Rect const* damage, u32 damageCount) noexcept {
        if (!valid() || impl_->surface == nullptr || !impl_->surface->makeCurrent()) {
            return;
        }

        Api& gl = api();

        impl_->scene.build(list);
        const stl::Vector<Vertex>& vertices = impl_->scene.vertices();
        const stl::Vector<u32>& indices = impl_->scene.indices();
        const stl::Vector<Group>& groups = impl_->scene.groups();

        gl.BindFramebuffer(Framebuffer, impl_->surface->framebuffer());
        // The draw list is in logical coordinates (u_size); a windowed HiDPI
        // surface maps them onto a larger physical viewport.
        const f32 contentScale = impl_->scene.contentScale();
        const auto toPixels = [contentScale](f32 value) noexcept {
            // Truncation (values are clamped >= 0): at scale 1 this matches the
            // pre-content-scale scissor math exactly.
            return static_cast<i32>(value * contentScale);
        };
        const i32 pixelWidth = toPixels(static_cast<f32>(impl_->width));
        const i32 pixelHeight = toPixels(static_cast<f32>(impl_->height));
        gl.Viewport(0, 0, pixelWidth, pixelHeight);
        gl.UseProgram(impl_->program);
        gl.Uniform2f(impl_->uniformSize, static_cast<f32>(impl_->width), static_cast<f32>(impl_->height));
        gl.Uniform1i(impl_->uniformTexture, 0);
        gl.ActiveTexture(Texture0);
        gl.BindTexture(Texture2D, impl_->atlasTexture);
        gl.Enable(Blend);
        gl.BlendFunc(SrcAlpha, OneMinusSrcAlpha);
        gl.Disable(DepthTest);

        impl_->calls = 0;

        if (vertices.length() == 0u) {
            gl.Disable(ScissorTest);

            return;
        }

        gl.BindVertexArray(impl_->vao);
        gl.BindBuffer(ArrayBuffer, impl_->vbo);
        const size_t vertexBytes = vertices.length() * sizeof(Vertex);
        gl.BufferData(ArrayBuffer, static_cast<GLsizeiptr>(vertexBytes), vertices.data(), DynamicDraw);
        gl.BindBuffer(ElementArrayBuffer, impl_->ebo);
        const size_t indexBytes = indices.length() * sizeof(u32);
        gl.BufferData(ElementArrayBuffer, static_cast<GLsizeiptr>(indexBytes), indices.data(), DynamicDraw);

        gl.Enable(ScissorTest);

        auto drawGroup = [&](Group const& group, cx::Rect scissor) noexcept {
            const f32 x0 = scissor.x < 0.0f ? 0.0f : scissor.x;
            const f32 y0 = scissor.y < 0.0f ? 0.0f : scissor.y;
            const f32 x1 = scissor.right() > static_cast<f32>(impl_->width) ? static_cast<f32>(impl_->width) : scissor.right();
            const f32 y1 = scissor.bottom() > static_cast<f32>(impl_->height) ? static_cast<f32>(impl_->height) : scissor.bottom();
            if (!(x1 > x0) || !(y1 > y0)) {
                return;
            }
            const GLint px0 = toPixels(x0);
            const GLint px1 = toPixels(x1);
            const GLint py0 = toPixels(y0);
            const GLint py1 = toPixels(y1);
            const GLint sx = px0;
            const GLint sy = pixelHeight - py1;
            const GLsizei sw = px1 - px0;
            const GLsizei sh = py1 - py0;
            if (sw <= 0 || sh <= 0) {
                return;
            }
            gl.Scissor(sx, sy, sw, sh);
            gl.DrawElements(Triangles, static_cast<GLsizei>(group.indexCount), UnsignedInt, reinterpret_cast<void*>(static_cast<size_t>(group.firstIndex) * sizeof(u32)));
            impl_->calls++;
        };

        const cx::Rect full{0.0f, 0.0f, static_cast<f32>(impl_->width), static_cast<f32>(impl_->height)};
        if (damage == nullptr || damageCount == 0u) {
            for (size_t i = 0; i < groups.length(); ++i) {
                const Group& group = groups[i];
                drawGroup(group, group.clipped ? cx::intersect(group.clip, full) : full);
            }
        } else {
            for (u32 d = 0; d < damageCount; ++d) {
                for (size_t i = 0; i < groups.length(); ++i) {
                    const Group& group = groups[i];
                    const cx::Rect scissor = group.clipped ? cx::intersect(group.clip, damage[d]) : damage[d];
                    drawGroup(group, scissor);
                }
            }
        }

        gl.Disable(ScissorTest);
        gl.BindVertexArray(0);
    }

    i32 GlRenderer::width() const noexcept {
        return impl_->width;
    }

    i32 GlRenderer::height() const noexcept {
        return impl_->height;
    }

    u32 GlRenderer::drawCalls() const noexcept {
        return impl_->calls;
    }

    u32 GlRenderer::vertexCount() const noexcept {
        return static_cast<u32>(impl_->scene.vertices().length());
    }

    u32 GlRenderer::vertexCapacity() const noexcept {
        return static_cast<u32>(impl_->scene.vertices().capacity());
    }

    u32 GlRenderer::atlasGlyphs() const noexcept {
        return impl_->scene.atlasGlyphs();
    }

    u32 GlRenderer::atlasSize() const noexcept {
        return impl_->scene.atlasSize();
    }

    i32 GlRenderer::atlasGlyphWidth(u32 codepoint) const noexcept {
        return impl_->scene.atlasGlyphWidth(codepoint);
    }

    i32 GlRenderer::atlasGlyphHeight(u32 codepoint) const noexcept {
        return impl_->scene.atlasGlyphHeight(codepoint);
    }

    i32 GlRenderer::atlasShapedGlyphWidth(u32 glyphId) const noexcept {
        return impl_->scene.atlasShapedGlyphWidth(glyphId);
    }

    i32 GlRenderer::atlasShapedGlyphHeight(u32 glyphId) const noexcept {
        return impl_->scene.atlasShapedGlyphHeight(glyphId);
    }

    char const* GlRenderer::backendName() const noexcept {
        return "gl";
    }
}
