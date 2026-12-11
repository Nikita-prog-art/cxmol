#include <mol/text/text.h>

#if defined(_WIN32)
#include <mol/text/dwrite/dwrite.h>
#else
#include <mol/text/sdl_ttf/ttf.h>
#endif

#include <std/mem/obj_pool.h>

namespace cx {
    TextBackend *createTextBackend(stl::ObjPool *pool, stl::StringView fontPath) {
#if defined(_WIN32)
        return pool->make<DirectWriteTextBackend>(pool, fontPath);
#else
        // The SDL_ttf backend resolves a fontconfig family name at run time, which
        // is what the system faces are on this platform.
        return pool->make<SdlTtfBackend>(pool, fontPath);
#endif
    }
}
