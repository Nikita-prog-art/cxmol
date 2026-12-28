#include <mol/host/clipboard.h>

namespace cx {
    void Clipboard::set(stl::StringView text) {
        stl::Buffer next;

        if (!text.empty()) {
            next.append(text.data(), text.length());
        }
        data_.xchg(next);

        ++sets_;

        if (write_ != nullptr && write_(user_, this->text())) {
            ++systemWrites_;
        }
    }

    stl::StringView Clipboard::text() const noexcept {
        return stl::StringView(static_cast<const u8*>(data_.data()), data_.length());
    }

    bool Clipboard::empty() const noexcept {
        return data_.empty();
    }

    bool Clipboard::refresh() {
        if (read_ == nullptr) {
            return false;
        }

        stl::Buffer incoming;

        if (!read_(user_, incoming)) {
            return false;
        }

        const stl::StringView text(incoming);

        if (text.empty()) {
            return false;
        }

        ++systemReads_;

        if (text == this->text()) {
            return false;
        }

        stl::Buffer next;
        next.append(text.data(), text.length());
        data_.xchg(next);
        return true;
    }

    void Clipboard::install(ReadFn read, WriteFn write, void* user) noexcept {
        read_ = read;
        write_ = write;
        user_ = user;
    }

    void Clipboard::uninstall(void* user) noexcept {
        if (user_ != user) {
            return;
        }

        read_ = nullptr;
        write_ = nullptr;
        user_ = nullptr;
    }

    bool Clipboard::hasBackend() const noexcept {
        return read_ != nullptr || write_ != nullptr;
    }

    u64 Clipboard::sets() const noexcept {
        return sets_;
    }

    u64 Clipboard::systemReads() const noexcept {
        return systemReads_;
    }

    u64 Clipboard::systemWrites() const noexcept {
        return systemWrites_;
    }
}
