#include <mol/host/embed.h>

#include <mol/time/clock.h>

#include <chrono>
#include <cstring>

namespace cx {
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

    bool EmbedHost::pushEvent(Event const& event) noexcept {
        {
            std::lock_guard<std::mutex> lock(mutex_);

            if (count_ == maxQueuedEvents) {
                ++droppedEvents_;

                return false;
            }

            queue_[(head_ + count_) % maxQueuedEvents] = event;
            ++count_;
        }

        ready_.notify_one();

        return true;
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
