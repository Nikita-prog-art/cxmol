#pragma once

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // The process-wide clipboard seam: one fixed in-process copy every view can
    // reach, because a View has no host pointer (the same shape as the theme and
    // the text backend in mol/bricks). It always works — headless tests, an
    // offline host — and never allocates on a pasting frame.
    //
    // A host that owns a system clipboard installs a backend on construction and
    // uninstalls it on destruction: `set()` writes through to the system copy
    // and `refresh()` pulls the system copy in before a paste, so text can cross
    // applications. Without a backend both calls are in-process only. Failures
    // never lose the in-process copy: the seam stays usable when the OS refuses
    // (no clipboard owner under WSL, for example).
    //
    // The stored bytes are clamped to `capacity` on an editing-cluster boundary,
    // exactly like String's value buffer, so a paste can never insert half a
    // code point.
    class Clipboard {
    public:
        static constexpr u32 capacity = 4096;

        // System clipboard hooks. `user` is the host's opaque pointer (a window
        // handle, ...) and is never dereferenced by the seam.
        using ReadFn = bool (*)(void* user, stl::Buffer& out) noexcept;
        using WriteFn = bool (*)(void* user, stl::StringView text) noexcept;

        // Replaces the in-process copy (cluster-safe truncation) and writes it
        // through to the installed backend, if any.
        void set(stl::StringView text);

        // The in-process copy. Never null; empty before the first set().
        stl::StringView text() const noexcept;

        bool empty() const noexcept;

        // Replaces the in-process copy with the system clipboard when a backend
        // is installed and the read succeeds. Returns whether it changed: false
        // without a backend, and false when the system copy is unchanged. A
        // failed or empty read leaves the in-process copy alone.
        bool refresh();

        void install(ReadFn read, WriteFn write, void* user) noexcept;

        // Removes the backend installed by `user`. A different owner is a no-op,
        // so a dying host never removes its successor's backend.
        void uninstall(void* user) noexcept;

        bool hasBackend() const noexcept;

        // Counters for gates: every set(), every successful system read/write.
        u64 sets() const noexcept;
        u64 systemReads() const noexcept;
        u64 systemWrites() const noexcept;

    private:
        u8 data_[capacity]{};
        u32 length_ = 0;
        ReadFn read_ = nullptr;
        WriteFn write_ = nullptr;
        void* user_ = nullptr;
        u64 sets_ = 0;
        u64 systemReads_ = 0;
        u64 systemWrites_ = 0;
    };

    // The one clipboard. Never null, never reallocated.
    Clipboard& clipboard() noexcept;
}
