#include <mol/host/gtk4.h>

#include <std/alg/destruct.h>
#include <new>

#include <mol/host/embed.h>

#include <std/lib/buffer.h>

#if CX_HOST_HAS_GTK4

    #include <gtk/gtk.h>

    #include <cstring>

// The constants copied into mol/host/gtk4.h are the installed GDK's values:
// this is the compile-time bridge that keeps the pure mapping honest.
static_assert(cx::gtk4::keySpace == GDK_KEY_space);
static_assert(cx::gtk4::keyEscape == GDK_KEY_Escape);
static_assert(cx::gtk4::keyTab == GDK_KEY_Tab);
static_assert(cx::gtk4::keyBackspace == GDK_KEY_BackSpace);
static_assert(cx::gtk4::keyReturn == GDK_KEY_Return);
static_assert(cx::gtk4::keyKpEnter == GDK_KEY_KP_Enter);
static_assert(cx::gtk4::keyInsert == GDK_KEY_Insert);
static_assert(cx::gtk4::keyDelete == GDK_KEY_Delete);
static_assert(cx::gtk4::keyHome == GDK_KEY_Home);
static_assert(cx::gtk4::keyEnd == GDK_KEY_End);
static_assert(cx::gtk4::keyLeft == GDK_KEY_Left);
static_assert(cx::gtk4::keyUp == GDK_KEY_Up);
static_assert(cx::gtk4::keyRight == GDK_KEY_Right);
static_assert(cx::gtk4::keyDown == GDK_KEY_Down);
static_assert(cx::gtk4::keyPageUp == GDK_KEY_Page_Up);
static_assert(cx::gtk4::keyPageDown == GDK_KEY_Page_Down);
static_assert(cx::gtk4::keyF1 == GDK_KEY_F1);
static_assert(cx::gtk4::keyF12 == GDK_KEY_F12);
static_assert(cx::gtk4::keyShiftLeft == GDK_KEY_Shift_L);
static_assert(cx::gtk4::keyShiftRight == GDK_KEY_Shift_R);
static_assert(cx::gtk4::keyControlLeft == GDK_KEY_Control_L);
static_assert(cx::gtk4::keyControlRight == GDK_KEY_Control_R);
static_assert(cx::gtk4::keyAltLeft == GDK_KEY_Alt_L);
static_assert(cx::gtk4::keyAltRight == GDK_KEY_Alt_R);
static_assert(cx::gtk4::keySuperLeft == GDK_KEY_Super_L);
static_assert(cx::gtk4::keySuperRight == GDK_KEY_Super_R);
static_assert(cx::gtk4::keyMetaLeft == GDK_KEY_Meta_L);
static_assert(cx::gtk4::keyMetaRight == GDK_KEY_Meta_R);
static_assert(cx::gtk4::shiftMask == GDK_SHIFT_MASK);
static_assert(cx::gtk4::controlMask == GDK_CONTROL_MASK);
static_assert(cx::gtk4::altMask == GDK_ALT_MASK);
static_assert(cx::gtk4::superMask == GDK_SUPER_MASK);
static_assert(cx::gtk4::metaMask == GDK_META_MASK);

namespace cx {
    struct Gtk4SurfaceImpl {
        Gtk4Surface* owner = nullptr;
        GtkWidget* area = nullptr;
        GtkIMContext* im = nullptr;
        Size size{640.0f, 480.0f};
        f32 dpi = 1.0f;
        stl::Buffer rgba;
        stl::Buffer bgra;
        Canvas canvas{0, 0, 0, nullptr};
        cairo_surface_t* cairoSurface = nullptr;
        EmbedHost* host = nullptr;
        bool focused = false;
        u64 paints = 0;
        u64 queues = 0;
        u8 keyText[128] = {};

        // Applies a logical size: reallocates the RGBA canvas and the cairo
        // surface behind it, and tells the attached host. Idempotent.
        void applySize(i32 width, i32 height);

        // Converts the given canvas-pixel rectangles from cx's RGBA8 to cairo's
        // premultiplied native-endian ARGB32 (B,G,R,A bytes on little-endian).
        void convert(Rect const* rects, u32 count) noexcept;

        // One redraw request, the only place the surface queues drawing.
        void queueDraw();
    };

    namespace {
        // Encodes a code point as UTF-8 without allocating. Returns the number of
        // bytes written, 0 when the buffer is too small.
        size_t encodeUtf8(u32 codePoint, u8* out, size_t capacity) noexcept {
            if (codePoint < 0x80u) {
                if (capacity < 1u) {
                    return 0;
                }

                out[0] = static_cast<u8>(codePoint);

                return 1;
            }
            if (codePoint < 0x800u) {
                if (capacity < 2u) {
                    return 0;
                }

                out[0] = static_cast<u8>(0xc0u | (codePoint >> 6));
                out[1] = static_cast<u8>(0x80u | (codePoint & 0x3fu));

                return 2;
            }
            if (codePoint < 0x10000u) {
                if (capacity < 3u) {
                    return 0;
                }

                out[0] = static_cast<u8>(0xe0u | (codePoint >> 12));
                out[1] = static_cast<u8>(0x80u | ((codePoint >> 6) & 0x3fu));
                out[2] = static_cast<u8>(0x80u | (codePoint & 0x3fu));

                return 3;
            }
            if (capacity < 4u) {
                return 0;
            }

            out[0] = static_cast<u8>(0xf0u | (codePoint >> 18));
            out[1] = static_cast<u8>(0x80u | ((codePoint >> 12) & 0x3fu));
            out[2] = static_cast<u8>(0x80u | ((codePoint >> 6) & 0x3fu));
            out[3] = static_cast<u8>(0x80u | (codePoint & 0x3fu));

            return 4;
        }

        u32 controllerState(GtkEventController* controller) noexcept {
            return static_cast<u32>(gtk_event_controller_get_current_event_state(controller));
        }

        Point eventPosition(GtkEventController* controller) noexcept {
            GdkEvent* event = gtk_event_controller_get_current_event(controller);
            double x = 0.0;
            double y = 0.0;

            if (event != nullptr && gdk_event_get_position(event, &x, &y)) {
                return Point{static_cast<f32>(x), static_cast<f32>(y)};
            }

            return Point{0.0f, 0.0f};
        }

        void drawFunc(GtkDrawingArea* area, cairo_t* cr, int width, int height, gpointer data) {
            (void)area;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl != nullptr && impl->owner != nullptr) {
                impl->owner->paintToCairo(cr, static_cast<i32>(width), static_cast<i32>(height));
            }
        }

        void onMotion(GtkEventControllerMotion* controller, double x, double y, gpointer data) {
            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl != nullptr && impl->owner != nullptr) {
                impl->owner->dispatchPointerMotion(Point{static_cast<f32>(x), static_cast<f32>(y)}, controllerState(GTK_EVENT_CONTROLLER(controller)));
            }
        }

        gboolean onKeyPressed(GtkEventControllerKey* controller, guint keyval, guint keycode, GdkModifierType state, gpointer data) {
            (void)controller;
            (void)keycode;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr) {
                return FALSE;
            }

            impl->owner->dispatchKey(true, static_cast<u32>(keyval), static_cast<u32>(state));

            return gtk4::keyFromKeyval(static_cast<u32>(keyval)) != Key::Unknown ? TRUE : FALSE;
        }

        gboolean onKeyReleased(GtkEventControllerKey* controller, guint keyval, guint keycode, GdkModifierType state, gpointer data) {
            (void)controller;
            (void)keycode;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr) {
                return FALSE;
            }

            impl->owner->dispatchKey(false, static_cast<u32>(keyval), static_cast<u32>(state));

            return gtk4::keyFromKeyval(static_cast<u32>(keyval)) != Key::Unknown ? TRUE : FALSE;
        }

        gboolean onLegacyEvent(GtkEventControllerLegacy* controller, GdkEvent* event, gpointer data) {
            (void)controller;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr || event == nullptr) {
                return FALSE;
            }

            const GdkEventType type = gdk_event_get_event_type(event);

            if (type != GDK_BUTTON_PRESS && type != GDK_BUTTON_RELEASE) {
                return FALSE;
            }

            double x = 0.0;
            double y = 0.0;

            gdk_event_get_position(event, &x, &y);
            impl->owner->dispatchButton(static_cast<u32>(gdk_button_event_get_button(event)), type == GDK_BUTTON_PRESS, Point{static_cast<f32>(x), static_cast<f32>(y)}, static_cast<u32>(gdk_event_get_modifier_state(event)));

            return TRUE;
        }

        gboolean onScroll(GtkEventControllerScroll* controller, double dx, double dy, gpointer data) {
            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr) {
                return FALSE;
            }

            impl->owner->dispatchScroll(Point{static_cast<f32>(dx), static_cast<f32>(dy)}, eventPosition(GTK_EVENT_CONTROLLER(controller)), controllerState(GTK_EVENT_CONTROLLER(controller)));

            return TRUE;
        }

        void onFocusEnter(GtkEventControllerFocus* controller, gpointer data) {
            (void)controller;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl != nullptr && impl->owner != nullptr) {
                // The IM context follows keyboard focus: GTK delivers preedit and
                // commit only while it thinks the input item is focused.
                if (impl->im != nullptr) {
                    gtk_im_context_focus_in(impl->im);
                }

                impl->owner->dispatchFocus(true);
            }
        }

        void onFocusLeave(GtkEventControllerFocus* controller, gpointer data) {
            (void)controller;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl != nullptr && impl->owner != nullptr) {
                if (impl->im != nullptr) {
                    gtk_im_context_focus_out(impl->im);
                }

                impl->owner->dispatchFocus(false);
            }
        }

        // "preedit-changed": the preview bytes (UTF-8) are exactly what
        // GtkIMContext reports; attributes are dropped (cx::Event is plain text).
        // GTK reports the preedit cursor "in characters", so it is converted to
        // the UTF-8 byte offset cx::Event carries before it leaves the handler.
        void onImePreeditChanged(GtkIMContext* context, gpointer data) {
            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr) {
                return;
            }

            gchar* text = nullptr;
            PangoAttrList* attributes = nullptr;
            gint cursor = 0;

            gtk_im_context_get_preedit_string(context, &text, &attributes, &cursor);

            if (attributes != nullptr) {
                pango_attr_list_unref(attributes);
            }

            if (text != nullptr) {
                const stl::StringView utf8(reinterpret_cast<u8 const*>(text), std::strlen(text));
                const u32 caret = gtk4::utf8OffsetFromChars(utf8, static_cast<u32>(cursor < 0 ? 0 : cursor));

                impl->owner->dispatchImePreedit(utf8, caret);
                g_free(text);
            } else {
                impl->owner->dispatchImePreedit(stl::StringView{});
            }
        }

        // "commit": the bytes the IME folded into the text. One
        // CompositionCommit, which String applies in one frame.
        void onImeCommit(GtkIMContext* context, gchar* text, gpointer data) {
            (void)context;

            auto* impl = static_cast<Gtk4SurfaceImpl*>(data);

            if (impl == nullptr || impl->owner == nullptr) {
                return;
            }

            impl->owner->dispatchImeCommit(text != nullptr ? stl::StringView(reinterpret_cast<u8 const*>(text), std::strlen(text)) : stl::StringView{});
        }
    }

    void Gtk4SurfaceImpl::applySize(i32 width, i32 height) {
        const f32 scale = dpi > 0.0f ? dpi : 1.0f;

        size = Size{static_cast<f32>(width > 0 ? width : 0), static_cast<f32>(height > 0 ? height : 0)};

        const Size physical = gtk4::canvasSize(size, scale);
        const i32 pixelWidth = static_cast<i32>(physical.w);
        const i32 pixelHeight = static_cast<i32>(physical.h);

        if (cairoSurface != nullptr) {
            cairo_surface_destroy(cairoSurface);
            cairoSurface = nullptr;
        }

        if (pixelWidth <= 0 || pixelHeight <= 0) {
            rgba.reset();
            bgra.reset();
            canvas = Canvas{0, 0, 0, nullptr};
        } else {
            const size_t bytes = static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight) * 4u;

            rgba.grow(bytes);
            std::memset(rgba.mutData(), 0, bytes);
            bgra.grow(bytes);
            std::memset(bgra.mutData(), 0, bytes);
            canvas = Canvas{pixelWidth, pixelHeight, pixelWidth * 4, static_cast<u8*>(rgba.mutData())};
            cairoSurface = cairo_image_surface_create_for_data(static_cast<unsigned char*>(bgra.mutData()), CAIRO_FORMAT_ARGB32, pixelWidth, pixelHeight, pixelWidth * 4);

            if (cairoSurface != nullptr) {
                // The canvas holds physical pixels; cairo draws in logical units.
                cairo_surface_set_device_scale(cairoSurface, static_cast<double>(scale), static_cast<double>(scale));
            }
        }

        if (area != nullptr) {
            gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), width > 0 ? width : 0);
            gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), height > 0 ? height : 0);
        }

        if (host != nullptr) {
            host->setCanvas(canvas);
            host->setSize(size);
            host->setDpiScale(scale);
        }
    }

    void Gtk4SurfaceImpl::convert(Rect const* rects, u32 count) noexcept {
        // stl::Buffer keeps capacity, not length, for raw pixel storage: grow()
        // preserves the used byte count, so the guard uses capacity().
        if (canvas.empty() || bgra.capacity() < static_cast<size_t>(canvas.width) * static_cast<size_t>(canvas.height) * 4u) {
            return;
        }

        for (u32 i = 0; i < count; ++i) {
            const Rect& rect = rects[i];
            i32 x0 = static_cast<i32>(rect.x);
            i32 y0 = static_cast<i32>(rect.y);
            i32 x1 = static_cast<i32>(rect.right());
            i32 y1 = static_cast<i32>(rect.bottom());

            if (x0 < 0) {
                x0 = 0;
            }
            if (y0 < 0) {
                y0 = 0;
            }
            if (x1 > canvas.width) {
                x1 = canvas.width;
            }
            if (y1 > canvas.height) {
                y1 = canvas.height;
            }

            for (i32 y = y0; y < y1; ++y) {
                const u8* source = canvas.row(y);
                u8* target = static_cast<u8*>(bgra.mutData()) + static_cast<size_t>(y) * static_cast<size_t>(canvas.width) * 4u;

                for (i32 x = x0; x < x1; ++x) {
                    const u32 alpha = source[static_cast<size_t>(x) * 4u + 3u];
                    const u8* pixel = source + static_cast<size_t>(x) * 4u;
                    u8* out = target + static_cast<size_t>(x) * 4u;

                    // Cairo's ARGB32 is premultiplied; the canvas is not.
                    out[0] = static_cast<u8>((static_cast<u32>(pixel[2]) * alpha + 127u) / 255u);
                    out[1] = static_cast<u8>((static_cast<u32>(pixel[1]) * alpha + 127u) / 255u);
                    out[2] = static_cast<u8>((static_cast<u32>(pixel[0]) * alpha + 127u) / 255u);
                    out[3] = static_cast<u8>(alpha);
                }
            }
        }
    }

    void Gtk4SurfaceImpl::queueDraw() {
        if (area != nullptr) {
            ++queues;
            gtk_widget_queue_draw(area);
        }
    }

    Gtk4Surface::Gtk4Surface()
        : Gtk4Surface(OwnPool{}) {
    }

    Gtk4Surface::Gtk4Surface(OwnPool)
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    Gtk4Surface::Gtk4Surface(stl::ObjPool* pool)
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    void Gtk4Surface::init() {
        impl_ = new (pool_->allocate(sizeof(Gtk4SurfaceImpl))) Gtk4SurfaceImpl();
        impl_->owner = this;

        // GTK has no offscreen backend: when the process is not already
        // initialized and no display is reachable, stay inert.
        if (!gtk_is_initialized() && !gtk_init_check()) {
            return;
        }

        impl_->area = gtk_drawing_area_new();
        g_object_ref_sink(impl_->area);
        gtk_widget_set_focusable(impl_->area, TRUE);
        gtk_widget_set_size_request(impl_->area, static_cast<int>(impl_->size.w), static_cast<int>(impl_->size.h));
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(impl_->area), &drawFunc, impl_, nullptr);

        GtkEventController* motion = gtk_event_controller_motion_new();
        g_signal_connect(motion, "motion", G_CALLBACK(onMotion), impl_);
        gtk_widget_add_controller(impl_->area, motion);

        GtkEventController* key = gtk_event_controller_key_new();
        g_signal_connect(key, "key-pressed", G_CALLBACK(onKeyPressed), impl_);
        g_signal_connect(key, "key-released", G_CALLBACK(onKeyReleased), impl_);
        gtk_widget_add_controller(impl_->area, key);

        // IME: one context per widget; the key controller filters keys through
        // it, so a composition key never reaches the tree as an ASCII key and
        // the context's preedit/commit signals become Composition* events.
        impl_->im = gtk_im_multicontext_new();
        g_signal_connect(impl_->im, "preedit-changed", G_CALLBACK(onImePreeditChanged), impl_);
        g_signal_connect(impl_->im, "commit", G_CALLBACK(onImeCommit), impl_);
        gtk_im_context_set_client_widget(impl_->im, impl_->area);
        gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(key), impl_->im);

        GtkEventController* legacy = gtk_event_controller_legacy_new();
        g_signal_connect(legacy, "event", G_CALLBACK(onLegacyEvent), impl_);
        gtk_widget_add_controller(impl_->area, legacy);

        GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
        g_signal_connect(scroll, "scroll", G_CALLBACK(onScroll), impl_);
        gtk_widget_add_controller(impl_->area, scroll);

        GtkEventController* focus = gtk_event_controller_focus_new();
        g_signal_connect(focus, "enter", G_CALLBACK(onFocusEnter), impl_);
        g_signal_connect(focus, "leave", G_CALLBACK(onFocusLeave), impl_);
        gtk_widget_add_controller(impl_->area, focus);

        impl_->dpi = static_cast<f32>(gtk_widget_get_scale_factor(impl_->area));
        impl_->applySize(static_cast<i32>(impl_->size.w), static_cast<i32>(impl_->size.h));
    }

    Gtk4Surface::~Gtk4Surface() {
        if (impl_ == nullptr) {
            return;
        }

        if (impl_->im != nullptr) {
            gtk_im_context_set_client_widget(impl_->im, nullptr);
            g_object_unref(impl_->im);
            impl_->im = nullptr;
        }

        if (impl_->cairoSurface != nullptr) {
            cairo_surface_destroy(impl_->cairoSurface);
            impl_->cairoSurface = nullptr;
        }

        if (impl_->area != nullptr) {
            if (gtk_widget_get_parent(impl_->area) != nullptr) {
                gtk_widget_unparent(impl_->area);
            }

            g_object_unref(impl_->area);
            impl_->area = nullptr;
        }

        // The drawing area belongs to GTK until this destructor unparents it, and
        // the surface borrows it: destroy the state here, keep the memory.
        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    bool Gtk4Surface::available() const noexcept {
        return impl_ != nullptr && impl_->area != nullptr;
    }

    GtkWidget* Gtk4Surface::widget() const noexcept {
        return impl_ != nullptr ? impl_->area : nullptr;
    }

    void Gtk4Surface::attach(EmbedHost& host) noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->host = &host;
        host.setCanvas(impl_->canvas);
        host.setSize(impl_->size);
        host.setDpiScale(impl_->dpi);
    }

    void Gtk4Surface::detach() noexcept {
        if (impl_ != nullptr) {
            impl_->host = nullptr;
        }
    }

    Canvas Gtk4Surface::canvas() const noexcept {
        return impl_ != nullptr ? impl_->canvas : Canvas{0, 0, 0, nullptr};
    }

    Size Gtk4Surface::size() const noexcept {
        return impl_ != nullptr ? impl_->size : Size{0.0f, 0.0f};
    }

    f32 Gtk4Surface::dpiScale() const noexcept {
        return impl_ != nullptr ? impl_->dpi : 1.0f;
    }

    void Gtk4Surface::resize(Size logicalSize) {
        if (impl_ == nullptr || impl_->area == nullptr) {
            return;
        }

        impl_->dpi = static_cast<f32>(gtk_widget_get_scale_factor(impl_->area));
        gtk_widget_set_size_request(impl_->area, static_cast<int>(logicalSize.w), static_cast<int>(logicalSize.h));
        impl_->applySize(static_cast<i32>(logicalSize.w), static_cast<i32>(logicalSize.h));
    }

    void Gtk4Surface::present(Canvas const& canvas) {
        if (impl_ == nullptr || impl_->host == nullptr || canvas.empty()) {
            return;
        }

        impl_->host->present(canvas);

        if (!impl_->canvas.empty()) {
            Rect all{0.0f, 0.0f, static_cast<f32>(impl_->canvas.width), static_cast<f32>(impl_->canvas.height)};
            impl_->convert(&all, 1u);
        }

        impl_->queueDraw();
    }

    void Gtk4Surface::present(Canvas const& canvas, Damage const& damage) {
        if (impl_ == nullptr || impl_->host == nullptr || canvas.empty() || damage.empty() || impl_->canvas.empty()) {
            return;
        }

        impl_->host->present(canvas, damage);

        Rect rects[Damage::maxRects] = {};
        const u32 count = pixelDamage(damage, impl_->canvas.width, impl_->canvas.height, rects);

        impl_->convert(rects, count);
        impl_->queueDraw();
    }

    void Gtk4Surface::pump() {
        if (impl_ != nullptr && impl_->area != nullptr) {
            g_main_context_iteration(nullptr, FALSE);
        }
    }

    u64 Gtk4Surface::paints() const noexcept {
        return impl_ != nullptr ? impl_->paints : 0;
    }

    u64 Gtk4Surface::queues() const noexcept {
        return impl_ != nullptr ? impl_->queues : 0;
    }

    bool Gtk4Surface::focused() const noexcept {
        return impl_ != nullptr && impl_->focused;
    }

    void Gtk4Surface::setImeState(ImeState const& state) noexcept {
        if (impl_ == nullptr || impl_->im == nullptr) {
            return;
        }

        // The candidate window follows the caret. GTK takes it in logical widget
        // coordinates, which is what String::caretRect() returns.
        GdkRectangle caret{
            static_cast<int>(state.caret.x),
            static_cast<int>(state.caret.y),
            static_cast<int>(state.caret.w),
            static_cast<int>(state.caret.h),
        };

        gtk_im_context_set_cursor_location(impl_->im, &caret);
    }

    bool Gtk4Surface::paintToCairo(cairo_t* cr, i32 width, i32 height) {
        if (impl_ == nullptr || impl_->area == nullptr || cr == nullptr) {
            return false;
        }

        if (width != static_cast<i32>(impl_->size.w) || height != static_cast<i32>(impl_->size.h)) {
            impl_->applySize(width, height);
        }

        if (impl_->cairoSurface == nullptr) {
            return false;
        }

        ++impl_->paints;
        cairo_set_source_surface(cr, impl_->cairoSurface, 0.0, 0.0);
        cairo_paint(cr);

        return true;
    }

    void Gtk4Surface::dispatchPointerMotion(Point pos, u32 state) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        Event event{};
        event.type = EventType::MouseMove;
        event.pos = pos;
        event.mods = gtk4::modsFromState(state);
        impl_->host->pushEvent(event);
    }

    void Gtk4Surface::dispatchButton(u32 gdkButton, bool down, Point pos, u32 state) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        Event event{};
        event.type = down ? EventType::MouseDown : EventType::MouseUp;
        event.pos = pos;
        event.button = gtk4::buttonFromGdkButton(gdkButton);
        event.mods = gtk4::modsFromState(state);
        impl_->host->pushEvent(event);
    }

    void Gtk4Surface::dispatchScroll(Point delta, Point pos, u32 state) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        Event event{};
        event.type = EventType::Wheel;
        event.pos = pos;
        event.wheel = gtk4::wheelFromDeltas(delta.x, delta.y);
        event.mods = gtk4::modsFromState(state);
        impl_->host->pushEvent(event);
    }

    void Gtk4Surface::dispatchKey(bool down, u32 keyval, u32 state) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        Event event{};
        event.type = down ? EventType::KeyDown : EventType::KeyUp;
        event.key = gtk4::keyFromKeyval(keyval);
        event.mods = gtk4::modsFromState(state);

        if (down) {
            const guint32 codePoint = gdk_keyval_to_unicode(static_cast<guint>(keyval));

            if (codePoint != 0u) {
                const size_t length = encodeUtf8(static_cast<u32>(codePoint), impl_->keyText, sizeof(impl_->keyText));

                if (length != 0) {
                    event.text = stl::StringView(impl_->keyText, length);
                }
            }
        }

        impl_->host->pushEvent(event);
    }

    void Gtk4Surface::dispatchFocus(bool focused) {
        // No cx::Event focus type exists (EmbedHost semantics stay frozen), so
        // focus is surface state. The controllers still need the signal wired,
        // which is what this records.
        if (impl_ != nullptr) {
            impl_->focused = focused;
        }
    }

    void Gtk4Surface::dispatchImePreedit(stl::StringView utf8, u32 caret) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        impl_->host->pushCompositionPreedit(utf8, caret);
    }

    void Gtk4Surface::dispatchImeCommit(stl::StringView utf8) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        impl_->host->pushCompositionCommit(utf8);
    }

    Gtk4Embed::Gtk4Embed()
        : surface_()
        , host_() {
        // Attach even when GTK could not initialize: the embed host is the event
        // queue and the IME bridge, and both are platform-free. The surface stays
        // inert (no widget, no pixels, no draws).
        surface_.attach(host_);
    }

    Gtk4Embed::~Gtk4Embed() = default;

    bool Gtk4Embed::available() const noexcept {
        return surface_.available();
    }

    Size Gtk4Embed::size() const noexcept {
        return host_.size();
    }

    f32 Gtk4Embed::dpiScale() const noexcept {
        return host_.dpiScale();
    }

    bool Gtk4Embed::poll(Event& event) {
        return host_.poll(event);
    }

    bool Gtk4Embed::wait(u64 deadlineUs) {
        return host_.wait(deadlineUs);
    }

    void Gtk4Embed::present(Canvas const& canvas) {
        surface_.present(canvas);
    }

    void Gtk4Embed::present(Canvas const& canvas, Damage const& damage) {
        surface_.present(canvas, damage);
    }

    Gtk4Surface& Gtk4Embed::surface() noexcept {
        return surface_;
    }

    Gtk4Surface const& Gtk4Embed::surface() const noexcept {
        return surface_;
    }

    void Gtk4Embed::pump() {
        surface_.pump();
    }

    EmbedHost& Gtk4Embed::embedHost() noexcept {
        return host_;
    }
}

#endif
