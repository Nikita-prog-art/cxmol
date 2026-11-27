#include <mol/host/clipboard.h>

#include <mol/text/text.h>

namespace cx {
    namespace {
        // Process-wide state created before any view paints, like the bricks'
        // theme/backend globals: no function-local static guard on the paste
        // path.
        Clipboard activeClipboard;

        // Largest editing-cluster boundary at or before `limit`, so the stored
        // copy never ends inside a code point or between a base and its marks.
        u32 clusterFloor(stl::StringView text, u32 limit) noexcept {
            if (limit >= text.length()) {
                return static_cast<u32>(text.length());
            }

            u32 boundary = 0;

            for (u32 next = cx::nextClusterBoundary(text, 0); next != 0 && next <= limit; next = cx::nextClusterBoundary(text, next)) {
                boundary = next;

                if (next == limit) {
                    break;
                }
            }

            return boundary;
        }
    }

    void Clipboard::set(stl::StringView text) {
        const u32 stored = clusterFloor(text, capacity);

        for (u32 i = 0; i < stored; ++i) {
            data_[i] = text[i];
        }

        length_ = stored;
        ++sets_;

        if (write_ != nullptr && write_(user_, stl::StringView(data_, length_))) {
            ++systemWrites_;
        }
    }

    stl::StringView Clipboard::text() const noexcept {
        return stl::StringView(data_, length_);
    }

    bool Clipboard::empty() const noexcept {
        return length_ == 0;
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

        if (text == stl::StringView(data_, length_)) {
            return false;
        }

        const u32 stored = clusterFloor(text, capacity);

        for (u32 i = 0; i < stored; ++i) {
            data_[i] = text[i];
        }

        length_ = stored;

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

    Clipboard& clipboard() noexcept {
        return activeClipboard;
    }
}
