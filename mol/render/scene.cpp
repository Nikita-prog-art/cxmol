#include <mol/render/scene.h>

#include <std/alg/destruct.h>
#include <new>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

#include <cmath>
#include <cstring>

namespace cx::render {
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

    GlyphSink::~GlyphSink() noexcept = default;

    namespace {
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
            // Text backend identity: setTextBackend() bumps the builder's epoch,
            // so masks rasterized by a previous backend never serve.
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
    }

    struct SceneBuilder::Impl {
        GlyphSink* sink = nullptr;
        cx::StubTextBackend stub;
        cx::TextBackend* text = nullptr;

        f32 contentScale = 1.0f;
        // Effective em scale used to rasterize glyph masks: `contentScale` when
        // the installed backend scales its metrics with TextStyle::size, 1
        // otherwise (see emScaleFor()). Cached; 0 means "recompute".
        f32 emScale = 0.0f;
        u32 fontEpoch = 1;

        stl::Vector<Vertex> vertices;
        stl::Vector<u32> indices;
        stl::Vector<Group> groups;

        AtlasEntry atlas[atlasCapacity];
        u32 atlasUsed = 0;
        u32 atlasX = 0;
        u32 atlasY = 0;
        u32 atlasRowHeight = 0;

        stl::Vector<cx::Glyph> glyphs;
        stl::Vector<cx::Glyph> singleGlyph;
        stl::Buffer mask;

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
                    if (sink != nullptr) {
                        sink->clearAtlas();
                    }
                }
            }

            return atlasX + width <= atlasDimension && atlasY + height <= atlasDimension;
        }

        // Hands the filled mask at the cursor to the backend and records the
        // entry. The rectangle must already be reserved (see reserveMask).
        void storeMask(AtlasEntry& entry, u8 const* pixels, u32 content, u32 kind, u32 sizeKey, i32 width, i32 height, i32 offsetX, i32 offsetY) noexcept {
            if (sink != nullptr) {
                sink->uploadGlyph(atlasX, atlasY, width, height, pixels);
            }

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

            storeMask(entry, static_cast<u8 const*>(mask.data()), codepoint, keyCodepoint, sizeKey, glyphWidth, glyphHeight, 0, 0);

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

            storeMask(entry, static_cast<u8 const*>(mask.data()), source.glyph, keyShapedGlyph, sizeKey, glyphWidth, glyphHeight, -padLeft, 0);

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
                    const cx::TextStyle baseStyle = command.style.size > 0.0f ? command.style : cx::defaultTextStyle();
                    cx::TextStyle style = baseStyle;
                    style.size *= emScale;
                    // The key carries the *display* density, not the effective
                    // raster density, so a backend that cannot re-rasterize still
                    // records one entry per scale (the acceptance contract).
                    const u32 sizeKey = emKey(baseStyle.size * contentScale);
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
    };

    SceneBuilder::SceneBuilder(GlyphSink* sink) noexcept
        : SceneBuilder(OwnPool{}, sink) {
    }

    SceneBuilder::SceneBuilder(OwnPool, GlyphSink* sink) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init(sink);
    }

    SceneBuilder::SceneBuilder(stl::ObjPool* pool, GlyphSink* sink) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init(sink);
    }

    void SceneBuilder::init(GlyphSink* sink) noexcept {
        impl_ = new (pool_->allocate(sizeof(Impl))) Impl();
        impl_->sink = sink;
        impl_->text = &impl_->stub;
    }

    SceneBuilder::~SceneBuilder() noexcept {
        // The implementation borrows the builder's sink and stub; its destructor
        // runs here, while they are still alive, and the memory stays in the pool.
        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    void SceneBuilder::setGlyphSink(GlyphSink* sink) noexcept {
        impl_->sink = sink;
    }

    void SceneBuilder::setTextBackend(cx::TextBackend* backend) noexcept {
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

    cx::TextBackend* SceneBuilder::textBackend() const noexcept {
        return impl_->text;
    }

    void SceneBuilder::setContentScale(f32 scale) noexcept {
        const f32 next = (scale > 0.0f && scale <= 8.0f) ? scale : 1.0f;
        if (next == impl_->contentScale) {
            return;
        }
        impl_->contentScale = next;
        // Re-detect the effective em scale: the atlas key changes with the
        // scale, so the next frame rasterizes fresh masks for the new density.
        impl_->emScale = 0.0f;
    }

    f32 SceneBuilder::contentScale() const noexcept {
        return impl_->contentScale;
    }

    void SceneBuilder::build(cx::DrawList const& list) noexcept {
        Impl& self = *impl_;
        self.vertices.clear();
        self.indices.clear();
        self.groups.clear();

        bool groupOpen = false;
        Group current{};

        auto flush = [&]() noexcept {
            if (groupOpen && current.indexCount > 0u) {
                self.groups.pushBack(current);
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
                current.firstIndex = static_cast<u32>(self.indices.length());
                current.indexCount = 0;
                groupOpen = true;
            }
            const u32 before = static_cast<u32>(self.indices.length());
            self.pushCommand(command);
            current.indexCount += static_cast<u32>(self.indices.length()) - before;
        }
        flush();
    }

    stl::Vector<Vertex> const& SceneBuilder::vertices() const noexcept {
        return impl_->vertices;
    }

    stl::Vector<u32> const& SceneBuilder::indices() const noexcept {
        return impl_->indices;
    }

    stl::Vector<Group> const& SceneBuilder::groups() const noexcept {
        return impl_->groups;
    }

    u32 SceneBuilder::atlasGlyphs() const noexcept {
        return impl_->atlasUsed;
    }

    u32 SceneBuilder::atlasSize() const noexcept {
        return atlasDimension;
    }

    i32 SceneBuilder::atlasGlyphWidth(u32 codepoint) const noexcept {
        const u32 sizeKey = Impl::emKey(cx::defaultTextStyle().size * impl_->contentScale);

        for (u32 i = 0; i < atlasCapacity; ++i) {
            const AtlasEntry& entry = impl_->atlas[i];
            if (entry.used && entry.content == codepoint && entry.kind == keyCodepoint && entry.sizeKey == sizeKey && entry.fontKey == impl_->fontEpoch) {
                return entry.width;
            }
        }

        return 0;
    }

    i32 SceneBuilder::atlasGlyphHeight(u32 codepoint) const noexcept {
        const u32 sizeKey = Impl::emKey(cx::defaultTextStyle().size * impl_->contentScale);

        for (u32 i = 0; i < atlasCapacity; ++i) {
            const AtlasEntry& entry = impl_->atlas[i];
            if (entry.used && entry.content == codepoint && entry.kind == keyCodepoint && entry.sizeKey == sizeKey && entry.fontKey == impl_->fontEpoch) {
                return entry.height;
            }
        }

        return 0;
    }

    i32 SceneBuilder::atlasShapedGlyphWidth(u32 glyphId) const noexcept {
        const u32 sizeKey = Impl::emKey(cx::defaultTextStyle().size * impl_->contentScale);

        for (u32 i = 0; i < atlasCapacity; ++i) {
            const AtlasEntry& entry = impl_->atlas[i];
            if (entry.used && entry.content == glyphId && entry.kind == keyShapedGlyph && entry.sizeKey == sizeKey && entry.fontKey == impl_->fontEpoch) {
                return entry.width;
            }
        }

        return 0;
    }

    i32 SceneBuilder::atlasShapedGlyphHeight(u32 glyphId) const noexcept {
        const u32 sizeKey = Impl::emKey(cx::defaultTextStyle().size * impl_->contentScale);

        for (u32 i = 0; i < atlasCapacity; ++i) {
            const AtlasEntry& entry = impl_->atlas[i];
            if (entry.used && entry.content == glyphId && entry.kind == keyShapedGlyph && entry.sizeKey == sizeKey && entry.fontKey == impl_->fontEpoch) {
                return entry.height;
            }
        }

        return 0;
    }
}
