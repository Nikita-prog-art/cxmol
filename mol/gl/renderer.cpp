#include <mol/gl/renderer.h>

#include <mol/gl/gl_api.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

#include <cmath>
#include <cstdio>
#include <cstring>

namespace cx::gl {
    GlSurface::~GlSurface() noexcept = default;

    bool scalesWithStyleSize(cx::TextBackend const& backend, f32 scale) noexcept {
        const cx::TextStyle logical = cx::defaultTextStyle();
        cx::TextStyle scaled = logical;
        scaled.size = logical.size * (scale > 0.0f ? scale : 1.0f);
        const cx::TextMetrics before = backend.metrics(logical);
        const cx::TextMetrics after = backend.metrics(scaled);
        const f32 boxBefore = before.ascent + before.descent;
        const f32 boxAfter = after.ascent + after.descent;

        // A scalable backend reports a different line box for a different style
        // size (it grows with `scale`, shrinks below 1); the stub returns the
        // same fixed box. Half a pixel absorbs hinting/rounding — the smallest
        // real response at these sizes is more than a pixel.
        return boxBefore > 0.0f && (boxAfter - boxBefore > 0.5f || boxBefore - boxAfter > 0.5f);
    }
}

namespace cx::gl {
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

        struct Vertex {
            f32 x;
            f32 y;
            f32 u;
            f32 v;
            f32 r;
            f32 g;
            f32 b;
            f32 a;
            f32 rectX;
            f32 rectY;
            f32 rectW;
            f32 rectH;
            f32 radius;
            f32 mode;
        };

        struct Group {
            cx::Rect clip;
            bool clipped = false;
            u32 firstIndex = 0;
            u32 indexCount = 0;
        };

        // What the atlas caches beside (font epoch, physical em): a shaper's
        // glyph id, or the code point when the backend has no shaper (B13). A
        // glyph id is face-relative and numerically unrelated to code points, so
        // the kind is part of the key: an isolated form cached from a code point
        // must never serve a joined form that happens to share the number.
        constexpr u32 keyCodepoint = 0;
        constexpr u32 keyShapedGlyph = 1;

        struct AtlasEntry {
            u32 content = 0; // glyph id (keyShapedGlyph) or code point (keyCodepoint)
            u32 kind = keyCodepoint;
            // Physical em size in 1/64 px: the "style size x content scale"
            // component of the key, so a DPI change is a cache miss and the
            // glyph is re-rasterized at the new density.
            u32 sizeKey = 0;
            // Text backend identity: setTextBackend() bumps the renderer's
            // epoch, so masks rasterized by a previous backend never serve.
            u32 fontKey = 0;
            bool used = false;
            // Mask top-left relative to the glyph origin, in physical pixels:
            // negative for a shaped glyph whose cell carries an overhang margin,
            // 0 when the mask is the isolated code point's own cell.
            i32 offsetX = 0;
            i32 offsetY = 0;
            f32 u0 = 0.0f;
            f32 v0 = 0.0f;
            f32 u1 = 0.0f;
            f32 v1 = 0.0f;
            i32 width = 0;
            i32 height = 0;
        };

        constexpr u32 atlasDimension = 1024;
        constexpr u32 atlasCapacity = 4096;

        u32 mixKey(u32 value) noexcept {
            value ^= value >> 16;
            value *= 0x7feb352du;
            value ^= value >> 15;
            value *= 0x846ca68bu;
            value ^= value >> 16;

            return value;
        }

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

    struct GlRenderer::Impl {
        GlSurface* surface = nullptr;
        cx::StubTextBackend stub;
        cx::TextBackend* text = nullptr;

        u32 program = 0;
        u32 vao = 0;
        u32 vbo = 0;
        u32 ebo = 0;
        GLint uniformSize = -1;
        GLint uniformTexture = -1;

        i32 width = 0;
        i32 height = 0;
        f32 contentScale = 1.0f;
        // Effective em scale used to rasterize glyph masks: `contentScale` when
        // the installed backend scales its metrics with TextStyle::size, 1
        // otherwise (see emScaleFor()). Cached; 0 means "recompute".
        f32 emScale = 0.0f;
        u32 fontEpoch = 1;

        stl::Vector<Vertex> vertices;
        stl::Vector<u32> indices;
        stl::Vector<Group> groups;

        u32 atlasTexture = 0;
        AtlasEntry atlas[atlasCapacity];
        u32 atlasUsed = 0;
        u32 atlasX = 0;
        u32 atlasY = 0;
        u32 atlasRowHeight = 0;

        stl::Vector<cx::Glyph> glyphs;
        stl::Vector<cx::Glyph> singleGlyph;
        stl::Buffer mask;

        u32 calls = 0;

        // The atlas key's "font x style size x content scale" part, in 1/64 px
        // of the physical em: finer than any hinting grid, so every scale the
        // renderer accepts gets its own rasterization.
        static u32 emKey(f32 em) noexcept {
            return em > 0.0f && em < 1.0e6f ? static_cast<u32>(em * 64.0f + 0.5f) : 0u;
        }

        // The em scale to rasterize at: the display density when the backend
        // honours the larger style size, 1 when it does not. Only the stub
        // ignores `TextStyle::size` by contract; asking it for a 32 px glyph
        // would return the same 8 px box, which would then be letter-spaced
        // against logical advances, so its fixed mask is magnified instead.
        // Detected once per backend/content scale from the backend's own
        // metrics (no contract change, no per-glyph branching).
        f32 emScaleFor() noexcept {
            if (emScale > 0.0f) {
                return emScale;
            }
            emScale = (text != nullptr && scalesWithStyleSize(*text, contentScale)) ? contentScale : 1.0f;

            return emScale;
        }

        cx::TextStyle emStyle() noexcept {
            cx::TextStyle style = cx::defaultTextStyle();
            style.size *= emScaleFor();

            return style;
        }

        void resetAtlas() noexcept {
            for (u32 i = 0; i < atlasCapacity; ++i) {
                atlas[i] = AtlasEntry{};
            }
            atlasUsed = 0;
            atlasX = 0;
            atlasY = 0;
            atlasRowHeight = 0;
        }

        AtlasEntry* findEntry(u32 content, u32 kind, u32 sizeKey) noexcept {
            const u32 start = mixKey(content ^ (kind * 0x9e3779b9u) ^ (sizeKey * 2654435761u) ^ (fontEpoch * 2246822519u)) % atlasCapacity;

            for (u32 step = 0; step < atlasCapacity; ++step) {
                AtlasEntry& entry = atlas[(start + step) % atlasCapacity];
                if (!entry.used) {
                    return &entry;
                }
                if (entry.content == content && entry.kind == kind && entry.sizeKey == sizeKey && entry.fontKey == fontEpoch) {
                    return &entry;
                }
            }

            return nullptr;
        }

        // Finds the slot for a key, reclaiming the whole atlas (entries and
        // texture) when the fixed table is full. The cache never grows.
        AtlasEntry* lookup(u32 content, u32 kind, u32 sizeKey) noexcept {
            AtlasEntry* entry = findEntry(content, kind, sizeKey);
            if (entry == nullptr) {
                resetAtlas();
                entry = findEntry(content, kind, sizeKey);
            }

            return entry;
        }

        // Moves the atlas cursor so a `width` x `height` mask fits, wrapping to
        // the next row and finally reclaiming the whole 1024 square. The caller
        // must not advance the cursor: storeMask() does it.
        bool reserveMask(u32 width, u32 height) noexcept {
            if (width == 0u || height == 0u || width > atlasDimension || height > atlasDimension) {
                return false;
            }
            if (atlasX + width > atlasDimension || atlasY + height > atlasDimension) {
                if (atlasX + width > atlasDimension) {
                    atlasX = 0;
                    atlasY += atlasRowHeight + 1u;
                    atlasRowHeight = 0;
                }
                if (atlasX + width > atlasDimension || atlasY + height > atlasDimension) {
                    resetAtlas();
                    api().TexSubImage2D(Texture2D, 0, 0, 0, 1, 1, Red, UnsignedByte, nullptr);
                }
            }

            return atlasX + width <= atlasDimension && atlasY + height <= atlasDimension;
        }

        // Uploads the filled mask at the cursor and records the entry. The
        // rectangle must already be reserved (see reserveMask).
        void storeMask(AtlasEntry& entry, u8 const* pixels, u32 content, u32 kind, u32 sizeKey, i32 width, i32 height, i32 offsetX, i32 offsetY) noexcept {
            Api& gl = api();
            gl.PixelStorei(UnpackAlignment, 1);
            gl.TexSubImage2D(Texture2D, 0, static_cast<GLint>(atlasX), static_cast<GLint>(atlasY), width, height, Red, UnsignedByte, pixels);

            entry.content = content;
            entry.kind = kind;
            entry.sizeKey = sizeKey;
            entry.fontKey = fontEpoch;
            entry.used = true;
            entry.offsetX = offsetX;
            entry.offsetY = offsetY;
            entry.width = width;
            entry.height = height;
            entry.u0 = (static_cast<f32>(atlasX) + 0.5f) / static_cast<f32>(atlasDimension);
            entry.v0 = (static_cast<f32>(atlasY) + 0.5f) / static_cast<f32>(atlasDimension);
            entry.u1 = (static_cast<f32>(atlasX) + static_cast<f32>(width) - 0.5f) / static_cast<f32>(atlasDimension);
            entry.v1 = (static_cast<f32>(atlasY) + static_cast<f32>(height) - 0.5f) / static_cast<f32>(atlasDimension);

            atlasUsed++;
            atlasX += static_cast<u32>(width) + 1u;
            atlasRowHeight = atlasRowHeight > static_cast<u32>(height) ? atlasRowHeight : static_cast<u32>(height);
        }

        // The pre-B4 path: a backend without a shaper (stub, sdl_ttf) shapes the
        // code point into its isolated mask and the entry is keyed by that code
        // point. Unchanged on purpose — it is the fallback contract.
        bool uploadCodepoint(AtlasEntry& entry, u32 codepoint, u32 sizeKey, cx::TextStyle style) noexcept {
            char utf8[4] = {};
            u32 length = 0;
            if (codepoint < 0x80u) {
                utf8[0] = static_cast<char>(codepoint);
                length = 1;
            } else if (codepoint < 0x800u) {
                utf8[0] = static_cast<char>(0xC0u | (codepoint >> 6));
                utf8[1] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
                length = 2;
            } else if (codepoint < 0x10000u) {
                utf8[0] = static_cast<char>(0xE0u | (codepoint >> 12));
                utf8[1] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
                utf8[2] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
                length = 3;
            } else {
                utf8[0] = static_cast<char>(0xF0u | (codepoint >> 18));
                utf8[1] = static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu));
                utf8[2] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
                utf8[3] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
                length = 4;
            }

            if (singleGlyph.capacity() < 2u) {
                singleGlyph.grow(2u);
            }
            const cx::ShapedText shaped =
                text->shape(stl::StringView{reinterpret_cast<const u8*>(utf8), static_cast<size_t>(length)}, style, singleGlyph.mutData(), singleGlyph.capacity());
            const cx::Size size = cx::coverageSize(shaped);
            const i32 glyphWidth = static_cast<i32>(size.w);
            const i32 glyphHeight = static_cast<i32>(size.h);
            if (glyphWidth <= 0 || glyphHeight <= 0) {
                return false;
            }
            if (!reserveMask(static_cast<u32>(glyphWidth), static_cast<u32>(glyphHeight))) {
                return false;
            }

            const size_t maskBytes = static_cast<size_t>(glyphWidth) * static_cast<size_t>(glyphHeight);
            if (mask.length() < maskBytes) {
                mask.grow(maskBytes);
            }
            std::memset(mask.mutData(), 0, maskBytes);
            if (!text->rasterize(shaped, cx::Point{0.0f, 0.0f}, static_cast<u8*>(mask.mutData()), glyphWidth, glyphHeight, glyphWidth)) {
                return false;
            }

            storeMask(entry, static_cast<u8 const*>(mask.mutData()), codepoint, keyCodepoint, sizeKey, glyphWidth, glyphHeight, 0, 0);

            return true;
        }

        // B13: a shaper's glyph id gets its own mask, so joined forms, ligatures
        // and RTL runs paint the ink the CPU paints. The cell is the glyph's
        // advance plus a small overhang margin: a joined outline can reach left
        // of its origin, and a ligature can overhang its advance. A zero-advance
        // combining mark has no advance to bound it, so its cell is a line box
        // wide (rasterize() has no mark offset, so its ink sits at the origin).
        bool uploadShaped(AtlasEntry& entry, cx::Glyph const& source, f32 ascent, f32 descent, u32 sizeKey) noexcept {
            if (!(ascent >= 0.0f) || !(descent >= 0.0f)) {
                return false;
            }
            const f32 advance = source.advance > 0.0f ? source.advance : 0.0f;
            constexpr i32 padLeft = 2;
            constexpr i32 padRight = 1;
            const i32 cell = advance > 0.0f ? static_cast<i32>(std::ceil(advance)) : static_cast<i32>(std::ceil(ascent));
            const i32 glyphWidth = cell + padLeft + padRight;
            const i32 glyphHeight = static_cast<i32>(ascent + descent);
            if (glyphWidth <= 0 || glyphHeight <= 0) {
                return false;
            }
            if (!reserveMask(static_cast<u32>(glyphWidth), static_cast<u32>(glyphHeight))) {
                return false;
            }

            const size_t maskBytes = static_cast<size_t>(glyphWidth) * static_cast<size_t>(glyphHeight);
            if (mask.length() < maskBytes) {
                mask.grow(maskBytes);
            }
            std::memset(mask.mutData(), 0, maskBytes);

            cx::Glyph glyph = source;
            glyph.x = 0.0f;
            const cx::ShapedText one{&glyph, 1, advance, ascent, descent, 1, false};
            if (!text->rasterize(one, cx::Point{static_cast<f32>(padLeft), 0.0f}, static_cast<u8*>(mask.mutData()), glyphWidth, glyphHeight, glyphWidth)) {
                return false;
            }

            storeMask(entry, static_cast<u8 const*>(mask.mutData()), source.glyph, keyShapedGlyph, sizeKey, glyphWidth, glyphHeight, -padLeft, 0);

            return true;
        }

        AtlasEntry* codepointEntry(u32 codepoint, u32 sizeKey, cx::TextStyle style) noexcept {
            AtlasEntry* entry = lookup(codepoint, keyCodepoint, sizeKey);
            if (entry == nullptr) {
                return nullptr;
            }
            if (entry->used) {
                return entry;
            }

            return uploadCodepoint(*entry, codepoint, sizeKey, style) ? entry : nullptr;
        }

        AtlasEntry* shapedEntry(cx::Glyph const& glyph, f32 ascent, f32 descent, u32 sizeKey) noexcept {
            AtlasEntry* entry = lookup(glyph.glyph, keyShapedGlyph, sizeKey);
            if (entry == nullptr) {
                return nullptr;
            }
            if (entry->used) {
                return entry;
            }

            return uploadShaped(*entry, glyph, ascent, descent, sizeKey) ? entry : nullptr;
        }

        void pushQuad(f32 x, f32 y, f32 w, f32 h, f32 u0, f32 v0, f32 u1, f32 v1, cx::Color color, f32 radius, f32 mode) noexcept {
            const u32 base = static_cast<u32>(vertices.length());
            const f32 r = static_cast<f32>(color.r) / 255.0f;
            const f32 g = static_cast<f32>(color.g) / 255.0f;
            const f32 b = static_cast<f32>(color.b) / 255.0f;
            const f32 a = static_cast<f32>(color.a) / 255.0f;

            vertices.pushBack(Vertex{x, y, u0, v0, r, g, b, a, x, y, w, h, radius, mode});
            vertices.pushBack(Vertex{x + w, y, u1, v0, r, g, b, a, x, y, w, h, radius, mode});
            vertices.pushBack(Vertex{x + w, y + h, u1, v1, r, g, b, a, x, y, w, h, radius, mode});
            vertices.pushBack(Vertex{x, y + h, u0, v1, r, g, b, a, x, y, w, h, radius, mode});

            indices.pushBack(base + 0u);
            indices.pushBack(base + 1u);
            indices.pushBack(base + 2u);
            indices.pushBack(base + 0u);
            indices.pushBack(base + 2u);
            indices.pushBack(base + 3u);
        }

        void pushCommand(cx::DrawCommand const& command) noexcept {
            switch (command.kind) {
                case cx::DrawCommandKind::Rect: {
                    // Software GL (llvmpipe) spends most of its time on the
                    // per-pixel SDF of the full-window background fills; those
                    // cover whole pixels, so a plain fill is both faster and
                    // identical. Small rects keep the SDF edge.
                    // Axis-aligned rectangles are pixel-snapped in the CPU
                    // rasterizer as well (whole-pixel scissor), so a plain fill
                    // is the matching, much cheaper path on software GL; rounded
                    // shapes keep the SDF edge.
                    pushQuad(command.rect.x, command.rect.y, command.rect.w, command.rect.h, 0.0f, 0.0f, 0.0f, 0.0f, command.color, 0.0f, 2.0f);
                    break;
                }
                case cx::DrawCommandKind::Round: {
                    const f32 limit = command.rect.w < command.rect.h ? command.rect.w : command.rect.h;
                    f32 radius = command.radius > 0.0f ? command.radius : 0.0f;
                    radius = radius < limit * 0.5f ? radius : limit * 0.5f;
                    pushQuad(command.rect.x, command.rect.y, command.rect.w, command.rect.h, 0.0f, 0.0f, 0.0f, 0.0f, command.color, radius, 0.0f);
                    break;
                }
                case cx::DrawCommandKind::Text: {
                    if (command.text.length() == 0u || text == nullptr) {
                        break;
                    }
                    // Shape the run at the rasterization em: the physical size on
                    // a scalable backend, the logical size when the backend
                    // ignores TextStyle::size (emScaleFor). Glyph advances,
                    // ascent and the ink masks then all describe the same em.
                    const f32 emScale = emScaleFor();
                    const cx::TextStyle style = emStyle();
                    // The key carries the *display* density, not the effective
                    // raster density, so a backend that cannot re-rasterize still
                    // records one entry per scale (the acceptance contract).
                    const u32 sizeKey = emKey(cx::defaultTextStyle().size * contentScale);
                    if (glyphs.capacity() < command.text.length()) {
                        glyphs.grow(command.text.length());
                    }
                    cx::ShapedText shaped = text->shape(command.text, style, glyphs.mutData(), glyphs.capacity());
                    if (shaped.truncated && glyphs.capacity() < shaped.clusters) {
                        glyphs.grow(shaped.clusters);
                        shaped = text->shape(command.text, style, glyphs.mutData(), glyphs.capacity());
                    }
                    // Em-space origin snapped to the physical pixel grid: the CPU
                    // rasterizer places the run mask at floor(origin), and a
                    // whole-pixel quad keeps bilinear atlas sampling on texel
                    // centres instead of smearing each glyph over two pixels.
                    const f32 left = std::floor(command.point.x * emScale);
                    const f32 top = std::floor(command.point.y * emScale - shaped.ascent);
                    for (size_t i = 0; i < shaped.count; ++i) {
                        const cx::Glyph& glyph = shaped.glyphs[i];
                        if (glyph.codepoint == static_cast<u32>(' ')) {
                            continue;
                        }
                        // B13: a shaper's id gets the joined/ligated mask; a
                        // backend without a shaper keeps the code point path
                        // (the stub and sdl_ttf stamp noGlyphId). The mask's
                        // own offset (an overhang margin on a shaped cell) is in
                        // physical pixels, so it is added before the em
                        // conversion.
                        const bool byGlyph = glyph.glyph != cx::noGlyphId;
                        const AtlasEntry* entry = byGlyph ? shapedEntry(glyph, shaped.ascent, shaped.descent, sizeKey) : codepointEntry(glyph.codepoint, sizeKey, style);
                        if (entry == nullptr) {
                            continue;
                        }
                        pushQuad(
                            (left + glyph.x + static_cast<f32>(entry->offsetX)) / emScale,
                            (top + static_cast<f32>(entry->offsetY)) / emScale,
                            static_cast<f32>(entry->width) / emScale,
                            static_cast<f32>(entry->height) / emScale,
                            entry->u0,
                            entry->v0,
                            entry->u1,
                            entry->v1,
                            command.color,
                            0.0f,
                            1.0f
                        );
                    }
                    break;
                }
                case cx::DrawCommandKind::Clip:
                case cx::DrawCommandKind::Unclip:
                case cx::DrawCommandKind::Image:
                    break;
            }
        }

        void build(cx::DrawList const& list) noexcept {
            vertices.clear();
            indices.clear();
            groups.clear();

            bool groupOpen = false;
            Group current{};

            auto flush = [&]() noexcept {
                if (groupOpen && current.indexCount > 0u) {
                    groups.pushBack(current);
                }
                groupOpen = false;
            };

            const size_t count = list.size();
            for (size_t i = 0; i < count; ++i) {
                const cx::DrawCommand command = list.commands()[i];
                if (command.kind == cx::DrawCommandKind::Clip || command.kind == cx::DrawCommandKind::Unclip) {
                    continue;
                }
                const bool clipped = command.clipped;
                const cx::Rect clip = clipped ? command.clip : cx::Rect{};
                if (!groupOpen || clipped != current.clipped || (clipped && (clip.x != current.clip.x || clip.y != current.clip.y || clip.w != current.clip.w || clip.h != current.clip.h))) {
                    flush();
                    current = Group{};
                    current.clip = clip;
                    current.clipped = clipped;
                    current.firstIndex = static_cast<u32>(indices.length());
                    current.indexCount = 0;
                    groupOpen = true;
                }
                const u32 before = static_cast<u32>(indices.length());
                pushCommand(command);
                current.indexCount += static_cast<u32>(indices.length()) - before;
            }
            flush();
        }
    };

    GlRenderer::GlRenderer() noexcept : impl_(new Impl()) {
        impl_->text = &impl_->stub;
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
        delete impl_;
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
        gl.TexImage2D(Texture2D, 0, static_cast<GLint>(R8), static_cast<GLsizei>(atlasDimension), static_cast<GLsizei>(atlasDimension), 0, Red, UnsignedByte, nullptr);
        gl.TexParameteri(Texture2D, TextureMinFilter, static_cast<GLint>(Linear));
        gl.TexParameteri(Texture2D, TextureMagFilter, static_cast<GLint>(Linear));
        gl.TexParameteri(Texture2D, TextureWrapS, static_cast<GLint>(ClampToEdge));
        gl.TexParameteri(Texture2D, TextureWrapT, static_cast<GLint>(ClampToEdge));
        impl_->resetAtlas();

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
        const f32 next = (scale > 0.0f && scale <= 8.0f) ? scale : 1.0f;
        if (next == impl_->contentScale) {
            return;
        }
        impl_->contentScale = next;
        // Re-detect the effective em scale: the atlas key changes with the
        // scale, so the next frame rasterizes fresh masks for the new density.
        impl_->emScale = 0.0f;
    }

    f32 GlRenderer::contentScale() const noexcept {
        return impl_->contentScale;
    }

    void GlRenderer::setTextBackend(cx::TextBackend* backend) noexcept {
        cx::TextBackend* next = backend != nullptr ? backend : &impl_->stub;
        if (next == impl_->text) {
            return;
        }
        impl_->text = next;
        // A different backend means different font bytes: bump the cache key's
        // backend component and reclaim the old masks.
        impl_->fontEpoch++;
        impl_->emScale = 0.0f;
        impl_->resetAtlas();
    }

    cx::TextBackend* GlRenderer::textBackend() const noexcept {
        return impl_->text;
    }

    void GlRenderer::draw(cx::DrawList const& list, cx::Rect const* damage, u32 damageCount) noexcept {
        if (!valid() || impl_->surface == nullptr || !impl_->surface->makeCurrent()) {
            return;
        }

        Api& gl = api();

        impl_->build(list);

        gl.BindFramebuffer(Framebuffer, impl_->surface->framebuffer());
        // The draw list is in logical coordinates (u_size); a windowed HiDPI
        // surface maps them onto a larger physical viewport.
        const f32 contentScale = impl_->contentScale;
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

        if (impl_->vertices.length() == 0u) {
            gl.Disable(ScissorTest);

            return;
        }

        gl.BindVertexArray(impl_->vao);
        gl.BindBuffer(ArrayBuffer, impl_->vbo);
        const size_t vertexBytes = impl_->vertices.length() * sizeof(Vertex);
        gl.BufferData(ArrayBuffer, static_cast<GLsizeiptr>(vertexBytes), impl_->vertices.data(), DynamicDraw);
        gl.BindBuffer(ElementArrayBuffer, impl_->ebo);
        const size_t indexBytes = impl_->indices.length() * sizeof(u32);
        gl.BufferData(ElementArrayBuffer, static_cast<GLsizeiptr>(indexBytes), impl_->indices.data(), DynamicDraw);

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
            for (size_t i = 0; i < impl_->groups.length(); ++i) {
                const Group& group = impl_->groups[i];
                drawGroup(group, group.clipped ? cx::intersect(group.clip, full) : full);
            }
        } else {
            for (u32 d = 0; d < damageCount; ++d) {
                for (size_t i = 0; i < impl_->groups.length(); ++i) {
                    const Group& group = impl_->groups[i];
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
        return static_cast<u32>(impl_->vertices.length());
    }

    u32 GlRenderer::vertexCapacity() const noexcept {
        return static_cast<u32>(impl_->vertices.capacity());
    }

    u32 GlRenderer::atlasGlyphs() const noexcept {
        return impl_->atlasUsed;
    }

    u32 GlRenderer::atlasSize() const noexcept {
        return atlasDimension;
    }

    i32 GlRenderer::atlasExtent(u32 content, u32 kind, bool width) const noexcept {
        // Same key as the draw path for the current backend and display
        // density; a glyph cached for another scale does not answer.
        const u32 sizeKey = Impl::emKey(cx::defaultTextStyle().size * impl_->contentScale);

        for (u32 i = 0; i < atlasCapacity; ++i) {
            const AtlasEntry& entry = impl_->atlas[i];
            if (entry.used && entry.content == content && entry.kind == kind && entry.sizeKey == sizeKey && entry.fontKey == impl_->fontEpoch) {
                return width ? entry.width : entry.height;
            }
        }

        return 0;
    }

    i32 GlRenderer::atlasGlyphWidth(u32 codepoint) const noexcept {
        return atlasExtent(codepoint, keyCodepoint, true);
    }

    i32 GlRenderer::atlasGlyphHeight(u32 codepoint) const noexcept {
        return atlasExtent(codepoint, keyCodepoint, false);
    }

    i32 GlRenderer::atlasShapedGlyphWidth(u32 glyphId) const noexcept {
        return atlasExtent(glyphId, keyShapedGlyph, true);
    }

    i32 GlRenderer::atlasShapedGlyphHeight(u32 glyphId) const noexcept {
        return atlasExtent(glyphId, keyShapedGlyph, false);
    }
}
