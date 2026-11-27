// The clipboard seam: one in-process copy that always works, plus an optional
// system backend a host installs. A fake backend here proves the direction of
// the seam (write-through on set, pull-in on refresh) without touching the OS
// clipboard, which a headless suite does not have.

#include <mol/host/clipboard.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    // Fake system clipboard. One instance per process, like the real one.
    Buffer systemText;
    u32 systemWriteCount = 0;
    u32 systemReadCount = 0;

    struct Owner {
        u8 tag;
    };

    Owner owner{0};

    bool writeThrough(void* user, stl::StringView text) noexcept {
        (void)user;

        systemText.reset();
        systemText.append(text.data(), text.length());
        ++systemWriteCount;

        return true;
    }

    bool readThrough(void* user, Buffer& out) noexcept {
        (void)user;

        ++systemReadCount;

        if (systemText.used() == 0) {
            return false;
        }

        out.append(systemText.data(), systemText.used());

        return true;
    }

    // Returns the seam to a known state: no backend, empty in-process copy.
    void resetClipboard() {
        cx::clipboard().install(nullptr, nullptr, nullptr);
        cx::clipboard().set(stl::StringView());

        systemText.reset();
        systemWriteCount = 0;
        systemReadCount = 0;
    }
}

STD_TEST_SUITE(HostClipboard) {
    STD_TEST(InProcessCopyIsKeptWithoutABackend) {
        resetClipboard();

        STD_INSIST(!cx::clipboard().hasBackend());
        STD_INSIST(cx::clipboard().empty());

        const u64 setsBase = cx::clipboard().sets();
        const u64 readsBase = cx::clipboard().systemReads();

        cx::clipboard().set(u8"hello");
        STD_INSIST(cx::clipboard().text() == u8"hello");
        STD_INSIST(!cx::clipboard().empty());
        STD_INSIST(cx::clipboard().sets() == setsBase + 1);

        // No backend: refresh is a documented no-op, not a failure of the seam.
        STD_INSIST(!cx::clipboard().refresh());
        STD_INSIST(cx::clipboard().text() == u8"hello");
        STD_INSIST(cx::clipboard().systemReads() == readsBase);
    }

    STD_TEST(CopyTruncatesOnAClusterBoundary) {
        resetClipboard();

        // 4095 ASCII bytes + a two-byte cluster crosses the 4096-byte limit on
        // the lead byte; the stored copy stops before it.
        static const u32 capacity = cx::Clipboard::capacity;
        u8 text[capacity + 1];

        for (u32 i = 0; i < capacity - 1; ++i) {
            text[i] = u8'a';
        }
        text[capacity - 1] = static_cast<u8>(0xC3);
        text[capacity] = static_cast<u8>(0xA9);

        cx::clipboard().set(stl::StringView(text, sizeof(text)));

        STD_INSIST(cx::clipboard().text().length() == capacity - 1);
        STD_INSIST(cx::clipboard().text().back() == u8'a');

        // ASCII beyond the capacity is simply cut to the capacity.
        u8 ascii[capacity + 16];

        for (u32 i = 0; i < sizeof(ascii); ++i) {
            ascii[i] = u8'b';
        }

        cx::clipboard().set(stl::StringView(ascii, sizeof(ascii)));
        STD_INSIST(cx::clipboard().text().length() == capacity);
    }

    STD_TEST(SystemBackendWritesThroughAndRefreshes) {
        resetClipboard();
        cx::clipboard().install(&readThrough, &writeThrough, &owner);

        STD_INSIST(cx::clipboard().hasBackend());

        const u64 writesBase = cx::clipboard().systemWrites();
        const u64 readsBase = cx::clipboard().systemReads();

        cx::clipboard().set(u8"caf\u00E9");
        STD_INSIST(cx::clipboard().systemWrites() == writesBase + 1);
        STD_INSIST(systemWriteCount == 1);
        STD_INSIST(systemText.used() == 5);

        // The in-process copy is authoritative until a refresh pulls the system
        // copy in; then the system bytes win.
        STD_INSIST(cx::clipboard().text() == u8"caf\u00E9");
        STD_INSIST(!cx::clipboard().refresh());  // same bytes: nothing changed

        systemText.reset();
        systemText.append(u8"from system", 11);

        const u64 changedReadsBase = cx::clipboard().systemReads();

        STD_INSIST(cx::clipboard().refresh());
        STD_INSIST(cx::clipboard().systemReads() == changedReadsBase + 1);
        STD_INSIST(cx::clipboard().text() == u8"from system");

        // A failed (empty) system read leaves the in-process copy alone.
        systemText.reset();
        STD_INSIST(!cx::clipboard().refresh());
        STD_INSIST(cx::clipboard().text() == u8"from system");

        cx::clipboard().uninstall(&owner);
        STD_INSIST(!cx::clipboard().hasBackend());
    }

    STD_TEST(UninstallOnlyRemovesTheMatchingOwner) {
        resetClipboard();

        Owner first{1};
        Owner second{2};

        cx::clipboard().install(&readThrough, &writeThrough, &first);
        // A dying host must not remove its successor's backend.
        cx::clipboard().uninstall(&second);
        STD_INSIST(cx::clipboard().hasBackend());

        cx::clipboard().uninstall(&first);
        STD_INSIST(!cx::clipboard().hasBackend());

        resetClipboard();
    }
}
