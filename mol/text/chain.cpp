#include <mol/text/chain.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>

using namespace cx;

namespace {
    // Per-face raster scratch, process-wide and bounded exactly like the raster
    // module's text scratch: the steady state never reallocates, and a
    // pathological run is refused instead of allocating without limit.
    constexpr size_t maxScratchBytes = 64u * 1024u * 1024u;

namespace {
    // True when the cluster asks for emoji presentation: it carries the emoji
    // variation selector, a keycap mark, a ZWJ, a skin tone, a tag or a
    // regional indicator. Such a cluster belongs to the color face even when
    // the UI face also has a glyph for its base code point ('1' in a keycap,
    // say), because only the color face has the sequence itself.
    bool prefersColorFace(stl::StringView text, size_t start, size_t end) noexcept {
        size_t position = start;

        while (position < end) {
            u32 codepoint = 0;

            if (utf8Decode(text, position, codepoint) == 0) {
                break;
            }

            if (codepoint == 0xFE0Fu || codepoint == 0x20E3u || codepoint == 0x200Du ||
                codepoint == 0xFE0Eu || (codepoint >= 0x1F3FBu && codepoint <= 0x1F3FFu) ||
                (codepoint >= 0xE0020u && codepoint <= 0xE007Fu) ||
                (codepoint >= 0x1F1E6u && codepoint <= 0x1F1FFu)) {
                return true;
            }

            position += utf8Decode(text, position, codepoint);
        }

        return false;
    }
} // namespace

    struct ChainScratch {
        stl::Buffer mask;
        stl::Buffer subpixel;
        stl::Buffer rgba;
        stl::Vector<cx::Glyph> glyphs;
    };

    ChainScratch& chainScratch() noexcept {
        static ChainScratch scratch;

        return scratch;
    }

    i32 floorToI32(f32 value) noexcept {
        const i32 truncated = static_cast<i32>(value);

        return value < static_cast<f32>(truncated) ? truncated - 1 : truncated;
    }

    i32 ceilToI32(f32 value) noexcept {
        const i32 truncated = static_cast<i32>(value);

        return value > static_cast<f32>(truncated) ? truncated + 1 : truncated;
    }

    // dst = max(dst, src) over the overlap of a source buffer placed at (atX,
    // atY) and the destination. Used to merge per-face A8 coverage the same way
    // a single backend merges its glyphs.
    void blitMax(u8* dst, i32 dstWidth, i32 dstHeight, i32 dstStride, const u8* src, i32 srcWidth, i32 srcHeight, i32 atX, i32 atY) noexcept {
        const i32 left = atX < 0 ? 0 : atX;
        const i32 top = atY < 0 ? 0 : atY;
        const i32 right = atX + srcWidth > dstWidth ? dstWidth : atX + srcWidth;
        const i32 bottom = atY + srcHeight > dstHeight ? dstHeight : atY + srcHeight;

        for (i32 y = top; y < bottom; ++y) {
            const u8* srcRow = src + static_cast<size_t>(y - atY) * static_cast<size_t>(srcWidth);
            u8* dstRow = dst + static_cast<size_t>(y) * static_cast<size_t>(dstStride);

            for (i32 x = left; x < right; ++x) {
                const u8 value = srcRow[x - atX];

                if (value > dstRow[x]) {
                    dstRow[x] = value;
                }
            }
        }
    }

    // The same max merge for RGB subpixel coverage: three bytes per pixel.
    void blitMaxSubpixel(u8* dst, i32 dstWidth, i32 dstHeight, i32 dstStride, const u8* src, i32 srcWidth, i32 srcHeight, i32 atX, i32 atY) noexcept {
        const i32 left = atX < 0 ? 0 : atX;
        const i32 top = atY < 0 ? 0 : atY;
        const i32 right = atX + srcWidth > dstWidth ? dstWidth : atX + srcWidth;
        const i32 bottom = atY + srcHeight > dstHeight ? dstHeight : atY + srcHeight;

        for (i32 y = top; y < bottom; ++y) {
            const u8* srcRow = src + (static_cast<size_t>(y - atY) * static_cast<size_t>(srcWidth) + static_cast<size_t>(0)) * 3u;
            u8* dstRow = dst + static_cast<size_t>(y) * static_cast<size_t>(dstStride);

            for (i32 x = left; x < right; ++x) {
                const u8* srcPixel = srcRow + static_cast<size_t>(x - atX) * 3u;
                u8* dstPixel = dstRow + static_cast<size_t>(x) * 3u;

                for (i32 channel = 0; channel < 3; ++channel) {
                    if (srcPixel[channel] > dstPixel[channel]) {
                        dstPixel[channel] = srcPixel[channel];
                    }
                }
            }
        }
    }

    // Premultiplied source-over: dst = src + dst * (1 - srcA). Both buffers are
    // premultiplied RGBA8, so the color channels need no division.
    void blitOver(u8* dst, i32 dstWidth, i32 dstHeight, i32 dstStride, const u8* src, i32 srcWidth, i32 srcHeight, i32 atX, i32 atY) noexcept {
        const i32 left = atX < 0 ? 0 : atX;
        const i32 top = atY < 0 ? 0 : atY;
        const i32 right = atX + srcWidth > dstWidth ? dstWidth : atX + srcWidth;
        const i32 bottom = atY + srcHeight > dstHeight ? dstHeight : atY + srcHeight;

        for (i32 y = top; y < bottom; ++y) {
            const u8* srcRow = src + static_cast<size_t>(y - atY) * static_cast<size_t>(srcWidth) * 4u;
            u8* dstRow = dst + static_cast<size_t>(y) * static_cast<size_t>(dstStride);

            for (i32 x = left; x < right; ++x) {
                const u8* source = srcRow + static_cast<size_t>(x - atX) * 4u;
                u8* target = dstRow + static_cast<size_t>(x) * 4u;
                const u32 sourceAlpha = source[3];

                if (sourceAlpha == 0) {
                    continue;
                }
                if (sourceAlpha == 255) {
                    target[0] = source[0];
                    target[1] = source[1];
                    target[2] = source[2];
                    target[3] = 255;
                    continue;
                }

                const u32 keep = 255u - sourceAlpha;

                target[0] = static_cast<u8>(source[0] + (static_cast<u32>(target[0]) * keep + 127u) / 255u);
                target[1] = static_cast<u8>(source[1] + (static_cast<u32>(target[1]) * keep + 127u) / 255u);
                target[2] = static_cast<u8>(source[2] + (static_cast<u32>(target[2]) * keep + 127u) / 255u);
                target[3] = static_cast<u8>(sourceAlpha + (static_cast<u32>(target[3]) * keep + 127u) / 255u);
            }
        }
    }

    // Tints an A8 coverage mask with textColor into premultiplied RGBA.
    void tintMask(const u8* mask, i32 width, i32 height, cx::Color color, u8* rgba) noexcept {
        for (i32 y = 0; y < height; ++y) {
            const u8* maskRow = mask + static_cast<size_t>(y) * static_cast<size_t>(width);
            u8* row = rgba + static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;

            for (i32 x = 0; x < width; ++x) {
                const u32 coverage = maskRow[x];
                const u32 alpha = (static_cast<u32>(color.a) * coverage + 127u) / 255u;

                row[x * 4u + 0] = static_cast<u8>((static_cast<u32>(color.r) * alpha + 127u) / 255u);
                row[x * 4u + 1] = static_cast<u8>((static_cast<u32>(color.g) * alpha + 127u) / 255u);
                row[x * 4u + 2] = static_cast<u8>((static_cast<u32>(color.b) * alpha + 127u) / 255u);
                row[x * 4u + 3] = static_cast<u8>(alpha);
            }
        }
    }
} // namespace

cx::FontChain::FontChain() noexcept = default;

cx::FontChain::~FontChain() noexcept = default;

bool cx::FontChain::add(const TextBackend* backend) noexcept {
    return add(backend, FaceStyle{});
}

bool cx::FontChain::add(const TextBackend* backend, FaceStyle style) noexcept {
    if (backend == nullptr || count_ >= maxFaces) {
        return false;
    }

    faces_[count_] = backend;
    faceStyles_[count_] = style;
    ++count_;

    return true;
}

namespace {
// Higher is a better style match. The family request dominates, then weight,
// then slant; equal scores keep registration order.
int faceScore(cx::FontChain::FaceStyle face, cx::TextStyle style) noexcept {
    const bool wantBold = style.weight >= 600.0f;
    int score = 0;

    if (face.family == style.family) {
        score += 100;
    }
    if (face.bold == wantBold) {
        score += 10;
    }
    if (face.italic == style.italic) {
        score += 1;
    }

    return score;
}
} // namespace

void cx::FontChain::styleOrder(TextStyle style, size_t* order) const noexcept {
    size_t used = 0;

    for (size_t i = 0; i < count_; ++i) {
        const int score = faceScore(faceStyles_[i], style);
        size_t at = used;

        while (at > 0 && faceScore(faceStyles_[order[at - 1]], style) < score) {
            order[at] = order[at - 1];
            --at;
        }

        order[at] = i;
        ++used;
    }
}

bool cx::FontChain::match(stl::StringView family) const noexcept {
    for (size_t i = 0; i < count_; ++i) {
        if (faces_[i]->match(family)) {
            return true;
        }
    }

    return false;
}

bool cx::FontChain::covers(u32 codepoint) const noexcept {
    for (size_t i = 0; i < count_; ++i) {
        if (faces_[i]->covers(codepoint)) {
            return true;
        }
    }

    return false;
}

bool cx::FontChain::hasColor() const noexcept {
    for (size_t i = 0; i < count_; ++i) {
        if (faces_[i]->hasColor()) {
            return true;
        }
    }

    return false;
}

cx::TextMetrics cx::FontChain::metrics(TextStyle style) const noexcept {
    if (count_ == 0) {
        return TextMetrics{0.0f, 0.0f, 0.0f, 0.0f};
    }

    size_t order[maxFaces];

    styleOrder(style, order);

    return faces_[order[0]]->metrics(style);
}

f32 cx::FontChain::lineAdvance(stl::StringView text, TextStyle style) const noexcept {
    if (count_ == 0) {
        return 0.0f;
    }

    const size_t length = text.length();

    if (length == 0) {
        return 0.0f;
    }

    size_t order[maxFaces];

    styleOrder(style, order);

    f32 pen = 0.0f;
    size_t offset = 0;
    const TextBackend* runFace = nullptr;
    size_t runStart = 0;
    bool runHasEmoji = false;

    // Measurement has to agree with shaping or the wrap overflows the box: a
    // shaped sequence (a flag, a keycap, a family) is one advance, not the sum
    // of its code points. Emoji clusters are shaped for their width; the plain
    // spans around them stay on the backend's cheap lineAdvance.
    Glyph measureGlyphs[8];

    const auto measure = [&](const TextBackend& face, size_t start, size_t end, bool emoji) noexcept -> f32 {
        const stl::StringView part(text.data() + start, end - start);

        if (emoji) {
            const ShapedText shaped = face.shape(part, style, measureGlyphs, 8);

            if (!shaped.truncated && shaped.count > 0) {
                return shaped.width;
            }
        }

        return face.lineAdvance(part, style);
    };

    const auto flush = [&](size_t end) noexcept {
        if (runFace != nullptr && end > runStart && !runHasEmoji) {
            pen += runFace->lineAdvance(stl::StringView(text.data() + runStart, end - runStart), style);
            return;
        }

        if (runFace != nullptr && end > runStart) {
            // Mixed run: measure cluster by cluster so the shaped sequences keep
            // their composed width.
            size_t position = runStart;

            while (position < end) {
                const size_t clusterEnd = nextClusterBoundary(text, static_cast<u32>(position));
                const size_t bounded = clusterEnd < end ? clusterEnd : end;

                pen += measure(*runFace, position, bounded, prefersColorFace(text, position, bounded));
                position = bounded;
            }
        }
    };

    while (offset < length) {
        u32 codepoint = 0;

        if (utf8Decode(text, offset, codepoint) == 0) {
            break;
        }

        const size_t end = nextClusterBoundary(text, static_cast<u32>(offset));
        const TextBackend* face = nullptr;

        if (prefersColorFace(text, offset, end)) {
            for (size_t i = 0; i < count_; ++i) {
                if (faces_[i]->hasColor() && faces_[i]->covers(codepoint)) {
                    face = faces_[i];
                    break;
                }
            }
        }

        for (size_t i = 0; face == nullptr && i < count_; ++i) {
            if (faces_[order[i]]->covers(codepoint)) {
                face = faces_[order[i]];
                break;
            }
        }

        if (face == nullptr) {
            face = faces_[order[0]];
        }

        const bool emojiCluster = prefersColorFace(text, offset, end);

        if (runFace == nullptr) {
            runFace = face;
            runStart = offset;
            runHasEmoji = emojiCluster;
        } else if (face != runFace) {
            flush(offset);
            runFace = face;
            runStart = offset;
            runHasEmoji = emojiCluster;
        } else if (emojiCluster) {
            runHasEmoji = true;
        }

        offset = end;
    }

    flush(length);

    return pen;
}

cx::ShapedText cx::FontChain::shape(stl::StringView text, TextStyle style, Glyph* glyphs, size_t capacity) const noexcept {
    ShapedText shaped{glyphs, 0, 0.0f, 0.0f, 0.0f, 0, false, 0};

    lastFace_ = nullptr;
    groupCount_ = 0;

    if (count_ == 0) {
        return shaped;
    }

    size_t order[maxFaces];

    styleOrder(style, order);

    const TextMetrics base = faces_[order[0]]->metrics(style);

    shaped.ascent = base.ascent;
    shaped.descent = base.descent;

    const size_t length = text.length();

    if (length == 0) {
        return shaped;
    }

    // Pick the face per cluster: the first face whose cmap has the cluster's
    // base code point; marks inside the cluster keep that face.
    struct Run {
        size_t start;
        size_t end;
        const TextBackend* face;
    };

    Run runs[maxGroups];
    size_t runCount = 0;
    size_t offset = 0;

    while (offset < length) {
        u32 codepoint = 0;

        if (utf8Decode(text, offset, codepoint) == 0) {
            break;
        }

        const size_t end = nextClusterBoundary(text, static_cast<u32>(offset));

        const TextBackend* face = nullptr;

        if (prefersColorFace(text, offset, end)) {
            for (size_t i = 0; i < count_; ++i) {
                if (faces_[i]->hasColor() && faces_[i]->covers(codepoint)) {
                    face = faces_[i];
                    break;
                }
            }
        }

        for (size_t i = 0; face == nullptr && i < count_; ++i) {
            if (faces_[order[i]]->covers(codepoint)) {
                face = faces_[order[i]];
                break;
            }
        }

        // No face claims the code point: the style's primary face draws its
        // .notdef, exactly like a single-face backend would.
        if (face == nullptr) {
            face = faces_[order[0]];
        }

        if (runCount != 0 && runs[runCount - 1].face == face) {
            runs[runCount - 1].end = end;
        } else {
            if (runCount == maxGroups) {
                // Too fragmented to track: degrade to the style's primary face
                // rather than miscomposing. Such a run is pathological, not UI
                // text.
                lastFace_ = faces_[order[0]];

                return faces_[order[0]]->shape(text, style, glyphs, capacity);
            }

            Run& run = runs[runCount];

            run.start = offset;
            run.end = end;
            run.face = face;
            ++runCount;
        }

        offset = end;
    }

    // Pass-through when one face covers the whole run: the common case of a
    // chain whose extra faces only matter for a few code points. No copying, no
    // group dispatch, and the backend's own ShapedText (including colorGlyphs)
    // is returned unchanged.
    if (runCount <= 1) {
        const TextBackend* face = runCount == 0 ? faces_[order[0]] : runs[0].face;

        lastFace_ = face;

        return face->shape(text, style, glyphs, capacity);
    }

    f32 pen = 0.0f;
    size_t stored = 0;
    size_t total = 0;
    bool anyTruncated = false;
    size_t clusterTotal = 0;
    size_t colorGlyphs = 0;
    size_t usedGroups = 0;

    for (size_t i = 0; i < runCount; ++i) {
        const Run& run = runs[i];
        const stl::StringView part(text.data() + run.start, run.end - run.start);
        const size_t room = capacity > stored ? capacity - stored : 0;
        Glyph* write = glyphs != nullptr && room != 0 ? glyphs + stored : nullptr;
        const ShapedText shapedPart = run.face->shape(part, style, write, room);

        f32 minX = 0.0f;
        f32 maxX = 0.0f;
        const size_t produced = write != nullptr ? shapedPart.count : 0;

        for (size_t g = 0; g < produced; ++g) {
            Glyph& glyph = glyphs[stored + g];

            glyph.x += pen;
            glyph.byteOffset += static_cast<u32>(run.start);
            glyph.cluster = glyph.byteOffset;

            if (g == 0 || glyph.x < minX) {
                minX = glyph.x;
            }
            if (g == 0 || glyph.x + glyph.advance > maxX) {
                maxX = glyph.x + glyph.advance;
            }
        }

        if (produced != 0 && usedGroups < maxGroups) {
            Group& group = groups_[usedGroups];

            group.face = run.face;
            group.first = stored;
            group.count = produced;
            group.minX = minX;
            group.maxX = maxX;
            ++usedGroups;
        }

        if (run.face->hasColor()) {
            colorGlyphs += shapedPart.count;
        }

        pen += shapedPart.width;
        stored += produced;
        total += shapedPart.count;
        clusterTotal += shapedPart.clusters;
        anyTruncated = anyTruncated || shapedPart.truncated;
    }

    shaped.width = pen;
    shaped.count = stored;
    shaped.clusters = clusterTotal;
    // A part can clamp its own count, so `stored < total` alone misses a
    // truncation that happened inside one face: the run then draws a prefix at
    // the full width and the tail silently disappears.
    shaped.truncated = stored < total || anyTruncated;
    shaped.colorGlyphs = colorGlyphs;
    groupCount_ = usedGroups;

    return shaped;
}

bool cx::FontChain::rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
    if (mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.glyphs == nullptr || shaped.count == 0) {
        return false;
    }

    if (count_ == 0) {
        return false;
    }

    if (lastFace_ != nullptr) {
        return lastFace_->rasterize(shaped, origin, mask, width, height, stride);
    }

    if (groupCount_ == 0) {
        return false;
    }

    for (i32 y = 0; y < height; ++y) {
        u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

        for (i32 x = 0; x < width; ++x) {
            row[x] = 0;
        }
    }

    ChainScratch& scratch = chainScratch();

    for (size_t i = 0; i < groupCount_; ++i) {
        const Group& group = groups_[i];
        const i32 left = floorToI32(group.minX);

        const i32 right = ceilToI32(group.maxX);
        const i32 groupWidth = right - left;

        if (groupWidth <= 0) {
            continue;
        }

        const size_t bytes = static_cast<size_t>(groupWidth) * static_cast<size_t>(height);

        if (bytes > maxScratchBytes) {
            return false;
        }

        scratch.mask.grow(bytes);

        u8* target = static_cast<u8*>(scratch.mask.mutData());

        if (target == nullptr) {
            return false;
        }

        const ShapedText part{shaped.glyphs + group.first, group.count, group.maxX - group.minX, shaped.ascent, shaped.descent, group.count, false, 0};

        if (!group.face->rasterize(part, Point{static_cast<f32>(-left), 0.0f}, target, groupWidth, height, groupWidth)) {
            continue;
        }

        blitMax(mask, width, height, stride, target, groupWidth, height, left, 0);
    }

    return true;
}

bool cx::FontChain::rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
    if (mask == nullptr || width <= 0 || height <= 0 || stride < width * 3 || shaped.glyphs == nullptr || shaped.count == 0) {
        return false;
    }

    if (count_ == 0) {
        return false;
    }

    if (lastFace_ != nullptr) {
        return lastFace_->rasterizeSubpixel(shaped, origin, mask, width, height, stride);
    }

    if (groupCount_ == 0) {
        return false;
    }

    for (i32 y = 0; y < height; ++y) {
        u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

        for (i32 x = 0; x < width * 3; ++x) {
            row[x] = 0;
        }
    }

    ChainScratch& scratch = chainScratch();

    for (size_t i = 0; i < groupCount_; ++i) {
        const Group& group = groups_[i];
        const i32 left = floorToI32(group.minX);
        const i32 right = ceilToI32(group.maxX);
        const i32 groupWidth = right - left;

        if (groupWidth <= 0) {
            continue;
        }

        const size_t bytes = static_cast<size_t>(groupWidth) * static_cast<size_t>(height) * 3u;

        if (bytes > maxScratchBytes) {
            return false;
        }

        scratch.subpixel.grow(bytes);

        u8* target = static_cast<u8*>(scratch.subpixel.mutData());

        if (target == nullptr) {
            return false;
        }

        const ShapedText part{shaped.glyphs + group.first, group.count, group.maxX - group.minX, shaped.ascent, shaped.descent, group.count, false, 0};

        if (!group.face->rasterizeSubpixel(part, Point{static_cast<f32>(-left), 0.0f}, target, groupWidth, height, groupWidth * 3)) {
            return false;
        }

        blitMaxSubpixel(mask, width, height, stride, target, groupWidth, height, left, 0);
    }

    return true;
}

bool cx::FontChain::rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept {
    if (rgba == nullptr || width <= 0 || height <= 0 || stride < width * 4 || shaped.glyphs == nullptr || shaped.count == 0) {
        return false;
    }

    if (count_ == 0) {
        return false;
    }

    for (i32 y = 0; y < height; ++y) {
        u8* row = rgba + static_cast<size_t>(y) * static_cast<size_t>(stride);

        for (i32 x = 0; x < width * 4; ++x) {
            row[x] = 0;
        }
    }

    ChainScratch& scratch = chainScratch();

    const auto drawMono = [&](const ShapedText& part, const TextBackend& face, i32 left, i32 right) noexcept {
        const i32 groupWidth = right - left;

        if (groupWidth <= 0) {
            return;
        }

        const size_t bytes = static_cast<size_t>(groupWidth) * static_cast<size_t>(height);

        if (bytes > maxScratchBytes) {
            return;
        }

        scratch.mask.grow(bytes);
        scratch.rgba.grow(bytes * 4u);

        u8* cover = static_cast<u8*>(scratch.mask.mutData());
        u8* tinted = static_cast<u8*>(scratch.rgba.mutData());

        if (cover == nullptr || tinted == nullptr) {
            return;
        }

        if (!face.rasterize(part, Point{static_cast<f32>(-left), 0.0f}, cover, groupWidth, height, groupWidth)) {
            return;
        }

        tintMask(cover, groupWidth, height, textColor, tinted);
        blitOver(rgba, width, height, stride, tinted, groupWidth, height, left, 0);


    };

    if (lastFace_ != nullptr) {
        const TextBackend& face = *lastFace_;

        if (face.hasColor()) {
            return face.rasterizeColor(shaped, origin, textColor, rgba, width, height, stride);
        }

        drawMono(shaped, face, 0, width);

        return true;
    }

    for (size_t i = 0; i < groupCount_; ++i) {
        const Group& group = groups_[i];
        const i32 left = floorToI32(group.minX);

        const i32 right = ceilToI32(group.maxX);
        const i32 groupWidth = right - left;

        if (groupWidth <= 0) {
            continue;
        }

        const ShapedText part{shaped.glyphs + group.first, group.count, group.maxX - group.minX, shaped.ascent, shaped.descent, group.count, false, 0};

        if (!group.face->hasColor()) {
            drawMono(part, *group.face, left, right);
            continue;
        }

        const size_t bytes = static_cast<size_t>(groupWidth) * static_cast<size_t>(height) * 4u;

        if (bytes > maxScratchBytes) {
            return false;
        }

        scratch.rgba.grow(bytes);

        u8* target = static_cast<u8*>(scratch.rgba.mutData());

        if (target == nullptr) {
            return false;
        }

        if (!group.face->rasterizeColor(part, Point{static_cast<f32>(-left), 0.0f}, textColor, target, groupWidth, height, groupWidth * 4)) {
            // A color face that cannot render this run still owes the pixels:
            // fall back to its monochrome coverage tinted with the text color.
            drawMono(part, *group.face, left, right);
            continue;
        }

        blitOver(rgba, width, height, stride, target, groupWidth, height, left, 0);
    }

    return true;
}
