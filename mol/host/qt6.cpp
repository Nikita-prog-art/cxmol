#include <mol/host/qt6.h>

#include <std/alg/destruct.h>
#include <new>

#include <mol/host/embed.h>

#include <std/lib/buffer.h>

#if CX_HOST_HAS_QT6

    #include <QtCore/QCoreApplication>
    #include <QtCore/QEventLoop>
    #include <QtCore/QVariant>
    #include <QtGui/QFocusEvent>
    #include <QtGui/QImage>
    #include <QtGui/QInputMethodEvent>
    #include <QtGui/QKeyEvent>
    #include <QtGui/QMouseEvent>
    #include <QtGui/QPaintEvent>
    #include <QtGui/QPainter>
    #include <QtGui/QResizeEvent>
    #include <QtGui/QWheelEvent>
    #include <QtWidgets/QApplication>
    #include <QtWidgets/QWidget>

    #include <cmath>
    #include <cstring>

// The constants copied into mol/host/qt6.h are the installed Qt's values: this
// is the compile-time bridge that keeps the pure mapping honest.
static_assert(cx::qt6::keySpace == static_cast<u32>(Qt::Key_Space));
static_assert(cx::qt6::keyEscape == static_cast<u32>(Qt::Key_Escape));
static_assert(cx::qt6::keyTab == static_cast<u32>(Qt::Key_Tab));
static_assert(cx::qt6::keyBackspace == static_cast<u32>(Qt::Key_Backspace));
static_assert(cx::qt6::keyReturn == static_cast<u32>(Qt::Key_Return));
static_assert(cx::qt6::keyEnter == static_cast<u32>(Qt::Key_Enter));
static_assert(cx::qt6::keyInsert == static_cast<u32>(Qt::Key_Insert));
static_assert(cx::qt6::keyDelete == static_cast<u32>(Qt::Key_Delete));
static_assert(cx::qt6::keyHome == static_cast<u32>(Qt::Key_Home));
static_assert(cx::qt6::keyEnd == static_cast<u32>(Qt::Key_End));
static_assert(cx::qt6::keyLeft == static_cast<u32>(Qt::Key_Left));
static_assert(cx::qt6::keyUp == static_cast<u32>(Qt::Key_Up));
static_assert(cx::qt6::keyRight == static_cast<u32>(Qt::Key_Right));
static_assert(cx::qt6::keyDown == static_cast<u32>(Qt::Key_Down));
static_assert(cx::qt6::keyPageUp == static_cast<u32>(Qt::Key_PageUp));
static_assert(cx::qt6::keyPageDown == static_cast<u32>(Qt::Key_PageDown));
static_assert(cx::qt6::keyShift == static_cast<u32>(Qt::Key_Shift));
static_assert(cx::qt6::keyControl == static_cast<u32>(Qt::Key_Control));
static_assert(cx::qt6::keyMeta == static_cast<u32>(Qt::Key_Meta));
static_assert(cx::qt6::keyAlt == static_cast<u32>(Qt::Key_Alt));
static_assert(cx::qt6::keyF1 == static_cast<u32>(Qt::Key_F1));
static_assert(cx::qt6::keyF12 == static_cast<u32>(Qt::Key_F12));
static_assert(cx::qt6::shiftModifier == static_cast<u32>(Qt::ShiftModifier));
static_assert(cx::qt6::controlModifier == static_cast<u32>(Qt::ControlModifier));
static_assert(cx::qt6::altModifier == static_cast<u32>(Qt::AltModifier));
static_assert(cx::qt6::metaModifier == static_cast<u32>(Qt::MetaModifier));
static_assert(cx::qt6::leftButton == static_cast<u32>(Qt::LeftButton));
static_assert(cx::qt6::rightButton == static_cast<u32>(Qt::RightButton));
static_assert(cx::qt6::middleButton == static_cast<u32>(Qt::MiddleButton));
static_assert(cx::qt6::backButton == static_cast<u32>(Qt::BackButton));
static_assert(cx::qt6::forwardButton == static_cast<u32>(Qt::ForwardButton));

namespace cx {
    namespace {
        // UTF-8 bytes of a Qt string without allocating: QKeyEvent::text()
        // carries at most a few code points, and a key event is never on the
        // app's frame path. Truncates at `capacity` (a partial UTF-8 sequence
        // never reaches the host because the returned length stops at a
        // complete code point).
        size_t encodeUtf8(QString const& text, u8* out, size_t capacity) noexcept {
            size_t used = 0;

            auto put = [&](u8 byte) {
                if (used < capacity) {
                    out[used] = byte;
                    ++used;
                }
            };

            for (qsizetype i = 0; i < text.size(); ++i) {
                u32 cp = text.at(i).unicode();

                if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < text.size()) {
                    const u32 low = text.at(i + 1).unicode();

                    if (low >= 0xdc00 && low <= 0xdfff) {
                        cp = 0x10000u + ((cp - 0xd800u) << 10) + (low - 0xdc00u);
                        ++i;
                    }
                }

                if (cp < 0x80u) {
                    put(static_cast<u8>(cp));
                } else if (cp < 0x800u) {
                    put(static_cast<u8>(0xc0u | (cp >> 6)));
                    put(static_cast<u8>(0x80u | (cp & 0x3fu)));
                } else if (cp < 0x10000u) {
                    put(static_cast<u8>(0xe0u | (cp >> 12)));
                    put(static_cast<u8>(0x80u | ((cp >> 6) & 0x3fu)));
                    put(static_cast<u8>(0x80u | (cp & 0x3fu)));
                } else {
                    put(static_cast<u8>(0xf0u | (cp >> 18)));
                    put(static_cast<u8>(0x80u | ((cp >> 12) & 0x3fu)));
                    put(static_cast<u8>(0x80u | ((cp >> 6) & 0x3fu)));
                    put(static_cast<u8>(0x80u | (cp & 0x3fu)));
                }
            }

            return used;
        }

        u32 modifierBits(Qt::KeyboardModifiers modifiers) noexcept {
            return static_cast<u32>(modifiers.toInt());
        }

        u32 buttonCode(Qt::MouseButton button) noexcept {
            return static_cast<u32>(button);
        }

        QRect pixelRectToWidget(Rect rect, f32 dpi) noexcept {
            const f32 scale = dpi > 0.0f ? 1.0f / dpi : 1.0f;

            return QRect(static_cast<int>(std::floor(rect.x * scale)), static_cast<int>(std::floor(rect.y * scale)), static_cast<int>(std::ceil(rect.w * scale)), static_cast<int>(std::ceil(rect.h * scale)));
        }
    }

    // The widget the surface owns. It has no Q_OBJECT, no signals and no slots:
    // every hook below is a plain virtual override, so Qt needs no moc pass for
    // this translation unit.
    class Qt6Widget final: public QWidget {
    public:
        explicit Qt6Widget(Qt6SurfaceImpl* impl);

    protected:
        void paintEvent(QPaintEvent* event) override;
        void resizeEvent(QResizeEvent* event) override;
        void mousePressEvent(QMouseEvent* event) override;
        void mouseReleaseEvent(QMouseEvent* event) override;
        void mouseMoveEvent(QMouseEvent* event) override;
        void wheelEvent(QWheelEvent* event) override;
        void keyPressEvent(QKeyEvent* event) override;
        void keyReleaseEvent(QKeyEvent* event) override;
        void focusInEvent(QFocusEvent* event) override;
        void focusOutEvent(QFocusEvent* event) override;
        // IME: a QInputMethodEvent carries a preedit and/or a commit string. Both
        // are queued as Composition* events; the tree sees them only when the app
        // loop polls and routes them.
        void inputMethodEvent(QInputMethodEvent* event) override;
        QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

    private:
        Qt6SurfaceImpl* impl_ = nullptr;
    };

    struct Qt6SurfaceImpl {
        Size size{640.0f, 480.0f};
        f32 dpi = 1.0f;
        stl::Buffer pixels;
        Canvas canvas{0, 0, 0, nullptr};
        QImage image;
        Qt6Widget* widget = nullptr;
        EmbedHost* host = nullptr;
        bool focused = false;
        u64 paints = 0;
        u64 updates = 0;
        u8 keyText[128] = {};
        // IME snapshot published by the app thread (see setImeState). The
        // surrounding bytes are copied: the caller's String value may move.
        Rect imeCaret{};
        u8 imeSurrounding[EmbedHost::maxEventText] = {};
        u32 imeSurroundingLength = 0;
        u32 imeCursor = 0;
        // UTF-8 scratch for a commit/preedit string handed to the host queue
        // (which copies it again under its lock).
        u8 imeText[EmbedHost::maxEventText] = {};

        // Re-reads the widget geometry, reallocates the canvas when it changed,
        // and tells the attached host. Called from the constructor, resize()
        // and resizeEvent(); idempotent for an unchanged geometry.
        void applyGeometry();

        // One repaint request for the damaged area (whole widget without
        // damage). This is the only place the surface calls update(): no timer
        // and no polling loop exist.
        void requestUpdate(Damage const* damage);

        void pushMouse(EventType type, Point pos, MouseButton button, u32 modifiers);
        void pushWheel(Point pos, Point delta, u32 modifiers);
        void pushKey(EventType type, u32 keyCode, u32 modifiers, QString const& text);

        // Translates one QInputMethodEvent payload into the queue: a commit
        // string wins, a non-empty preedit follows, and an empty preedit with no
        // commit means Qt cancelled the composition. `preeditCursor` is Qt's
        // Cursor attribute start (a QChar index) or -1 when absent.
        void pushIme(QString const& preedit, QString const& commit, i32 preeditCursor = -1);
    };
}

namespace cx {
    Qt6Widget::Qt6Widget(Qt6SurfaceImpl* impl)
        : QWidget(nullptr)
        , impl_(impl) {
        setMouseTracking(true);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_InputMethodEnabled);
        setFocusPolicy(Qt::StrongFocus);
        setAutoFillBackground(false);
        resize(static_cast<int>(impl_->size.w), static_cast<int>(impl_->size.h));
    }

    void Qt6Widget::paintEvent(QPaintEvent* event) {
        (void)event;

        if (impl_ == nullptr) {
            return;
        }

        ++impl_->paints;

        if (impl_->image.isNull()) {
            return;
        }

        QPainter painter(this);

        // The host already limited the pixel copy to the damage, so the widget
        // can blit its whole image; Qt clips to the update region anyway.
        painter.drawImage(QPointF(0.0f, 0.0f), impl_->image);
    }

    void Qt6Widget::resizeEvent(QResizeEvent* event) {
        QWidget::resizeEvent(event);

        if (impl_ != nullptr) {
            impl_->applyGeometry();
        }
    }

    void Qt6Widget::mousePressEvent(QMouseEvent* event) {
        if (impl_ != nullptr) {
            impl_->pushMouse(EventType::MouseDown, Point{static_cast<f32>(event->position().x()), static_cast<f32>(event->position().y())}, qt6::buttonFromButtonCode(buttonCode(event->button())), modifierBits(event->modifiers()));
        }

        event->accept();
    }

    void Qt6Widget::mouseReleaseEvent(QMouseEvent* event) {
        if (impl_ != nullptr) {
            impl_->pushMouse(EventType::MouseUp, Point{static_cast<f32>(event->position().x()), static_cast<f32>(event->position().y())}, qt6::buttonFromButtonCode(buttonCode(event->button())), modifierBits(event->modifiers()));
        }

        event->accept();
    }

    void Qt6Widget::mouseMoveEvent(QMouseEvent* event) {
        if (impl_ != nullptr) {
            impl_->pushMouse(EventType::MouseMove, Point{static_cast<f32>(event->position().x()), static_cast<f32>(event->position().y())}, MouseButton::None, modifierBits(event->modifiers()));
        }

        event->accept();
    }

    void Qt6Widget::wheelEvent(QWheelEvent* event) {
        if (impl_ != nullptr) {
            const QPoint delta = event->angleDelta();

            impl_->pushWheel(Point{static_cast<f32>(event->position().x()), static_cast<f32>(event->position().y())}, Point{qt6::wheelNotches(delta.x()), qt6::wheelNotches(delta.y())}, modifierBits(event->modifiers()));
        }

        event->accept();
    }

    void Qt6Widget::keyPressEvent(QKeyEvent* event) {
        if (impl_ != nullptr) {
            impl_->pushKey(EventType::KeyDown, static_cast<u32>(event->key()), modifierBits(event->modifiers()), event->text());
        }

        event->accept();
    }

    void Qt6Widget::keyReleaseEvent(QKeyEvent* event) {
        if (impl_ != nullptr) {
            impl_->pushKey(EventType::KeyUp, static_cast<u32>(event->key()), modifierBits(event->modifiers()), QString());
        }

        event->accept();
    }

    void Qt6Widget::focusInEvent(QFocusEvent* event) {
        QWidget::focusInEvent(event);

        if (impl_ != nullptr) {
            // cx::Event has no focus type and this adapter does not add one:
            // focus is reported through Qt6Surface::focused() instead.
            impl_->focused = true;
        }
    }

    void Qt6Widget::focusOutEvent(QFocusEvent* event) {
        QWidget::focusOutEvent(event);

        if (impl_ != nullptr) {
            impl_->focused = false;
        }
    }

    void Qt6Widget::inputMethodEvent(QInputMethodEvent* event) {
        if (impl_ != nullptr) {
            // Qt puts the preedit cursor in a Cursor attribute: `start` is a
            // QChar (UTF-16) index into preeditString(). The bridge converts it
            // to the UTF-8 byte offset cx::Event carries; no Cursor attribute
            // means the toolkit did not report one.
            i32 preeditCursor = -1;

            for (QInputMethodEvent::Attribute const& attribute : event->attributes()) {
                if (attribute.type == QInputMethodEvent::Cursor) {
                    preeditCursor = attribute.start;
                }
            }

            impl_->pushIme(event->preeditString(), event->commitString(), preeditCursor);
        }

        event->accept();
    }

    QVariant Qt6Widget::inputMethodQuery(Qt::InputMethodQuery query) const {
        if (impl_ == nullptr) {
            return QWidget::inputMethodQuery(query);
        }

        switch (query) {
            case Qt::ImEnabled:
                // This widget is the input item: cxmol owns the composition (the
                // focused String), so Qt must not treat it as non-input.
                return true;
            case Qt::ImCursorRectangle: {
                const Rect& caret = impl_->imeCaret;

                if (caret.w <= 0.0f || caret.h <= 0.0f) {
                    return QRectF();
                }

                return QRectF(static_cast<qreal>(caret.x), static_cast<qreal>(caret.y), static_cast<qreal>(caret.w), static_cast<qreal>(caret.h));
            }
            case Qt::ImSurroundingText:
                if (impl_->imeSurroundingLength == 0) {
                    return QString();
                }

                return QString::fromUtf8(reinterpret_cast<char const*>(impl_->imeSurrounding), static_cast<qsizetype>(impl_->imeSurroundingLength));
            case Qt::ImCursorPosition:
            case Qt::ImAnchorPosition:
                // No selection in cx::String: the anchor is the caret. Qt counts
                // QString indices (UTF-16), the state carries a UTF-8 byte offset.
                return static_cast<int>(qt6::utf16Position(stl::StringView(impl_->imeSurrounding, impl_->imeSurroundingLength), impl_->imeCursor));
            default:
                return QWidget::inputMethodQuery(query);
        }
    }

    void Qt6SurfaceImpl::applyGeometry() {
        if (widget == nullptr) {
            return;
        }

        const QSize logical = widget->size();
        const f32 scale = widget->devicePixelRatioF() > 0.0 ? static_cast<f32>(widget->devicePixelRatioF()) : 1.0f;
        const Size nextSize{static_cast<f32>(logical.width()), static_cast<f32>(logical.height())};

        if (nextSize.w == size.w && nextSize.h == size.h && scale == dpi && !canvas.empty()) {
            return;
        }

        size = nextSize;
        dpi = scale;

        const Size physical = qt6::canvasSize(size, dpi);
        const i32 width = static_cast<i32>(physical.w);
        const i32 height = static_cast<i32>(physical.h);

        if (width <= 0 || height <= 0) {
            pixels.reset();
            canvas = Canvas{0, 0, 0, nullptr};
            image = QImage();
        } else {
            const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;

            pixels.grow(bytes);
            std::memset(pixels.mutData(), 0, bytes);
            canvas = Canvas{width, height, width * 4, static_cast<u8*>(pixels.mutData())};
            image = QImage(reinterpret_cast<uchar*>(pixels.mutData()), width, height, width * 4, QImage::Format_RGBA8888);
            image.setDevicePixelRatio(static_cast<qreal>(dpi));
        }

        if (host != nullptr) {
            host->setCanvas(canvas);
            host->setSize(size);
            host->setDpiScale(dpi);
        }
    }

    void Qt6SurfaceImpl::requestUpdate(Damage const* damage) {
        if (widget == nullptr) {
            return;
        }

        ++updates;

        if (damage == nullptr || damage->empty()) {
            widget->update();

            return;
        }

        widget->update(pixelRectToWidget(damage->bounds(), dpi));
    }

    void Qt6SurfaceImpl::pushMouse(EventType type, Point pos, MouseButton button, u32 modifiers) {
        if (host == nullptr) {
            return;
        }

        Event event{};
        event.type = type;
        event.pos = pos;
        event.button = button;
        event.mods = qt6::modsFromModifierBits(modifiers);
        host->pushEvent(event);
    }

    void Qt6SurfaceImpl::pushWheel(Point pos, Point delta, u32 modifiers) {
        if (host == nullptr) {
            return;
        }

        Event event{};
        event.type = EventType::Wheel;
        event.pos = pos;
        event.wheel = delta;
        event.mods = qt6::modsFromModifierBits(modifiers);
        host->pushEvent(event);
    }

    void Qt6SurfaceImpl::pushKey(EventType type, u32 keyCode, u32 modifiers, QString const& text) {
        if (host == nullptr) {
            return;
        }

        Event event{};
        event.type = type;
        event.key = qt6::keyFromKeyCode(keyCode);
        event.mods = qt6::modsFromModifierBits(modifiers);

        if (type == EventType::KeyDown && !text.isEmpty()) {
            const size_t length = encodeUtf8(text, keyText, sizeof(keyText));

            if (length != 0) {
                event.text = stl::StringView(keyText, length);
            }
        }

        host->pushEvent(event);
    }

    void Qt6SurfaceImpl::pushIme(QString const& preedit, QString const& commit, i32 preeditCursor) {
        if (host == nullptr) {
            return;
        }

        // Qt reports a commit as a commit string (the preedit is empty then), an
        // ongoing composition as a preedit, and a cancelled one as neither.
        if (!commit.isEmpty()) {
            const size_t length = encodeUtf8(commit, imeText, sizeof(imeText));

            if (length != 0) {
                host->pushCompositionCommit(stl::StringView(imeText, length));
            }

            return;
        }

        if (!preedit.isEmpty()) {
            const size_t length = encodeUtf8(preedit, imeText, sizeof(imeText));

            if (length != 0) {
                const stl::StringView utf8(imeText, length);
                const u32 caret = preeditCursor >= 0 ? qt6::utf8Offset(utf8, static_cast<u32>(preeditCursor)) : noTextCaret;

                host->pushCompositionPreedit(utf8, caret);
            }

            return;
        }

        host->pushCompositionCancel();
    }

    Qt6Surface::Qt6Surface()
        : Qt6Surface(OwnPool{}) {
    }

    Qt6Surface::Qt6Surface(OwnPool)
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    Qt6Surface::Qt6Surface(stl::ObjPool* pool)
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    void Qt6Surface::init() {
        impl_ = new (pool_->allocate(sizeof(Qt6SurfaceImpl))) Qt6SurfaceImpl();
        // A QWidget cannot exist without a QApplication/QGuiApplication. The
        // embedder owns the application object; this class only checks for it,
        // so an inert surface is always safe to construct.
        if (qobject_cast<QApplication*>(QCoreApplication::instance()) == nullptr) {
            return;
        }

        // No parent owns the widget; a QWidget must also die before the
        // QApplication, so its destructor runs in the surface destructor.
        impl_->widget = new (pool_->allocate(sizeof(Qt6Widget))) Qt6Widget(impl_);
        impl_->applyGeometry();
    }

    Qt6Surface::~Qt6Surface() {
        if (impl_ != nullptr) {
            if (impl_->widget != nullptr) {
                stl::destruct(impl_->widget);
                impl_->widget = nullptr;
            }

            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    bool Qt6Surface::available() const noexcept {
        return impl_ != nullptr && impl_->widget != nullptr;
    }

    QWidget* Qt6Surface::widget() const noexcept {
        return impl_ != nullptr ? impl_->widget : nullptr;
    }

    void Qt6Surface::attach(EmbedHost& host) noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->host = &host;
        host.setCanvas(impl_->canvas);
        host.setSize(impl_->size);
        host.setDpiScale(impl_->dpi);
    }

    void Qt6Surface::detach() noexcept {
        if (impl_ != nullptr) {
            impl_->host = nullptr;
        }
    }

    Canvas Qt6Surface::canvas() const noexcept {
        return impl_ != nullptr ? impl_->canvas : Canvas{0, 0, 0, nullptr};
    }

    Size Qt6Surface::size() const noexcept {
        return impl_ != nullptr ? impl_->size : Size{0.0f, 0.0f};
    }

    f32 Qt6Surface::dpiScale() const noexcept {
        return impl_ != nullptr ? impl_->dpi : 1.0f;
    }

    void Qt6Surface::show() {
        if (impl_ != nullptr && impl_->widget != nullptr) {
            impl_->widget->show();
        }
    }

    void Qt6Surface::resize(Size logicalSize) {
        if (impl_ == nullptr || impl_->widget == nullptr) {
            return;
        }

        impl_->widget->resize(static_cast<int>(logicalSize.w), static_cast<int>(logicalSize.h));
        impl_->applyGeometry();
    }

    void Qt6Surface::present(Canvas const& canvas) {
        if (impl_ == nullptr || impl_->host == nullptr) {
            return;
        }

        impl_->host->present(canvas);
        impl_->requestUpdate(nullptr);
    }

    void Qt6Surface::present(Canvas const& canvas, Damage const& damage) {
        if (impl_ == nullptr || impl_->host == nullptr || damage.empty()) {
            return;
        }

        impl_->host->present(canvas, damage);
        impl_->requestUpdate(&damage);
    }

    void Qt6Surface::pump() {
        if (impl_ != nullptr && impl_->widget != nullptr) {
            QCoreApplication::processEvents(QEventLoop::AllEvents);
        }
    }

    u64 Qt6Surface::paints() const noexcept {
        return impl_ != nullptr ? impl_->paints : 0;
    }

    u64 Qt6Surface::updates() const noexcept {
        return impl_ != nullptr ? impl_->updates : 0;
    }

    bool Qt6Surface::focused() const noexcept {
        return impl_ != nullptr && impl_->focused;
    }

    void Qt6Surface::setImeState(ImeState const& state) noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->imeCaret = state.caret;

        const stl::StringView surrounding = copyUtf8Prefix(state.surrounding, impl_->imeSurrounding, sizeof(impl_->imeSurrounding));

        impl_->imeSurroundingLength = static_cast<u32>(surrounding.length());
        impl_->imeCursor = state.cursor < impl_->imeSurroundingLength ? state.cursor : impl_->imeSurroundingLength;
    }

    Qt6Embed::Qt6Embed()
        : surface_()
        , host_() {
        if (surface_.available()) {
            surface_.attach(host_);
        }
    }

    Qt6Embed::~Qt6Embed() = default;

    bool Qt6Embed::available() const noexcept {
        return surface_.available();
    }

    Size Qt6Embed::size() const noexcept {
        return host_.size();
    }

    f32 Qt6Embed::dpiScale() const noexcept {
        return host_.dpiScale();
    }

    bool Qt6Embed::poll(Event& event) {
        return host_.poll(event);
    }

    bool Qt6Embed::wait(u64 deadlineUs) {
        return host_.wait(deadlineUs);
    }

    void Qt6Embed::present(Canvas const& canvas) {
        surface_.present(canvas);
    }

    void Qt6Embed::present(Canvas const& canvas, Damage const& damage) {
        surface_.present(canvas, damage);
    }

    Qt6Surface& Qt6Embed::surface() noexcept {
        return surface_;
    }

    Qt6Surface const& Qt6Embed::surface() const noexcept {
        return surface_;
    }

    void Qt6Embed::pump() {
        surface_.pump();
    }

    EmbedHost& Qt6Embed::embedHost() noexcept {
        return host_;
    }
}

#endif
