#include <mol/host/embed.h>

#include <mol/time/clock.h>

#include <chrono>
#include <cstring>

namespace cx {
    stl::StringView copyUtf8Prefix(stl::StringView utf8, u8* out, size_t capacity) noexcept {
        size_t used = 0;

        for (size_t i = 0; i < utf8.length();) {
            const u8 lead = static_cast<u8>(utf8[i]);
            size_t width = 1;

            if (lead >= 0xf0u) {
                width = 4;
            } else if (lead >= 0xe0u) {
                width = 3;
            } else if (lead >= 0xc0u) {
                width = 2;
            }

            // Truncated input and a code point that does not fit both stop the
            // copy; the result never ends inside a sequence.
            if (i + width > utf8.length() || used + width > capacity) {
                break;
            }

            for (size_t b = 0; b < width; ++b) {
                out[used + b] = static_cast<u8>(utf8[i + b]);
            }

            used += width;
            i += width;
        }

        return stl::StringView(out, used);
    }

    namespace {
        // Largest UTF-8 sequence boundary at or before `offset`, clamped to the
        // text. The queue truncates a preview that does not fit, so a caret the
        // toolkit computed against the untruncated string may point past it or
        // into a sequence; snapping it keeps Event::textCaret honest. A
        // noTextCaret stays noTextCaret (the field then uses the preview end).
        u32 clampUtf8Offset(stl::StringView utf8, u32 offset) noexcept {
            if (offset == noTextCaret) {
                return noTextCaret;
            }

            const size_t limit = offset < utf8.length() ? static_cast<size_t>(offset) : utf8.length();
            size_t at = 0;
            size_t boundary = 0;

            while (at < limit) {
                const u8 lead = static_cast<u8>(utf8[at]);
                size_t width = 1;

                if (lead >= 0xf0u) {
                    width = 4;
                } else if (lead >= 0xe0u) {
                    width = 3;
                } else if (lead >= 0xc0u) {
                    width = 2;
                }

                if (at + width > limit) {
                    break;
                }

                at += width;
                boundary = at;
            }

            return static_cast<u32>(boundary);
        }
    }

    EmbedHost::EmbedHost(HostConfig const& config) : size_(config.size), dpiScale_(config.dpiScale > 0.0f ? config.dpiScale : 1.0f) {
    }

    EmbedHost::~EmbedHost() = default;

    Size EmbedHost::size() const noexcept {
        return size_;
    }

    f32 EmbedHost::dpiScale() const noexcept {
        return dpiScale_;
    }

    bool EmbedHost::poll(Event& event) {
        std::lock_guard<std::mutex> lock(mutex_);

        if (count_ == 0) {
            return false;
        }

        event = queue_[head_];
        head_ = (head_ + 1u) % maxQueuedEvents;
        --count_;

        return true;
    }

    bool EmbedHost::wait(u64 deadlineUs) {
        std::unique_lock<std::mutex> lock(mutex_);

        if (count_ != 0) {
            return true;
        }
        if (deadlineUs == noWaitUs) {
            return false;
        }
        if (deadlineUs == foreverUs) {
            ready_.wait(lock, [this] { return count_ != 0; });

            return true;
        }

        for (;;) {
            const u64 now = cx::nowUs();

            if (now >= deadlineUs) {
                return count_ != 0;
            }

            const u64 remaining = deadlineUs - now;
            ready_.wait_for(lock, std::chrono::microseconds(remaining));

            if (count_ != 0) {
                return true;
            }
        }
    }

    void EmbedHost::present(Canvas const& canvas) {
        if (canvas.empty()) {
            return;
        }

        std::lock_guard<std::mutex> lock(mutex_);

        lastDamage_ = Damage{};
        lastDamage_.add(Rect{0.0f, 0.0f, static_cast<f32>(canvas.width), static_cast<f32>(canvas.height)});

        if (canvas_.pixels == nullptr || canvas_.width <= 0 || canvas_.height <= 0) {
            return;
        }

        const i32 width = canvas.width < canvas_.width ? canvas.width : canvas_.width;
        const i32 height = canvas.height < canvas_.height ? canvas.height : canvas_.height;

        for (i32 y = 0; y < height; ++y) {
            std::memcpy(canvas_.row(y), canvas.row(y), static_cast<size_t>(width) * 4u);
        }

        ++presentedFrames_;
        presentedPixels_ += static_cast<u64>(width) * static_cast<u64>(height);
    }

    void EmbedHost::present(Canvas const& canvas, Damage const& damage) {
        if (canvas.empty() || damage.empty()) {
            return;
        }

        Rect pixels[Damage::maxRects] = {};
        const u32 count = pixelDamage(damage, canvas.width, canvas.height, pixels);

        std::lock_guard<std::mutex> lock(mutex_);

        lastDamage_ = damage;

        if (canvas_.pixels == nullptr) {
            return;
        }

        for (u32 i = 0; i < count; ++i) {
            const Rect& rect = pixels[i];
            const i32 x0 = static_cast<i32>(rect.x);
            const i32 y0 = static_cast<i32>(rect.y);
            const i32 x1 = static_cast<i32>(rect.right());
            const i32 y1 = static_cast<i32>(rect.bottom());
            const i32 clipX0 = x0 < 0 ? 0 : x0;
            const i32 clipY0 = y0 < 0 ? 0 : y0;
            const i32 clipX1 = x1 > canvas_.width ? canvas_.width : x1;
            const i32 clipY1 = y1 > canvas_.height ? canvas_.height : y1;

            if (clipX1 <= clipX0 || clipY1 <= clipY0) {
                continue;
            }

            for (i32 y = clipY0; y < clipY1; ++y) {
                std::memcpy(canvas_.row(y) + static_cast<size_t>(clipX0) * 4u, canvas.row(y) + static_cast<size_t>(clipX0) * 4u, static_cast<size_t>(clipX1 - clipX0) * 4u);
            }

            presentedPixels_ += static_cast<u64>(clipX1 - clipX0) * static_cast<u64>(clipY1 - clipY0);
        }

        ++presentedFrames_;
    }

    void EmbedHost::setCanvas(Canvas canvas) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        canvas_ = canvas;
    }

    Canvas EmbedHost::canvas() const noexcept {
        return canvas_;
    }

    bool EmbedHost::pushLocked(Event const& event) noexcept {
        if (count_ == maxQueuedEvents) {
            ++droppedEvents_;

            return false;
        }

        const u32 slot = (head_ + count_) % maxQueuedEvents;
        Event queued = event;

        if (!event.text.empty()) {
            queued.text = copyUtf8Prefix(event.text, text_[slot], maxEventText);

            // The caret index belongs to the bytes that actually made it into
            // the queue, not to the caller's longer string.
            if (queued.textCaret != noTextCaret) {
                queued.textCaret = clampUtf8Offset(queued.text, queued.textCaret);
            }
        }

        queue_[slot] = queued;
        ++count_;

        return true;
    }

    bool EmbedHost::pushCompositionLocked(EventType type, stl::StringView utf8, u32 caret) noexcept {
        Event event{};
        event.type = type;
        event.textCaret = caret;

        if (!utf8.empty()) {
            event.text = utf8;
        }

        return pushLocked(event);
    }

    bool EmbedHost::pushEvent(Event const& event) noexcept {
        bool pushed = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            pushed = pushLocked(event);
        }

        if (pushed) {
            ready_.notify_one();
        }

        return pushed;
    }

    void EmbedHost::pushCompositionPreedit(stl::StringView utf8, u32 caret) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        if (utf8.empty()) {
            // An empty preview ends the composition; before one started it is
            // just noise and costs no event.
            if (!composing_) {
                return;
            }

            composing_ = false;
            pushCompositionLocked(EventType::CompositionCancel, {});
            ready_.notify_one();

            return;
        }

        // Start once per composition, Update afterwards; a failed push (full
        // queue) still flips the flag so the next preview is an Update, which
        // String applies exactly like a Start.
        pushCompositionLocked(composing_ ? EventType::CompositionUpdate : EventType::CompositionStart, utf8, caret);
        composing_ = true;

        ready_.notify_one();
    }

    void EmbedHost::pushCompositionCommit(stl::StringView utf8) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        composing_ = false;
        pushCompositionLocked(EventType::CompositionCommit, utf8);

        ready_.notify_one();
    }

    void EmbedHost::pushCompositionCancel() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!composing_) {
            return;
        }

        composing_ = false;
        pushCompositionLocked(EventType::CompositionCancel, {});

        ready_.notify_one();
    }

    bool EmbedHost::composing() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        return composing_;
    }

    void EmbedHost::setSize(Size size) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        size_ = size;
    }

    void EmbedHost::setDpiScale(f32 scale) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        dpiScale_ = scale > 0.0f ? scale : 1.0f;
    }

    u64 EmbedHost::presentedFrames() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        return presentedFrames_;
    }

    u64 EmbedHost::presentedPixels() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        return presentedPixels_;
    }

    u64 EmbedHost::droppedEvents() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);

        return droppedEvents_;
    }

    Damage const& EmbedHost::lastDamage() const noexcept {
        return lastDamage_;
    }
}
