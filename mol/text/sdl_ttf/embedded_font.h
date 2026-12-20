#pragma once

#include <mol/text/text.h>

#include <std/sys/types.h>

namespace cx {
    // The committed DejaVuSans.ttf, byte for byte, embedded at build time.
    //
    // The array itself is generated into `.build/gen/DejaVuSans_ttf.cpp` by
    // `tools/embed_font.py` from `mol/text/sdl_ttf/DejaVuSans.ttf` and linked
    // into libmol; nothing generated is committed. The generator is a pure
    // function of the font bytes, so the source is reproducible, and these two
    // functions are the only symbols it exports.
    //
    // `embeddedDejaVuSansHash` is FNV-1a over the same bytes — the identity the
    // SDL_ttf backend uses for its glyph atlas, so the hash and the blob cannot
    // disagree.
    FontBlob embeddedDejaVuSans() noexcept;

    u32 embeddedDejaVuSansHash() noexcept;
}
