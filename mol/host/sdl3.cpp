#include <mol/host/sdl3.h>

#include <mol/time/clock.h>
#include <std/lib/buffer.h>
#include <std/sys/plat.h>

#include <cstring>

#if __has_include(<SDL3/SDL.h>)
    #include <SDL3/SDL.h>
    #include <mol/host/sdl3_gl.h>
    #define CX_HOST_HAS_SDL3 1
#else
    #define CX_HOST_HAS_SDL3 0
#endif

namespace cx {
    namespace {
        // Degraded wait: there is no event source, so honour the deadline with a
        // real sleep and never block forever. Sleeps in millisecond-granularity
        // chunks until the deadline; always returns false.
        bool stubWait(u64 deadlineUs) noexcept {
            if (deadlineUs == cx::noWaitUs || deadlineUs == cx::foreverUs) {
                return false;
            }

            u64 now = cx::nowUs();

            while (now < deadlineUs) {
                u64 left = deadlineUs - now;
                auto ms = (int)((left + 999) / 1000);

                if (ms < 1) {
                    ms = 1;
                }

                if (stl::stdPoll(nullptr, 0, ms) < 0) {
                    break;
                }

                now = cx::nowUs();
            }

            return false;
        }
    }

    struct SDL3Host::Impl {
        Size size{};
        f32 dpi = 1.0f;
#if CX_HOST_HAS_SDL3
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        SDL_Texture* texture = nullptr;
        i32 textureWidth = 0;
        i32 textureHeight = 0;
        bool initialized = false;
        bool hasPending = false;
        Event pending{};
        // Owns the bytes Event::text points at: SDL's event storage is only
        // valid during mapping, while the app consumes the event later.
        u8 textBuffer[128] = {};
        bool compositionActive = false;
        Sdl3GlSurface* glSurface = nullptr;
        // Copied once: SDL_GetCurrentVideoDriver returns static storage, but a
        // StringView over a char buffer keeps the host's answer valid without
        // an API lifetime question.
        char driver[32] = {};
#endif
    };

#if CX_HOST_HAS_SDL3
    namespace {
        // Mapping state for IME events: the bytes Event::text points at must
        // outlive the SDL event struct, and start/update alternation is a host
        // level fact, not a per-event one.
        u8 gCompositionText[128] = {};
        bool gCompositionActive = false;

        Mods modsFromSDL(SDL_Keymod mods) noexcept {
            Mods res = Mods::None;

            if (mods & (SDL_KMOD_LSHIFT | SDL_KMOD_RSHIFT)) {
                res = res | Mods::Shift;
            }
            if (mods & (SDL_KMOD_LCTRL | SDL_KMOD_RCTRL)) {
                res = res | Mods::Ctrl;
            }
            if (mods & (SDL_KMOD_LALT | SDL_KMOD_RALT)) {
                res = res | Mods::Alt;
            }
            if (mods & (SDL_KMOD_LGUI | SDL_KMOD_RGUI)) {
                res = res | Mods::Super;
            }

            return res;
        }

        Key keyFromSDL(SDL_Keycode key) noexcept {
            // SDLK_a..SDLK_z and SDLK_0..SDLK_9 are the lowercase ASCII keycodes
            // in SDL3 (SDLK_a is an old alias for SDLK_A with the same value),
            // so map them by offset instead of fighting the rename macros.
            if (key >= 'a' && key <= 'z') {
                return static_cast<Key>(static_cast<u16>(Key::A) + (key - 'a'));
            }
            if (key >= '0' && key <= '9') {
                return static_cast<Key>(static_cast<u16>(Key::Digit0) + (key - '0'));
            }
            if (key >= SDLK_F1 && key <= SDLK_F12) {
                return static_cast<Key>(static_cast<u16>(Key::F1) + (key - SDLK_F1));
            }

            switch (key) {
                case SDLK_ESCAPE:
                    return Key::Escape;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                    return Key::Enter;
                case SDLK_TAB:
                    return Key::Tab;
                case SDLK_BACKSPACE:
                    return Key::Backspace;
                case SDLK_SPACE:
                    return Key::Space;
                case SDLK_DELETE:
                    return Key::Delete;
                case SDLK_INSERT:
                    return Key::Insert;
                case SDLK_LEFT:
                    return Key::Left;
                case SDLK_RIGHT:
                    return Key::Right;
                case SDLK_UP:
                    return Key::Up;
                case SDLK_DOWN:
                    return Key::Down;
                case SDLK_HOME:
                    return Key::Home;
                case SDLK_END:
                    return Key::End;
                case SDLK_PAGEUP:
                    return Key::PageUp;
                case SDLK_PAGEDOWN:
                    return Key::PageDown;
                case SDLK_LSHIFT:
                    return Key::ShiftLeft;
                case SDLK_RSHIFT:
                    return Key::ShiftRight;
                case SDLK_LCTRL:
                    return Key::CtrlLeft;
                case SDLK_RCTRL:
                    return Key::CtrlRight;
                case SDLK_LALT:
                    return Key::AltLeft;
                case SDLK_RALT:
                    return Key::AltRight;
                default:
                    return Key::Unknown;
            }
        }

        MouseButton buttonFromSDL(u8 button) noexcept {
            switch (button) {
                case SDL_BUTTON_LEFT:
                    return MouseButton::Left;
                case SDL_BUTTON_MIDDLE:
                    return MouseButton::Middle;
                case SDL_BUTTON_RIGHT:
                    return MouseButton::Right;
                case SDL_BUTTON_X1:
                    return MouseButton::X1;
                case SDL_BUTTON_X2:
                    return MouseButton::X2;
                default:
                    return MouseButton::None;
            }
        }

        // Translates one SDL event. Returns false for events the host consumes
        // silently (window scale changes update the cached DPI, everything else
        // is ignored).
        bool translateEvent(SDL_Event const& src, Event& dst, Size& size, f32& dpi) {
            switch (src.type) {
                case SDL_EVENT_MOUSE_MOTION:
                    dst = Event{};
                    dst.type = EventType::MouseMove;
                    dst.pos = Point{src.motion.x, src.motion.y};
                    dst.mods = modsFromSDL(SDL_GetModState());
                    return true;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    dst = Event{};
                    dst.type = src.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? EventType::MouseDown : EventType::MouseUp;
                    dst.pos = Point{src.button.x, src.button.y};
                    dst.button = buttonFromSDL(src.button.button);
                    dst.mods = modsFromSDL(SDL_GetModState());
                    return true;
                case SDL_EVENT_MOUSE_WHEEL:
                    dst = Event{};
                    dst.type = EventType::Wheel;
                    dst.pos = Point{src.wheel.mouse_x, src.wheel.mouse_y};
                    dst.wheel = Point{src.wheel.x, src.wheel.y};
                    dst.mods = modsFromSDL(SDL_GetModState());
                    return true;
                case SDL_EVENT_KEY_DOWN:
                case SDL_EVENT_KEY_UP:
                    dst = Event{};
                    dst.type = src.type == SDL_EVENT_KEY_DOWN ? EventType::KeyDown : EventType::KeyUp;
                    dst.key = keyFromSDL(src.key.key);
                    dst.mods = modsFromSDL(src.key.mod);
                    return true;
                case SDL_EVENT_WINDOW_RESIZED:
                    size = Size{(f32)src.window.data1, (f32)src.window.data2};
                    dst = Event{};
                    dst.type = EventType::Resize;
                    dst.size = size;
                    return true;
                case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                    dpi = SDL_GetWindowDisplayScale(SDL_GetWindowFromID(src.window.windowID));
                    return false;
                case SDL_EVENT_TEXT_EDITING: {
                    // IME preview: start/update composition on the focused field.
                    const char* utf8 = src.edit.text != nullptr ? src.edit.text : "";
                    size_t length = 0;

                    while (utf8[length] != '\0' && length + 1u < sizeof(gCompositionText)) {
                        gCompositionText[length] = static_cast<u8>(utf8[length]);
                        ++length;
                    }
                    gCompositionText[length] = 0;

                    dst = Event{};
                    dst.type = gCompositionActive ? EventType::CompositionUpdate : EventType::CompositionStart;
                    dst.text = stl::StringView(gCompositionText, length);
                    gCompositionActive = true;
                    return true;
                }
                case SDL_EVENT_TEXT_INPUT: {
                    const char* utf8 = src.text.text != nullptr ? src.text.text : "";
                    size_t length = 0;

                    while (utf8[length] != '\0' && length + 1u < sizeof(gCompositionText)) {
                        gCompositionText[length] = static_cast<u8>(utf8[length]);
                        ++length;
                    }
                    gCompositionText[length] = 0;

                    dst = Event{};
                    dst.type = EventType::CompositionCommit;
                    dst.text = stl::StringView(gCompositionText, length);
                    gCompositionActive = false;
                    return true;
                }
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    dst = Event{};
                    dst.type = EventType::Quit;
                    return true;
                default:
                    return false;
            }
        }
    }
#endif

    SDL3Host::SDL3Host(HostConfig const& config) {
        impl_ = new Impl;
        impl_->size = config.size;
        impl_->dpi = config.dpiScale > 0.0f ? config.dpiScale : 1.0f;

#if CX_HOST_HAS_SDL3
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            return;
        }

        impl_->initialized = true;

        {
            char const* driver = SDL_GetCurrentVideoDriver();

            if (driver != nullptr) {
                size_t length = 0;

                while (driver[length] != '\0' && length + 1u < sizeof(impl_->driver)) {
                    impl_->driver[length] = driver[length];
                    ++length;
                }
                impl_->driver[length] = '\0';
            }
        }

        auto width = (int)(config.size.w > 0.0f ? config.size.w : 1024.0f);
        auto height = (int)(config.size.h > 0.0f ? config.size.h : 768.0f);

        stl::Buffer title(config.title);
        // A real Wayland/X11 display refuses SDL_GL_CreateContext on a window
        // that was not created for OpenGL; the offscreen driver happens to
        // accept it, which is how the headless GL gates masked this. The flag
        // is a construction-time property of the SDL window, so HostConfig
        // carries it.
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;

        if (config.gl) {
            flags |= SDL_WINDOW_OPENGL;
        }

        impl_->window = SDL_CreateWindow(title.cStr(), width, height, flags);

        if (!impl_->window) {
            return;
        }

        impl_->renderer = SDL_CreateRenderer(impl_->window, nullptr);

        if (!impl_->renderer) {
            SDL_DestroyWindow(impl_->window);
            impl_->window = nullptr;
            return;
        }

        int windowWidth = 0;
        int windowHeight = 0;

        SDL_GetWindowSize(impl_->window, &windowWidth, &windowHeight);
        impl_->size = Size{(f32)windowWidth, (f32)windowHeight};

        auto scale = SDL_GetWindowDisplayScale(impl_->window);

        if (scale > 0.0f) {
            impl_->dpi = scale;
        }
#endif
    }

    SDL3Host::~SDL3Host() {
        if (!impl_) {
            return;
        }

#if CX_HOST_HAS_SDL3
        delete impl_->glSurface;
        impl_->glSurface = nullptr;
        if (impl_->texture) {
            SDL_DestroyTexture(impl_->texture);
        }
        if (impl_->renderer) {
            SDL_DestroyRenderer(impl_->renderer);
        }
        if (impl_->window) {
            SDL_DestroyWindow(impl_->window);
        }
        if (impl_->initialized) {
            SDL_Quit();
        }
#endif

        delete impl_;
        impl_ = nullptr;
    }

    bool SDL3Host::available() const noexcept {
#if CX_HOST_HAS_SDL3
        return impl_ && impl_->window;
#else
        return false;
#endif
    }

    bool SDL3Host::enableGl() noexcept {
#if CX_HOST_HAS_SDL3
        if (!available()) {
            return false;
        }
        if (impl_->glSurface != nullptr) {
            return true;
        }

        int width = 0;
        int height = 0;
        SDL_GetWindowSize(impl_->window, &width, &height);
        auto* surface = new Sdl3GlSurface();
        if (!surface->initFromWindow(impl_->window, width, height)) {
            delete surface;

            return false;
        }
        impl_->glSurface = surface;

        return true;
#else
        return false;
#endif
    }

    gl::GlSurface* SDL3Host::glSurface() noexcept {
#if CX_HOST_HAS_SDL3
        return impl_ != nullptr ? impl_->glSurface : nullptr;
#else
        return nullptr;
#endif
    }

    bool SDL3Host::glReady() const noexcept {
#if CX_HOST_HAS_SDL3
        return impl_ != nullptr && impl_->glSurface != nullptr;
#else
        return false;
#endif
    }

    void SDL3Host::show() noexcept {
#if CX_HOST_HAS_SDL3
        if (impl_ && impl_->window) {
            SDL_ShowWindow(impl_->window);
        }
#endif
    }

    Size SDL3Host::pixelSize() const noexcept {
#if CX_HOST_HAS_SDL3
        if (!impl_ || !impl_->window) {
            return Size{};
        }

        int width = 0;
        int height = 0;

        SDL_GetWindowSizeInPixels(impl_->window, &width, &height);

        return Size{(f32)width, (f32)height};
#else
        return Size{};
#endif
    }

    stl::StringView SDL3Host::videoDriver() const noexcept {
#if CX_HOST_HAS_SDL3
        if (!impl_ || !impl_->window) {
            return stl::StringView{};
        }

        return stl::StringView(reinterpret_cast<u8 const*>(impl_->driver), std::strlen(impl_->driver));
#else
        return stl::StringView{};
#endif
    }

    u64 SDL3Host::glSwapCount() const noexcept {
#if CX_HOST_HAS_SDL3
        return impl_ != nullptr && impl_->glSurface != nullptr ? impl_->glSurface->swapCount() : 0ull;
#else
        return 0ull;
#endif
    }

    bool SDL3Host::readGlPixels(stl::Buffer& rgba) noexcept {
#if CX_HOST_HAS_SDL3
        if (!impl_ || impl_->glSurface == nullptr) {
            return false;
        }

        const Size pixels = pixelSize();
        const i32 width = pixels.w > 0.0f ? static_cast<i32>(pixels.w + 0.5f) : 0;
        const i32 height = pixels.h > 0.0f ? static_cast<i32>(pixels.h + 0.5f) : 0;

        if (width <= 0 || height <= 0) {
            return false;
        }

        const size_t stride = static_cast<size_t>(width) * 4u;
        const size_t bytes = stride * static_cast<size_t>(height);

        rgba.zero(bytes);
        u8* data = static_cast<u8*>(rgba.mutData());

        if (!impl_->glSurface->readPixels(data, width, height)) {
            return false;
        }

        // glReadPixels is bottom-up; Canvas and the BMP writer are top-down.
        for (i32 y = 0; y < height / 2; ++y) {
            u8* top = data + static_cast<size_t>(y) * stride;
            u8* bottom = data + static_cast<size_t>(height - 1 - y) * stride;

            for (size_t i = 0; i < stride; ++i) {
                const u8 tmp = top[i];

                top[i] = bottom[i];
                bottom[i] = tmp;
            }
        }

        return true;
#else
        (void)rgba;

        return false;
#endif
    }

    Size SDL3Host::size() const noexcept {
        return impl_ ? impl_->size : Size{};
    }

    f32 SDL3Host::dpiScale() const noexcept {
        return impl_ ? impl_->dpi : 1.0f;
    }

    bool SDL3Host::poll(Event& event) {
#if CX_HOST_HAS_SDL3
        if (!impl_ || !impl_->window) {
            return false;
        }

        if (impl_->hasPending) {
            event = impl_->pending;
            impl_->hasPending = false;
            return true;
        }

        SDL_Event src;

        while (SDL_PollEvent(&src)) {
            Event translated;

            if (translateEvent(src, translated, impl_->size, impl_->dpi)) {
                event = translated;
                return true;
            }
        }
#endif

        (void)event;

        return false;
    }

    bool SDL3Host::wait(u64 deadlineUs) {
#if CX_HOST_HAS_SDL3
        if (!impl_ || !impl_->window) {
            return stubWait(deadlineUs);
        }

        if (impl_->hasPending) {
            return true;
        }

        // Readiness, not delivery: wait never consumes the event, poll does.
        // SDL_PeepEvents with SDL_PEEKEVENT copies without removing; a one
        // element buffer is the only portable way to ask "is anything queued".
        SDL_PumpEvents();

        SDL_Event peeked;

        if (SDL_PeepEvents(&peeked, 1, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0) {
            return true;
        }

        if (deadlineUs == cx::noWaitUs) {
            return false;
        }

        if (deadlineUs == cx::foreverUs) {
            for (;;) {
                SDL_Event src;

                if (!SDL_WaitEvent(&src)) {
                    return false;
                }

                Event translated;

                if (translateEvent(src, translated, impl_->size, impl_->dpi)) {
                    impl_->pending = translated;
                    impl_->hasPending = true;
                    return true;
                }
            }
        }

        for (;;) {
            u64 now = cx::nowUs();

            if (now >= deadlineUs) {
                return false;
            }

            u64 left = deadlineUs - now;

            // SDL takes a signed millisecond timeout; clamp the 24-day overflow.
            auto ms = left / 1000u > 0x7fffffffu ? 0x7fffffff : (int)((left + 999) / 1000);

            if (ms < 1) {
                ms = 1;
            }

            SDL_Event src;

            if (!SDL_WaitEventTimeout(&src, ms)) {
                return false;
            }

            Event translated;

            if (translateEvent(src, translated, impl_->size, impl_->dpi)) {
                impl_->pending = translated;
                impl_->hasPending = true;
                return true;
            }
        }
#else
        return stubWait(deadlineUs);
#endif
    }

    void SDL3Host::present(Canvas const& canvas) {
#if CX_HOST_HAS_SDL3
        if (!impl_ || !impl_->window || !impl_->renderer || canvas.empty()) {
            return;
        }

        if (!impl_->texture || impl_->textureWidth != canvas.width || impl_->textureHeight != canvas.height) {
            if (impl_->texture) {
                SDL_DestroyTexture(impl_->texture);
                impl_->texture = nullptr;
            }

            impl_->texture = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, canvas.width, canvas.height);
            impl_->textureWidth = canvas.width;
            impl_->textureHeight = canvas.height;

            if (impl_->texture) {
                // The canvas is already composited RGBA8; do not blend it again
                // against the clear colour.
                SDL_SetTextureBlendMode(impl_->texture, SDL_BLENDMODE_NONE);
            }
        }

        if (!impl_->texture) {
            return;
        }

        SDL_UpdateTexture(impl_->texture, nullptr, canvas.pixels, canvas.stride);
        SDL_SetRenderDrawColor(impl_->renderer, 0, 0, 0, 255);
        SDL_RenderClear(impl_->renderer);
        SDL_RenderTexture(impl_->renderer, impl_->texture, nullptr, nullptr);
        SDL_RenderPresent(impl_->renderer);
#else
        (void)canvas;
#endif
    }

    void SDL3Host::present(Canvas const& canvas, Damage const& damage) {
        // No partial blit path in this backend: a damage-limited present falls
        // back to presenting the whole texture.
        (void)damage;
        present(canvas);
    }
}
