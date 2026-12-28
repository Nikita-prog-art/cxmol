// The clipboard seam: one in-process copy that always works, plus an optional
// system backend a host installs. A fake backend here proves the direction of
// the seam (write-through on set, pull-in on refresh) without touching the OS
// clipboard, which a headless suite does not have.

#include <mol/host/clipboard.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    StringView viewOf(Buffer const& buffer) noexcept {
        return StringView(static_cast<const u8*>(buffer.data()), buffer.length());
    }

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

    cx::Clipboard& testClipboard() {
        static cx::Clipboard clipboard;
        return clipboard;
    }

    // Returns the seam to a known state: no backend, empty in-process copy.
    void resetClipboard() {
        testClipboard().install(nullptr, nullptr, nullptr);
        testClipboard().set(stl::StringView());

        systemText.reset();
        systemWriteCount = 0;
        systemReadCount = 0;
    }
}

STD_TEST_SUITE(HostClipboard) {
    STD_TEST(InProcessCopyIsKeptWithoutABackend) {
        resetClipboard();

        STD_INSIST(!testClipboard().hasBackend());
        STD_INSIST(testClipboard().empty());

        const u64 setsBase = testClipboard().sets();
        const u64 readsBase = testClipboard().systemReads();

        testClipboard().set(u8"hello");
        STD_INSIST(testClipboard().text() == u8"hello");
        STD_INSIST(!testClipboard().empty());
        STD_INSIST(testClipboard().sets() == setsBase + 1);

        // No backend: refresh is a documented no-op, not a failure of the seam.
        STD_INSIST(!testClipboard().refresh());
        STD_INSIST(testClipboard().text() == u8"hello");
        STD_INSIST(testClipboard().systemReads() == readsBase);
    }

    STD_TEST(LargeCopyIsNotTruncated) {
        resetClipboard();

        // Copies larger than the legacy 4 KiB inline size must survive whole,
        // including multi-byte UTF-8 at the end of the buffer.
        static const u32 base = cx::Clipboard::capacity;
        Buffer large;

        while (large.used() < static_cast<size_t>(base) * 32u) {
            large.append(u8"0123456789abcdef", 16);
        }
        large.append(u8"caf\u00E9", 5);

        testClipboard().set(viewOf(large));
        STD_INSIST(testClipboard().text().length() == large.used());
        STD_INSIST(testClipboard().text() == viewOf(large));
        STD_INSIST(!testClipboard().empty());

        testClipboard().install(&readThrough, &writeThrough, &owner);
        const u64 writesBase = testClipboard().systemWrites();
        testClipboard().set(viewOf(large));
        STD_INSIST(testClipboard().systemWrites() == writesBase + 1);
        STD_INSIST(systemText.used() == large.used());
        STD_INSIST(viewOf(systemText) == viewOf(large));

        // A large system copy is pulled in whole as well.
        large.append(u8"tail", 4);
        systemText.reset();
        systemText.append(viewOf(large).data(), large.used());
        const u64 readsBase = testClipboard().systemReads();
        STD_INSIST(testClipboard().refresh());
        STD_INSIST(testClipboard().systemReads() == readsBase + 1);
        STD_INSIST(testClipboard().text() == viewOf(large));
        STD_INSIST(testClipboard().text().length() == large.used());

        testClipboard().uninstall(&owner);
    }

    STD_TEST(SystemBackendWritesThroughAndRefreshes) {
        resetClipboard();
        testClipboard().install(&readThrough, &writeThrough, &owner);

        STD_INSIST(testClipboard().hasBackend());

        const u64 writesBase = testClipboard().systemWrites();
        const u64 readsBase = testClipboard().systemReads();

        testClipboard().set(u8"caf\u00E9");
        STD_INSIST(testClipboard().systemWrites() == writesBase + 1);
        STD_INSIST(systemWriteCount == 1);
        STD_INSIST(systemText.used() == 5);

        // The in-process copy is authoritative until a refresh pulls the system
        // copy in; then the system bytes win.
        STD_INSIST(testClipboard().text() == u8"caf\u00E9");
        STD_INSIST(!testClipboard().refresh()); // same bytes: nothing changed

        systemText.reset();
        systemText.append(u8"from system", 11);

        const u64 changedReadsBase = testClipboard().systemReads();

        STD_INSIST(testClipboard().refresh());
        STD_INSIST(testClipboard().systemReads() == changedReadsBase + 1);
        STD_INSIST(testClipboard().text() == u8"from system");

        // A failed (empty) system read leaves the in-process copy alone.
        systemText.reset();
        STD_INSIST(!testClipboard().refresh());
        STD_INSIST(testClipboard().text() == u8"from system");

        testClipboard().uninstall(&owner);
        STD_INSIST(!testClipboard().hasBackend());
    }

    STD_TEST(UninstallOnlyRemovesTheMatchingOwner) {
        resetClipboard();

        Owner first{1};
        Owner second{2};

        testClipboard().install(&readThrough, &writeThrough, &first);
        // A dying host must not remove its successor's backend.
        testClipboard().uninstall(&second);
        STD_INSIST(testClipboard().hasBackend());

        testClipboard().uninstall(&first);
        STD_INSIST(!testClipboard().hasBackend());

        resetClipboard();
    }
}
