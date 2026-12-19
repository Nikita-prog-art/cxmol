// The M1 todo app: the `todo.view.tree` component tree (a title, an input with
// a submit action, an Add button and a virtualized list with a toggle and a
// delete button per row) driven by the real view/paint/raster/host stack.
//
// Mode selection:
//   ./todo              interactive window: the native Win32 host on Windows,
//                       SDL3 elsewhere; when no window can be created the
//                       headless self-check runs instead;
//   ./todo --headless   always the headless self-check, no display needed;
//   ./todo --bench      the 10k-row scroll benchmark (2560x1440, no window);
//   ./todo --theme=K    K is `light` (default) or `dark`; applies to every mode;
//   ./todo --inspector  arrange the default scene and print its view-tree dump
//                       (no window needed), then exit 0; combines with
//                       --headless and --theme;
//   ./todo --win32-idle run the headless script through a real hidden Win32
//                       window (Windows target only) and print one gate line;
//                       with --gl the frames go through the host's windowed WGL
//                       surface (renderer=win32+gl);
//   ./todo --uia-provider
//                       publish the scene through the Win32 UIA provider and
//                       wait for an *external* client process to attach by pid
//                       (Windows target only; dev/uia.sh runs app/uia_client),
//                       applying its focus/value/invoke requests and a scripted
//                       focus/name/enabled/structure sequence;
//   ./todo --win32-shot=<path>
//                       present one frame through the Win32 host and write the
//                       client area as a BMP to the Windows path <path>
//                       (Windows target only); --gl renders through WGL and
//                       reads the GL back buffer before SwapBuffers;
//   ./todo --live-idle  Linux/WSLg only: a real, visible SDL3 window (never the
//                       offscreen driver) renders the todo scene through
//                       GlRenderer, swaps real frames, reads the GL back buffer
//                       back, writes a BMP with --live-shot=<path>, then idles
//                       for 6 s and reports zero idle frames/actions/allocations/
//                       swaps. dev/live.sh samples /proc/<pid>/stat across that
//                       window and prints the CPU percentage;
//   ./todo --atspi      serve the arranged scene on the accessibility bus and
//                       then verify it with a real libatspi client (needs a
//                       session bus; dev/atspi.sh runs it under dbus-run-session).
//
// The self-check drives one `cx::HeadlessHost`: it focuses the input, types a
// phrase through Key events, submits with Enter, clicks Add (the draft is
// already cleared, so this must not add a second row), toggles and deletes the
// row through its buttons, asserts the frame/action/pool counters and prints one
// machine-readable summary line. Any gate violation prints a message and exits
// non-zero.
//
// The benchmark builds the same tree with 10 000 deterministic rows and times
// `handle -> arrange -> paint -> rasterize` per scroll step, excluding present.
// It flushes one summary line and exits non-zero when p95 exceeds the M1 gate
// (4000 us) or the row-view pool exceeds the visible window + 2.

#include <cstdlib>
#include <cstring>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <app/todo/todo_bench.h>
#include <app/todo/todo_gl.h>
#include <app/todo/todo_vk.h>
#include <mol/a11y/a11y.h>

#include <app/todo/todo_harness.h>

#include <mol/bricks/theme.h>
#include <mol/gl/budget.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#include <mol/host/sdl3.h>

#if defined(_WIN32)
#include <mol/host/win32.h>
#include <objbase.h>
#include <windows.h>
#include <wchar.h>
#endif
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/dwrite/dwrite.h>
#include <mol/text/pango/pango.h>
#include <mol/text/sdl_ttf/ttf.h>
#include <mol/time/clock.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>

#include <stdio.h>

#if defined(CX_WITH_ATSPI) && defined(CX_WITH_ATSPI_CLIENT) && __has_include(<atspi/atspi.h>)
    #define CX_TODO_ATSPI 1

    #include <atspi/atspi.h>
    #include <dbus/dbus.h>

    #include <mol/a11y/atspi.h>
    #include <mol/a11y/atspi_cache.h>

    #include <unistd.h>

    // The wire numbers the provider sends are the ones this libatspi build
    // expects; a shifted enum would otherwise only show up as a wrong role.
    static_assert(static_cast<unsigned>(cx::AtspiRole::Frame) == static_cast<unsigned>(ATSPI_ROLE_FRAME));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Button) == static_cast<unsigned>(ATSPI_ROLE_BUTTON));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Entry) == static_cast<unsigned>(ATSPI_ROLE_ENTRY));
    static_assert(static_cast<unsigned>(cx::AtspiRole::List) == static_cast<unsigned>(ATSPI_ROLE_LIST));
    static_assert(static_cast<unsigned>(cx::AtspiRole::ListItem) == static_cast<unsigned>(ATSPI_ROLE_LIST_ITEM));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Label) == static_cast<unsigned>(ATSPI_ROLE_LABEL));
    static_assert(static_cast<unsigned>(cx::AtspiRole::ScrollPane) == static_cast<unsigned>(ATSPI_ROLE_SCROLL_PANE));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Panel) == static_cast<unsigned>(ATSPI_ROLE_PANEL));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Application) == static_cast<unsigned>(ATSPI_ROLE_APPLICATION));
    static_assert(static_cast<unsigned>(cx::AtspiRole::Unknown) == static_cast<unsigned>(ATSPI_ROLE_UNKNOWN));
    static_assert(static_cast<unsigned>(cx::AtspiState::Focused) == (1u << ATSPI_STATE_FOCUSED));
    static_assert(static_cast<unsigned>(cx::AtspiState::Editable) == (1u << ATSPI_STATE_EDITABLE));
    static_assert(static_cast<unsigned>(cx::AtspiState::Focusable) == (1u << ATSPI_STATE_FOCUSABLE));
#endif

namespace {
    constexpr u64 selfCheckIdleMicros = 5000;

    bool containsText(const stl::Buffer& dump, stl::StringView text) {
        return stl::StringView(dump).search(text) != nullptr;
    }

#if !defined(_WIN32)
    void putLittleU16(u8* out, u16 value) noexcept {
        out[0] = static_cast<u8>(value & 0xffu);
        out[1] = static_cast<u8>((value >> 8) & 0xffu);
    }

    void putLittleU32(u8* out, u32 value) noexcept {
        out[0] = static_cast<u8>(value & 0xffu);
        out[1] = static_cast<u8>((value >> 8) & 0xffu);
        out[2] = static_cast<u8>((value >> 16) & 0xffu);
        out[3] = static_cast<u8>((value >> 24) & 0xffu);
    }

    // The capture artifact for --live-idle: the same self-contained 24-bit
    // bottom-up BI_RGB BMP as Win32Host::writeBmp, over POSIX file I/O. Alpha is
    // dropped; a partial file is removed. A gate helper, not the frame path.
    bool writeBmpFile(stl::StringView path, cx::Canvas const& canvas) noexcept {
        if (path.empty() || canvas.empty()) {
            return false;
        }

        stl::Buffer name(path);
        FILE* file = fopen(reinterpret_cast<char const*>(name.cStr()), "wb");

        if (file == nullptr) {
            return false;
        }

        const i32 width = canvas.width;
        const i32 height = canvas.height;
        const u32 unaligned = static_cast<u32>(width) * 3u;
        const u32 stride = (unaligned + 3u) & ~3u;
        const u32 imageBytes = stride * static_cast<u32>(height);
        u8 header[54] = {};

        header[0] = static_cast<u8>('B');
        header[1] = static_cast<u8>('M');
        putLittleU32(header + 2, 54u + imageBytes);
        putLittleU32(header + 10, 54u);
        putLittleU32(header + 14, 40u);
        putLittleU32(header + 18, static_cast<u32>(width));
        putLittleU32(header + 22, static_cast<u32>(height));  // positive: bottom-up
        putLittleU16(header + 26, 1u);
        putLittleU16(header + 28, 24u);
        putLittleU32(header + 34, imageBytes);
        putLittleU32(header + 38, 2835u);  // 72 dpi
        putLittleU32(header + 42, 2835u);

        bool ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
        stl::Buffer row;

        row.zero(stride);

        for (i32 y = height - 1; ok && y >= 0; --y) {
            u8* out = static_cast<u8*>(row.mutData());
            const u8* src = canvas.row(y);

            for (i32 x = 0; x < width; ++x) {
                out[static_cast<size_t>(x) * 3u + 0u] = src[2];
                out[static_cast<size_t>(x) * 3u + 1u] = src[1];
                out[static_cast<size_t>(x) * 3u + 2u] = src[0];
                src += 4;
            }

            ok = fwrite(out, 1, stride, file) == stride;
        }

        if (fclose(file) != 0) {
            ok = false;
        }
        if (!ok) {
            remove(reinterpret_cast<char const*>(name.cStr()));
        }

        return ok;
    }
#endif

    // Same idle preconditions as app/counter: a vacuously idle host (work
    // already latched) would measure that work, not the idle path.
    bool idlePreconditionsHold(cx::ViewRoot& root) {
        return !root.frameNeeded() && !root.dirty() && root.frame().pending() == 0u && root.frame().nextDeadline() == cx::foreverUs;
    }

    void printHeadlessSummary(u32 rows, u32 deleted, u64 focusFrames, u64 typeFrames, u64 submitFrames, u64 addFrames, u64 toggleFrames, u64 deleteFrames, u64 poolAllocDelta, u64 idleFrames, u64 idleActions, u64 idlePoolAllocDelta) {
        printf(
            "todo headless ok rows=%u deleted=%u focus_frames=%llu type_frames=%llu submit_frames=%llu add_frames=%llu toggle_frames=%llu "
            "delete_frames=%llu pool_alloc_delta=%llu idle_frames=%llu idle_actions=%llu idle_pool_alloc_delta=%llu\n",
            rows,
            deleted,
            static_cast<unsigned long long>(focusFrames),
            static_cast<unsigned long long>(typeFrames),
            static_cast<unsigned long long>(submitFrames),
            static_cast<unsigned long long>(addFrames),
            static_cast<unsigned long long>(toggleFrames),
            static_cast<unsigned long long>(deleteFrames),
            static_cast<unsigned long long>(poolAllocDelta),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idlePoolAllocDelta)
        );
    }

    bool withinInteractionBudget(u64 frames) {
        return frames >= 1u && frames <= 2u;
    }

    // `--inspector`: build the default todo scene, settle it through the
    // window-less harness (arrange + paint, no host window, no display) and
    // print the inspector dump of the arranged tree. Exits 0 after the dump.
    int runInspector(TodoPresentation const& presentation) {
        TodoHarness harness(todoDefaultWindow, TodoModel::defaultItemCapacity, &presentation);

        stl::Buffer dump;
        cx::dumpViewTree(harness.app(), dump);

        if (dump.length() != 0u) {
            fwrite(dump.data(), 1, dump.length(), stdout);
        }

        return 0;
    }

    int runA11y(TodoPresentation const& presentation) {
        TodoHarness harness(todoDefaultWindow, TodoModel::defaultItemCapacity, &presentation);

        stl::Buffer dump;
        cx::dumpA11yTree(harness.app(), dump);

        if (dump.length() != 0u) {
            fwrite(dump.data(), 1, dump.length(), stdout);
        }

        return 0;
    }

#if defined(CX_TODO_ATSPI)
    char const* const atspiAppName = "cxmol todo";

    bool viewInTree(cx::View const& root, cx::View const* target) {
        if (&root == target) {
            return true;
        }

        for (size_t i = 0; i < root.childCount(); ++i) {
            cx::View* child = root.child(i);

            if (child != nullptr && viewInTree(*child, target)) {
                return true;
            }
        }

        return false;
    }

    bool atspiRoleIs(AtspiAccessible* accessible, AtspiRole role) {
        return atspi_accessible_get_role(accessible, nullptr) == role;
    }

    bool atspiNameIs(AtspiAccessible* accessible, char const* expected) {
        gchar* name = atspi_accessible_get_name(accessible, nullptr);
        const bool same = name != nullptr && strcmp(name, expected) == 0;

        g_free(name);

        return same;
    }

    bool atspiCheckRole(AtspiAccessible* accessible, AtspiRole expected, char const* what) {
        const AtspiRole role = atspi_accessible_get_role(accessible, nullptr);

        if (role != expected) {
            fprintf(stderr, "todo: atspi: %s: role %d, want %d\n", what, (int)role, (int)expected);

            return false;
        }

        gchar* name = atspi_accessible_get_role_name(accessible, nullptr);
        gchar* canonical = atspi_role_get_name(expected);
        const bool same = name != nullptr && canonical != nullptr && strcmp(name, canonical) == 0;

        if (!same) {
            fprintf(stderr, "todo: atspi: %s: role name \"%s\", atspi_role_get_name says \"%s\"\n", what, name != nullptr ? name : "(null)", canonical != nullptr ? canonical : "(null)");
        }

        g_free(name);
        g_free(canonical);

        return same;
    }

    // Returns a new reference or null. The recursive calls own their children
    // and release them on the way out.
    AtspiAccessible* atspiFind(AtspiAccessible* root, char const* name, AtspiRole role, int depth) {
        if (root == nullptr || depth > 24) {
            return nullptr;
        }

        if (atspiRoleIs(root, role) && (name == nullptr || atspiNameIs(root, name))) {
            return static_cast<AtspiAccessible*>(g_object_ref(root));
        }

        const gint count = atspi_accessible_get_child_count(root, nullptr);

        for (gint i = 0; i < count; ++i) {
            AtspiAccessible* child = atspi_accessible_get_child_at_index(root, i, nullptr);

            if (child == nullptr) {
                continue;
            }

            AtspiAccessible* found = atspiFind(child, name, role, depth + 1);

            g_object_unref(child);

            if (found != nullptr) {
                return found;
            }
        }

        return nullptr;
    }

    // The desktop child registered by this process. The registry adds it on
    // Embed, so a client that starts in the same tick has to wait a moment.
    AtspiAccessible* atspiWaitForAppRoot(AtspiAccessible* desktop) {
        for (int attempt = 0; attempt < 500; ++attempt) {
            const gint count = atspi_accessible_get_child_count(desktop, nullptr);

            for (gint i = 0; i < count; ++i) {
                AtspiAccessible* child = atspi_accessible_get_child_at_index(desktop, i, nullptr);

                if (child == nullptr) {
                    continue;
                }

                if (atspiNameIs(child, atspiAppName)) {
                    return child;
                }

                g_object_unref(child);
            }

            usleep(2000);
        }

        return nullptr;
    }

    // ---- live AT-SPI client: scripted events ----------------------------

    // Counters filled from the libatspi event listener; the gate asserts each
    // one, so a provider that serves properties but never emits signals fails
    // instead of silently passing.
    struct AtspiEvents {
        int focusGained = 0;
        int focusLost = 0;
        int nameChanged = 0;
        int valueChanged = 0;
        int textInserted = 0;
        int textDeleted = 0;
        int childrenAdded = 0;
        int childrenRemoved = 0;
        int enabled = 0;
        int disabled = 0;
        // B18 channels: the span of each TextChanged and the caret/selection
        // payload of TextCaretMoved/TextSelectionChanged, in characters.
        int caretMoved = 0;
        int selectionChanged = 0;
        int lastInsertStart = -1;
        int lastInsertLength = -1;
        int lastDeleteStart = -1;
        int lastDeleteLength = -1;
        int lastCaret = -1;
        int lastSelectionStart = -1;
        int lastSelectionEnd = -1;
        char lastName[128]{};
        char lastValue[128]{};
        char lastText[128]{};
    };

    void copyEventString(char* out, size_t capacity, const GValue* value) {
        out[0] = '\0';

        if (value != nullptr && G_VALUE_HOLDS_STRING(value)) {
            char const* text = g_value_get_string(value);

            if (text != nullptr) {
                snprintf(out, capacity, "%s", text);
            }
        }
    }

    void onAtspiEvent(AtspiEvent* event, void* data) {
        auto* events = static_cast<AtspiEvents*>(data);

        if (event == nullptr || event->type == nullptr) {
            return;
        }

        if (strstr(event->type, "state-changed:focused") != nullptr) {
            if (event->detail1 != 0) {
                ++events->focusGained;
            } else {
                ++events->focusLost;
            }
        } else if (strstr(event->type, "state-changed:enabled") != nullptr) {
            if (event->detail1 != 0) {
                ++events->enabled;
            } else {
                ++events->disabled;
            }
        } else if (strstr(event->type, "property-change:accessible-name") != nullptr) {
            ++events->nameChanged;
            copyEventString(events->lastName, sizeof(events->lastName), &event->any_data);
        } else if (strstr(event->type, "property-change:accessible-value") != nullptr) {
            ++events->valueChanged;
            copyEventString(events->lastValue, sizeof(events->lastValue), &event->any_data);
        } else if (strstr(event->type, "text-changed:delete") != nullptr) {
            ++events->textDeleted;
            events->lastDeleteStart = event->detail1;
            events->lastDeleteLength = event->detail2;
            copyEventString(events->lastText, sizeof(events->lastText), &event->any_data);
        } else if (strstr(event->type, "text-caret-moved") != nullptr) {
            ++events->caretMoved;
            events->lastCaret = event->detail1;
        } else if (strstr(event->type, "text-selection-changed") != nullptr) {
            ++events->selectionChanged;
            events->lastSelectionStart = event->detail1;
            events->lastSelectionEnd = event->detail2;
        } else if (strstr(event->type, "text-changed") != nullptr) {
            ++events->textInserted;
            events->lastInsertStart = event->detail1;
            events->lastInsertLength = event->detail2;
            copyEventString(events->lastText, sizeof(events->lastText), &event->any_data);
        } else if (strstr(event->type, "children-changed:add") != nullptr) {
            ++events->childrenAdded;
        } else if (strstr(event->type, "children-changed:remove") != nullptr) {
            ++events->childrenRemoved;
        }
    }

    // libatspi dispatches signals through the GLib main context of its dbus-glib
    // connection; the gate has no main loop, so it iterates the default context
    // until the expected event arrives (bounded, no indefinite wait).
    bool pumpAtspiEvents() {
        bool dispatched = false;

        while (g_main_context_iteration(nullptr, FALSE)) {
            dispatched = true;
        }

        return dispatched;
    }

    template<typename Predicate>
    bool waitForAtspi(Predicate predicate, int attempts = 750) {
        for (int attempt = 0; attempt < attempts; ++attempt) {
            pumpAtspiEvents();

            if (predicate()) {
                return true;
            }

            usleep(2000);
        }

        return false;
    }

    // The provider never touches the tree from a client thread: it queues the
    // target view and the app loop validates it and performs the action. This is
    // the whole write path for GrabFocus/SetTextContents/DoAction.
    void drainAtspiRequests(cx::AtspiProvider& provider, TodoApp& app, TodoHarness& harness) {
        cx::View const* target = nullptr;

        while (provider.takeAction(target)) {
            if (target != nullptr && viewInTree(app, target) && stl::StringView(target->viewKind()) == u8"button") {
                harness.click(harness.scene().screenCenter(target));
            }
        }

        while (provider.takeFocus(target)) {
            if (target != nullptr && viewInTree(app, target)) {
                const_cast<cx::View*>(target)->focus();
            }
        }

        stl::Buffer text;
        cx::A11yTextEdit edit;

        while (provider.takeEdit(target, edit, text)) {
            if (target != nullptr && viewInTree(app, target)) {
                cx::View* view = const_cast<cx::View*>(target);
                const cx::StringView value(static_cast<const u8*>(text.data()), text.length());

                switch (edit.kind) {
                    case cx::A11yTextEditKind::SetValue:
                        view->a11ySetValue(value);
                        break;
                    case cx::A11yTextEditKind::Insert:
                        view->a11yInsertText(edit.start, value);
                        break;
                    case cx::A11yTextEditKind::Delete:
                        view->a11yDeleteText(edit.start, edit.end);
                        break;
                    case cx::A11yTextEditKind::SetCaret:
                        view->a11ySetCaretOffset(edit.start);
                        break;
                    case cx::A11yTextEditKind::SetSelection:
                        view->a11ySetSelection(edit.start, edit.end);
                        break;
                }
            }
        }
    }

    // Owns every libatspi reference the run takes, so a failed assertion can
    // simply return without forgetting an unref.
    struct AtspiRefs {
        AtspiAccessible* desktop = nullptr;
        AtspiAccessible* appRoot = nullptr;
        AtspiAccessible* frame = nullptr;
        AtspiAccessible* entry = nullptr;
        AtspiEventListener* listener = nullptr;

        ~AtspiRefs() {
            if (listener != nullptr) {
                g_object_unref(listener);
            }
            if (entry != nullptr) {
                g_object_unref(entry);
            }
            if (frame != nullptr) {
                g_object_unref(frame);
            }
            if (appRoot != nullptr) {
                g_object_unref(appRoot);
            }
            if (desktop != nullptr) {
                g_object_unref(desktop);
            }
        }
    };

    bool atspiStateIs(AtspiAccessible* accessible, AtspiStateType state, bool expected) {
        // Drop the client cache so the assertion reads the provider's GetState,
        // not just the cached bits a StateChanged event already updated.
        atspi_accessible_clear_cache(accessible);

        AtspiStateSet* states = atspi_accessible_get_state_set(accessible);
        const bool has = states != nullptr && atspi_state_set_contains(states, state);

        if (states != nullptr) {
            g_object_unref(states);
        }

        return has == expected;
    }

    bool atspiReadText(AtspiAccessible* accessible, gint& count, char* out, size_t capacity) {
        AtspiText* text = atspi_accessible_get_text(accessible);

        if (text == nullptr) {
            return false;
        }

        count = atspi_text_get_character_count(text, nullptr);
        gchar* value = atspi_text_get_text(text, 0, count, nullptr);
        const bool read = value != nullptr;

        if (value != nullptr) {
            snprintf(out, capacity, "%s", value);
            g_free(value);
        }

        g_object_unref(text);

        return read;
    }

    // ---- live AT-SPI client: the application cache ----------------------
    //
    // libatspi pulls org.a11y.atspi.Cache.GetItems once per application and
    // then answers names/roles/states/children from it; its event-listener API
    // does not expose the cache signals, so the gate opens a second, plain
    // libdbus connection to the same private bus. That connection is a real
    // client of the provider's cache object (its own match rules, its own
    // calls) and it observes AddAccessible/RemoveAccessible unmodified.
    //
    // The item signature is the current at-spi2-core one, the 2015 "ii" form:
    // reference, application, parent, index in parent, child count, interfaces,
    // name, role, description, states. Qt still sends the old "a(so)" form.

    constexpr char const* atspiCacheObjectPath = "/org/a11y/atspi/cache";
    constexpr char const* atspiCacheInterface = "org.a11y.atspi.Cache";
    constexpr char const* atspiAccessibleInterface = "org.a11y.atspi.Accessible";
    constexpr char const* atspiCacheItemSignature = "((so)(so)(so)iiassusau)";

    struct AtspiRawRef {
        char bus[96]{};
        char path[96]{};
    };

    struct AtspiRawItem {
        AtspiRawRef ref{};
        AtspiRawRef app{};
        AtspiRawRef parent{};
        int indexInParent = -1;
        int childCount = -1;
        char name[128]{};
        unsigned role = 0;
        unsigned interfaces = 0;
        unsigned stateWords = 0;
        unsigned states[2]{};
    };

    // Fixed capacity: the provider's own cache bound, so a full snapshot fits.
    struct AtspiRawCache {
        AtspiRawItem items[cx::atspiCacheMaxItems]{};
        unsigned count = 0;
    };

    bool atspiReadRef(DBusMessageIter* iter, AtspiRawRef& ref) {
        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_STRUCT) {
            return false;
        }

        DBusMessageIter structure;
        dbus_message_iter_recurse(iter, &structure);

        char const* bus = nullptr;
        dbus_message_iter_get_basic(&structure, &bus);

        if (!dbus_message_iter_next(&structure)) {
            return false;
        }

        char const* path = nullptr;
        dbus_message_iter_get_basic(&structure, &path);
        snprintf(ref.bus, sizeof(ref.bus), "%s", bus != nullptr ? bus : "");
        snprintf(ref.path, sizeof(ref.path), "%s", path != nullptr ? path : "");

        return true;
    }

    unsigned atspiInterfaceBit(char const* name) {
        if (strcmp(name, "org.a11y.atspi.Accessible") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::Accessible);
        }
        if (strcmp(name, "org.a11y.atspi.Component") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::Component);
        }
        if (strcmp(name, "org.a11y.atspi.Action") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::Action);
        }
        if (strcmp(name, "org.a11y.atspi.Text") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::Text);
        }
        if (strcmp(name, "org.a11y.atspi.EditableText") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::EditableText);
        }
        if (strcmp(name, "org.a11y.atspi.Application") == 0) {
            return static_cast<unsigned>(cx::AtspiInterfaces::Application);
        }

        return 0u;
    }

    bool atspiReadRawItem(DBusMessageIter* iter, AtspiRawItem& item) {
        DBusMessageIter structure;

        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_STRUCT) {
            return false;
        }

        dbus_message_iter_recurse(iter, &structure);

        if (!atspiReadRef(&structure, item.ref) || !dbus_message_iter_next(&structure) || !atspiReadRef(&structure, item.app)
            || !dbus_message_iter_next(&structure) || !atspiReadRef(&structure, item.parent)) {
            return false;
        }

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_INT32) {
            return false;
        }

        dbus_int32_t index = 0;
        dbus_message_iter_get_basic(&structure, &index);
        item.indexInParent = index;

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_INT32) {
            return false;
        }

        dbus_int32_t children = 0;
        dbus_message_iter_get_basic(&structure, &children);
        item.childCount = children;

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_ARRAY) {
            return false;
        }

        DBusMessageIter array;
        dbus_message_iter_recurse(&structure, &array);

        while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_STRING) {
            char const* name = nullptr;
            dbus_message_iter_get_basic(&array, &name);
            item.interfaces |= atspiInterfaceBit(name != nullptr ? name : "");
            dbus_message_iter_next(&array);
        }

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_STRING) {
            return false;
        }

        char const* name = nullptr;
        dbus_message_iter_get_basic(&structure, &name);
        snprintf(item.name, sizeof(item.name), "%s", name != nullptr ? name : "");

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_UINT32) {
            return false;
        }

        dbus_uint32_t role = 0;
        dbus_message_iter_get_basic(&structure, &role);
        item.role = role;

        // Description: always empty here, but the field is part of the item.
        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_STRING) {
            return false;
        }

        if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_ARRAY) {
            return false;
        }

        dbus_message_iter_recurse(&structure, &array);

        while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_UINT32 && item.stateWords < 2u) {
            dbus_uint32_t word = 0;
            dbus_message_iter_get_basic(&array, &word);
            item.states[item.stateWords++] = word;
            dbus_message_iter_next(&array);
        }

        return true;
    }

    bool atspiParseCache(DBusMessage* reply, AtspiRawCache& out) {
        out.count = 0;

        if (strcmp(dbus_message_get_signature(reply), "a((so)(so)(so)iiassusau)") != 0) {
            return false;
        }

        DBusMessageIter iter;
        DBusMessageIter array;

        if (!dbus_message_iter_init(reply, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) {
            return false;
        }

        dbus_message_iter_recurse(&iter, &array);

        while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_STRUCT) {
            if (out.count >= cx::atspiCacheMaxItems) {
                return false;
            }

            if (!atspiReadRawItem(&array, out.items[out.count])) {
                return false;
            }

            ++out.count;
            dbus_message_iter_next(&array);
        }

        return true;
    }

    bool atspiSameCache(AtspiRawCache const& left, AtspiRawCache const& right) {
        if (left.count != right.count) {
            return false;
        }

        for (unsigned i = 0; i < left.count; ++i) {
            const AtspiRawItem& a = left.items[i];
            const AtspiRawItem& b = right.items[i];

            if (strcmp(a.ref.path, b.ref.path) != 0 || strcmp(a.name, b.name) != 0 || a.role != b.role || a.indexInParent != b.indexInParent
                || a.childCount != b.childCount || a.interfaces != b.interfaces || a.stateWords != b.stateWords
                || strcmp(a.parent.path, b.parent.path) != 0) {
                return false;
            }
        }

        return true;
    }

    // Structural equality (no states): after a row is deleted the entry may
    // have gained focus, which is a state, not a structure, change.
    bool atspiSameCacheShape(AtspiRawCache const& left, AtspiRawCache const& right) {
        if (left.count != right.count) {
            return false;
        }

        for (unsigned i = 0; i < left.count; ++i) {
            const AtspiRawItem& a = left.items[i];
            const AtspiRawItem& b = right.items[i];

            if (strcmp(a.ref.path, b.ref.path) != 0 || strcmp(a.name, b.name) != 0 || a.role != b.role || a.indexInParent != b.indexInParent
                || a.childCount != b.childCount || a.interfaces != b.interfaces || strcmp(a.parent.bus, b.parent.bus) != 0
                || strcmp(a.parent.path, b.parent.path) != 0) {
                return false;
            }
        }

        return true;
    }

    AtspiRawItem const* atspiFindItem(AtspiRawCache const& cache, char const* name, unsigned role) {
        for (unsigned i = 0; i < cache.count; ++i) {
            if (cache.items[i].role == role && (name == nullptr || strcmp(cache.items[i].name, name) == 0)) {
                return &cache.items[i];
            }
        }

        return nullptr;
    }

    struct AtspiRawSignals {
        unsigned added = 0;
        unsigned removed = 0;
        char addedPaths[32][96]{};
        char removedPaths[32][96]{};
        // Every announced path is expected to be servable by the time the
        // signal arrives: publish() swaps the snapshot/cache first.
        bool addedPathResolved = true;
    };

    struct AtspiCacheClient {
        DBusConnection* conn = nullptr;
        char app[128]{};

        ~AtspiCacheClient() {
            close();
        }

        void close() {
            if (conn != nullptr) {
                dbus_connection_close(conn);
                dbus_connection_unref(conn);
                conn = nullptr;
            }
        }

        DBusMessage* send(DBusMessage* call, int timeoutMs = 3000) {
            DBusError error;
            dbus_error_init(&error);
            DBusMessage* reply = conn != nullptr ? dbus_connection_send_with_reply_and_block(conn, call, timeoutMs, &error) : nullptr;
            dbus_error_free(&error);

            if (call != nullptr) {
                dbus_message_unref(call);
            }

            return reply;
        }

        bool open(char const* address) {
            DBusError error;
            dbus_error_init(&error);
            conn = dbus_connection_open_private(address, &error);

            if (conn == nullptr) {
                dbus_error_free(&error);
                return false;
            }

            dbus_connection_set_exit_on_disconnect(conn, FALSE);

            if (!dbus_bus_register(conn, &error)) {
                dbus_error_free(&error);
                close();
                return false;
            }

            static char const* const rules[] = {
                "type='signal',interface='org.a11y.atspi.Cache',member='AddAccessible'",
                "type='signal',interface='org.a11y.atspi.Cache',member='RemoveAccessible'",
            };

            for (char const* rule : rules) {
                dbus_bus_add_match(conn, rule, &error);

                if (dbus_error_is_set(&error)) {
                    dbus_error_free(&error);
                    close();
                    return false;
                }
            }

            dbus_error_free(&error);

            return true;
        }

        bool callGetName(char const* bus, char const* path, char* out, size_t capacity) {
            DBusMessage* reply = send(dbus_message_new_method_call(bus, path, atspiAccessibleInterface, "GetName"));

            if (reply == nullptr) {
                return false;
            }

            bool ok = dbus_message_get_type(reply) != DBUS_MESSAGE_TYPE_ERROR;
            DBusMessageIter iter;
            char const* name = nullptr;
            ok = ok && dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING;

            if (ok) {
                dbus_message_iter_get_basic(&iter, &name);
                snprintf(out, capacity, "%s", name != nullptr ? name : "");
            }

            dbus_message_unref(reply);

            return ok;
        }

        bool callGetRole(char const* bus, char const* path, unsigned& role) {
            DBusMessage* reply = send(dbus_message_new_method_call(bus, path, atspiAccessibleInterface, "GetRole"));

            if (reply == nullptr) {
                return false;
            }

            bool ok = dbus_message_get_type(reply) != DBUS_MESSAGE_TYPE_ERROR;
            DBusMessageIter iter;
            dbus_uint32_t wire = 0;
            ok = ok && dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_UINT32;

            if (ok) {
                dbus_message_iter_get_basic(&iter, &wire);
                role = wire;
            }

            dbus_message_unref(reply);

            return ok;
        }

        bool callGetIndex(char const* bus, char const* path, int& index) {
            DBusMessage* reply = send(dbus_message_new_method_call(bus, path, atspiAccessibleInterface, "GetIndexInParent"));

            if (reply == nullptr) {
                return false;
            }

            bool ok = dbus_message_get_type(reply) != DBUS_MESSAGE_TYPE_ERROR;
            DBusMessageIter iter;
            dbus_int32_t wire = 0;
            ok = ok && dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_INT32;

            if (ok) {
                dbus_message_iter_get_basic(&iter, &wire);
                index = wire;
            }

            dbus_message_unref(reply);

            return ok;
        }

        DBusMessage* callGetProperty(char const* bus, char const* path, char const* property) {
            DBusMessage* call = dbus_message_new_method_call(bus, path, "org.freedesktop.DBus.Properties", "Get");

            if (call == nullptr) {
                return nullptr;
            }

            char const* interface = atspiAccessibleInterface;
            dbus_message_append_args(call, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID);

            DBusMessage* reply = send(call);

            if (reply == nullptr) {
                return nullptr;
            }

            if (dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR) {
                dbus_message_unref(reply);

                return nullptr;
            }

            return reply;
        }

        bool callGetChildCount(char const* bus, char const* path, int& count) {
            DBusMessage* reply = callGetProperty(bus, path, "ChildCount");

            if (reply == nullptr) {
                return false;
            }

            bool ok = false;
            DBusMessageIter iter;
            DBusMessageIter variant;

            if (dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&iter, &variant);

                if (dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_INT32) {
                    dbus_int32_t wire = 0;
                    dbus_message_iter_get_basic(&variant, &wire);
                    count = wire;
                    ok = true;
                }
            }

            dbus_message_unref(reply);

            return ok;
        }

        bool callGetParent(char const* bus, char const* path, AtspiRawRef& parent) {
            DBusMessage* reply = callGetProperty(bus, path, "Parent");

            if (reply == nullptr) {
                return false;
            }

            bool ok = false;
            DBusMessageIter iter;
            DBusMessageIter variant;

            if (dbus_message_iter_init(reply, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&iter, &variant);
                ok = atspiReadRef(&variant, parent);
            }

            dbus_message_unref(reply);

            return ok;
        }

        bool getItems(AtspiRawCache& out) {
            DBusMessage* reply = send(dbus_message_new_method_call(app, atspiCacheObjectPath, atspiCacheInterface, "GetItems"));

            if (reply == nullptr) {
                return false;
            }

            const bool ok = dbus_message_get_type(reply) != DBUS_MESSAGE_TYPE_ERROR && atspiParseCache(reply, out);
            dbus_message_unref(reply);

            return ok;
        }

        // The registry's desktop children are the embedded application roots;
        // the one named `name` owns the cache object we just called.
        bool findApp(char const* name) {
            DBusMessage* reply = send(dbus_message_new_method_call("org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root", atspiAccessibleInterface, "GetChildren"));

            if (reply == nullptr) {
                return false;
            }

            bool found = false;

            if (strcmp(dbus_message_get_signature(reply), "a(so)") == 0) {
                DBusMessageIter iter;
                DBusMessageIter array;
                dbus_message_iter_init(reply, &iter);
                dbus_message_iter_recurse(&iter, &array);

                while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_STRUCT) {
                    AtspiRawRef ref;

                    if (!atspiReadRef(&array, ref)) {
                        break;
                    }

                    char registered[128];

                    if (callGetName(ref.bus, ref.path, registered, sizeof(registered)) && strcmp(registered, name) == 0) {
                        snprintf(app, sizeof(app), "%s", ref.bus);
                        found = true;
                        break;
                    }

                    dbus_message_iter_next(&array);
                }
            }

            dbus_message_unref(reply);

            return found;
        }
    };

    // Every cached field must be the value the per-property interface serves on
    // the same path: that is the "names, roles and paths agree" half of the
    // gate, and it also counts what a cold client would pay per walk.
    bool atspiVerifyCache(AtspiCacheClient& client, AtspiRawCache const& cache) {
        for (unsigned i = 0; i < cache.count; ++i) {
            const AtspiRawItem& item = cache.items[i];
            unsigned role = 0;
            char name[128];
            int index = -2;
            int children = -1;

            if (!client.callGetRole(item.ref.bus, item.ref.path, role) || role != item.role) {
                fprintf(stderr, "todo: --atspi: cache item %u (%s) role %u disagrees with GetRole %u\n", i, item.ref.path, item.role, role);
                return false;
            }

            if (!client.callGetName(item.ref.bus, item.ref.path, name, sizeof(name)) || strcmp(name, item.name) != 0) {
                fprintf(stderr, "todo: --atspi: cache item %u (%s) name \"%s\" disagrees with GetName \"%s\"\n", i, item.ref.path, item.name, name);
                return false;
            }

            if (item.indexInParent >= 0 && (!client.callGetIndex(item.ref.bus, item.ref.path, index) || index != item.indexInParent)) {
                fprintf(stderr, "todo: --atspi: cache item %u (%s) index %d disagrees with GetIndexInParent %d\n", i, item.ref.path, item.indexInParent, index);
                return false;
            }

            if (!client.callGetChildCount(item.ref.bus, item.ref.path, children) || children != item.childCount) {
                fprintf(stderr, "todo: --atspi: cache item %u (%s) child count %d disagrees with ChildCount %d\n", i, item.ref.path, item.childCount, children);
                return false;
            }

            // The application root's parent is the registry socket; every other
            // item's parent is the reference Parent serves.
            if (item.role != static_cast<unsigned>(ATSPI_ROLE_APPLICATION)) {
                AtspiRawRef parent;

                if (!client.callGetParent(item.ref.bus, item.ref.path, parent) || strcmp(parent.bus, item.parent.bus) != 0 || strcmp(parent.path, item.parent.path) != 0) {
                    fprintf(
                        stderr,
                        "todo: --atspi: cache item %u (%s) parent %s%s disagrees with Parent %s%s\n",
                        i,
                        item.ref.path,
                        item.parent.bus,
                        item.parent.path,
                        parent.bus,
                        parent.path
                    );
                    return false;
                }
            }
        }

        return true;
    }

    void atspiDrainCacheSignals(AtspiCacheClient& client, AtspiRawSignals& signals) {
        if (client.conn == nullptr) {
            return;
        }

        for (int pass = 0; pass < 4; ++pass) {
            dbus_connection_read_write(client.conn, 0);
            DBusMessage* message = dbus_connection_pop_message(client.conn);

            if (message == nullptr) {
                return;
            }

            while (message != nullptr) {
                if (dbus_message_is_signal(message, atspiCacheInterface, "AddAccessible")) {
                    AtspiRawItem item;
                    DBusMessageIter iter;

                    // The signal's single argument is the whole cache item
                    // struct; atspiReadRawItem() enters it the same way it enters
                    // a GetItems array element.
                    if (strcmp(dbus_message_get_signature(message), atspiCacheItemSignature) == 0 && dbus_message_iter_init(message, &iter) && atspiReadRawItem(&iter, item)) {
                        ++signals.added;

                        if (signals.added <= 32u) {
                            snprintf(signals.addedPaths[signals.added - 1u], sizeof(signals.addedPaths[0]), "%s", item.ref.path);
                        }

                        // The snapshot/cache is swapped before the signal, so the
                        // announced path must already be served.
                        unsigned role = 0;

                        if (!client.callGetRole(client.app, item.ref.path, role)) {
                            signals.addedPathResolved = false;
                        }
                    } else {
                        signals.addedPathResolved = false;
                    }
                } else if (dbus_message_is_signal(message, atspiCacheInterface, "RemoveAccessible")) {
                    AtspiRawRef ref;
                    DBusMessageIter iter;

                    if (strcmp(dbus_message_get_signature(message), "(so)") == 0 && dbus_message_iter_init(message, &iter) && atspiReadRef(&iter, ref)) {
                        ++signals.removed;

                        if (signals.removed <= 32u) {
                            snprintf(signals.removedPaths[signals.removed - 1u], sizeof(signals.removedPaths[0]), "%s", ref.path);
                        }
                    }
                }

                dbus_message_unref(message);
                message = dbus_connection_pop_message(client.conn);
            }
        }
    }

    template <typename Predicate>
    bool atspiWaitForCacheSignals(AtspiCacheClient& client, AtspiRawSignals& signals, Predicate predicate, int attempts = 750) {
        for (int attempt = 0; attempt < attempts; ++attempt) {
            atspiDrainCacheSignals(client, signals);

            if (predicate()) {
                return true;
            }

            usleep(2000);
        }

        atspiDrainCacheSignals(client, signals);

        return predicate();
    }

    bool atspiSignalNames(char const (*paths)[96], unsigned count, char const* path) {
        for (unsigned i = 0; i < count && i < 32u; ++i) {
            if (strcmp(paths[i], path) == 0) {
                return true;
            }
        }

        return false;
    }

    // Walks the client's settled cache: name, role and child count per node, no
    // per-property call once GetItems filled it in.
    unsigned atspiCachedWalk(AtspiAccessible* node) {
        if (node == nullptr) {
            return 0;
        }

        gchar* name = atspi_accessible_get_name(node, nullptr);
        g_free(name);
        (void)atspi_accessible_get_role(node, nullptr);

        unsigned count = 1u;
        const gint children = atspi_accessible_get_child_count(node, nullptr);

        for (gint i = 0; i < children; ++i) {
            AtspiAccessible* child = atspi_accessible_get_child_at_index(node, i, nullptr);

            if (child != nullptr) {
                count += atspiCachedWalk(child);
                g_object_unref(child);
            }
        }

        return count;
    }

    // `--atspi`: build the real todo scene, expose it on the accessibility bus
    // and then act as a real AT-SPI client (libatspi) against it: walk the tree
    // from atspi_get_desktop, assert name/role/extents/state, drive the writable
    // actions (Component.GrabFocus, EditableText.SetTextContents, Action), and
    // receive the provider's org.a11y.atspi.Event.Object signals for focus,
    // name/value, text and list-structure changes. Prints one machine-readable
    // line and exits non-zero on the first mismatch.
    int runAtspi(TodoPresentation const& presentation) {
        TodoHarness harness(todoDefaultWindow, TodoModel::defaultItemCapacity, &presentation);
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();

        cx::AtspiProvider provider;
        cx::AtspiProvider::Config config;
        config.appName = atspiAppName;
        config.toolkitName = "cxmol";
        config.toolkitVersion = "0.1";

        if (!provider.start(app, config)) {
            fprintf(stderr, "todo: --atspi: cannot start the AT-SPI provider (no session bus or registry)\n");

            return 1;
        }

        struct StopGuard {
            cx::AtspiProvider* provider;

            ~StopGuard() {
                provider->stop();
            }
        } guard{&provider};

        if (!provider.runThread()) {
            fprintf(stderr, "todo: --atspi: cannot start the provider dispatcher\n");

            return 1;
        }
        harness.pump();
        provider.publish(app);

        const int initialized = atspi_init();

        if (initialized != 0 && initialized != 1) {
            fprintf(stderr, "todo: --atspi: atspi_init failed (%d)\n", initialized);

            return 1;
        }

        AtspiRefs refs;
        refs.desktop = atspi_get_desktop(0);

        if (refs.desktop == nullptr) {
            fprintf(stderr, "todo: --atspi: atspi_get_desktop returned null\n");

            return 1;
        }

        refs.appRoot = atspiWaitForAppRoot(refs.desktop);

        if (refs.appRoot == nullptr) {
            fprintf(stderr, "todo: --atspi: the registry never listed \"%s\"\n", atspiAppName);

            return 1;
        }

        if (!atspiCheckRole(refs.appRoot, ATSPI_ROLE_APPLICATION, "application root")) {
            return 1;
        }

        refs.frame = atspi_accessible_get_child_at_index(refs.appRoot, 0, nullptr);

        if (refs.frame == nullptr || !atspiNameIs(refs.frame, "Todos")) {
            fprintf(stderr, "todo: --atspi: application root has no \"Todos\" frame child\n");

            return 1;
        }

        if (!atspiCheckRole(refs.frame, ATSPI_ROLE_FRAME, "page")) {
            return 1;
        }

        // ---- Cache.GetItems: the bulk view a screen reader opens with ------
        //
        // A second connection to the same private bus, acting like an assistive
        // technology: discover the application through the registry, query its
        // cache object, and later receive its Add/RemoveAccessible signals.
        AtspiCacheClient cacheClient;
        char busAddress[512];
        snprintf(busAddress, sizeof(busAddress), "%.*s", static_cast<int>(provider.busAddress().length()), reinterpret_cast<char const*>(provider.busAddress().data()));

        if (!cacheClient.open(busAddress) || !cacheClient.findApp(atspiAppName)) {
            fprintf(stderr, "todo: --atspi: cannot reach the provider's cache object from a client connection\n");

            return 1;
        }

        static AtspiRawCache cacheBefore;
        static AtspiRawCache cacheAfterAdd;
        static AtspiRawCache cacheAfterRemove;
        static AtspiRawCache cacheRepeat;
        AtspiRawSignals cacheSignals;

        if (!cacheClient.getItems(cacheBefore)) {
            fprintf(stderr, "todo: --atspi: Cache.GetItems returned no a((so)(so)(so)iiassusau) reply\n");

            return 1;
        }

        if (cacheBefore.count < 2u) {
            fprintf(stderr, "todo: --atspi: Cache.GetItems returned %u items, want one per accessible object\n", cacheBefore.count);

            return 1;
        }

        const AtspiRawItem& cacheRoot = cacheBefore.items[0];

        if (strcmp(cacheRoot.ref.path, "/org/a11y/atspi/accessible/root") != 0 || strcmp(cacheRoot.name, atspiAppName) != 0
            || cacheRoot.role != static_cast<unsigned>(ATSPI_ROLE_APPLICATION) || cacheRoot.indexInParent != -1
            || cacheRoot.childCount != 1 || cacheRoot.parent.bus[0] == '\0'
            || strcmp(cacheRoot.parent.path, "/org/a11y/atspi/accessible/root") != 0
            || (cacheRoot.interfaces & static_cast<unsigned>(cx::AtspiInterfaces::Application)) == 0u) {
            fprintf(stderr, "todo: --atspi: the cache's application root item does not describe the embedded application\n");

            return 1;
        }

        const AtspiRawItem* frameItem = atspiFindItem(cacheBefore, "Todos", static_cast<unsigned>(ATSPI_ROLE_FRAME));
        const AtspiRawItem* entryItem = atspiFindItem(cacheBefore, "What needs doing?", static_cast<unsigned>(ATSPI_ROLE_ENTRY));
        const AtspiRawItem* addItem = atspiFindItem(cacheBefore, "Add", static_cast<unsigned>(ATSPI_ROLE_BUTTON));
        const AtspiRawItem* listItem = atspiFindItem(cacheBefore, nullptr, static_cast<unsigned>(ATSPI_ROLE_LIST));

        if (frameItem == nullptr || entryItem == nullptr || addItem == nullptr || listItem == nullptr) {
            fprintf(stderr, "todo: --atspi: the cache misses the frame/entry/button/list items of the todo scene\n");

            return 1;
        }

        if (strcmp(frameItem->ref.path, "/org/a11y/atspi/accessible/0") != 0 || frameItem->indexInParent != 0
            || frameItem->childCount != 3 || frameItem->parent.bus[0] == '\0'
            || strcmp(frameItem->parent.path, "/org/a11y/atspi/accessible/root") != 0) {
            fprintf(
                stderr,
                "todo: --atspi: cached frame path=\"%s\" index=%d children=%d parent=\"%s\"\n",
                frameItem->ref.path,
                frameItem->indexInParent,
                frameItem->childCount,
                frameItem->parent.path
            );

            return 1;
        }

        const unsigned actionBit = static_cast<unsigned>(cx::AtspiInterfaces::Action);
        const unsigned textBits = static_cast<unsigned>(cx::AtspiInterfaces::Text) | static_cast<unsigned>(cx::AtspiInterfaces::EditableText);

        if ((addItem->interfaces & actionBit) == 0u || (entryItem->interfaces & textBits) != textBits || (frameItem->interfaces & actionBit) != 0u) {
            fprintf(stderr, "todo: --atspi: cached interface sets do not match the roles (frame=%u entry=%u button=%u)\n", frameItem->interfaces, entryItem->interfaces, addItem->interfaces);

            return 1;
        }

        if (entryItem->stateWords == 0u || (entryItem->states[0] & (1u << ATSPI_STATE_EDITABLE)) == 0u || (entryItem->states[0] & (1u << ATSPI_STATE_SINGLE_LINE)) == 0u) {
            fprintf(stderr, "todo: --atspi: the cached entry states lack EDITABLE/SINGLE_LINE (0x%x)\n", entryItem->states[0]);

            return 1;
        }

        // Every cached field must equal what the per-property interface serves on
        // that path; the same loop counts what a cold client would pay.
        const u64 perPropertyBase = provider.handledMessages();

        if (!atspiVerifyCache(cacheClient, cacheBefore)) {
            return 1;
        }

        const u64 perPropertyCalls = provider.handledMessages() - perPropertyBase;

        // libatspi serves cached data while its own main loop runs or a cache
        // mask was requested (the AT-SPI testing hook); the gate pumps GLib by
        // hand, so ask for the default mask the way a screen reader does.
        atspi_accessible_set_cache_mask(refs.appRoot, ATSPI_CACHE_DEFAULT);

        // The same walk through libatspi once its GetItems reply is in: names,
        // roles and child counts come from the cache, so the walk costs nothing.
        (void)atspiCachedWalk(refs.frame);
        const u64 walkCallsBase = provider.handledMessages();
        const unsigned walkNodes = atspiCachedWalk(refs.frame);
        const u64 walkCalls = provider.handledMessages() - walkCallsBase;

        if (walkNodes + 1u != cacheBefore.count) {
            fprintf(stderr, "todo: --atspi: the client walked %u nodes, the cache has %u items\n", walkNodes, cacheBefore.count);

            return 1;
        }

        // Subscribe before any change, so the scripted focus/edit/action below
        // has a listener that can receive the provider's signals. Registering
        // with the application root also filters the registry's own events.
        AtspiEvents events;
        refs.listener = atspi_event_listener_new(onAtspiEvent, &events, nullptr);

        if (refs.listener == nullptr) {
            fprintf(stderr, "todo: --atspi: cannot create the libatspi event listener\n");

            return 1;
        }

        static char const* const eventTypes[] = {
            "object:state-changed:focused",
            "object:state-changed:enabled",
            "object:property-change:accessible-name",
            "object:property-change:accessible-value",
            "object:text-changed",
            "object:text-caret-moved",
            "object:text-selection-changed",
            "object:children-changed",
        };
        for (char const* type : eventTypes) {
            GError* error = nullptr;

            if (!atspi_event_listener_register_with_app(refs.listener, type, nullptr, refs.appRoot, &error)) {
                fprintf(stderr, "todo: --atspi: cannot register for %s: %s\n", type, error != nullptr ? error->message : "unknown error");

                if (error != nullptr) {
                    g_error_free(error);
                }

                return 1;
            }
        }
        refs.entry = atspiFind(refs.frame, nullptr, ATSPI_ROLE_ENTRY, 0);

        if (refs.entry == nullptr) {
            fprintf(stderr, "todo: --atspi: no entry in the accessible tree\n");

            return 1;
        }

        // Name and value are separate channels: the hint names the entry and
        // the empty draft is its value.
        if (!atspiNameIs(refs.entry, "What needs doing?")) {
            fprintf(stderr, "todo: --atspi: entry name is not the hint\n");

            return 1;
        }

        // Writable focus: Component.GrabFocus queues the view, the app calls
        // focus(), and the provider emits StateChanged for it.
        AtspiComponent* entryComponent = atspi_accessible_get_component(refs.entry);
        const gboolean grabbed = entryComponent != nullptr && atspi_component_grab_focus(entryComponent, nullptr);

        if (entryComponent != nullptr) {
            g_object_unref(entryComponent);
        }

        if (!grabbed) {
            fprintf(stderr, "todo: --atspi: Component.GrabFocus on the entry failed\n");

            return 1;
        }
        drainAtspiRequests(provider, app, harness);
        harness.pump();
        provider.publish(app);

        if (!waitForAtspi([&events] { return events.focusGained > 0; })) {
            fprintf(stderr, "todo: --atspi: no StateChanged/focused event after GrabFocus (events=%d)\n", events.focusGained);

            return 1;
        }

        if (!app.Input()->focused()) {
            fprintf(stderr, "todo: --atspi: GrabFocus did not focus the input in the app\n");

            return 1;
        }

        if (!atspiStateIs(refs.entry, ATSPI_STATE_FOCUSED, true)) {
            fprintf(stderr, "todo: --atspi: the focused input does not report ATSPI_STATE_FOCUSED\n");

            return 1;
        }
        // Typing still goes through the model; its events prove TextChanged is
        // wired to ordinary value changes too.
        harness.typeText(u8"draft");
        harness.pump();
        provider.publish(app);

        if (!waitForAtspi([&events] { return events.textInserted > 0; })) {
            fprintf(stderr, "todo: --atspi: no TextChanged event after typing\n");

            return 1;
        }
        if (cx::StringView(app.Input()->Value()) != u8"draft") {
            fprintf(stderr, "todo: --atspi: typing did not reach the model\n");

            return 1;
        }

        // Writable value: EditableText.SetTextContents queues the text, the app
        // applies it through View::a11ySetValue() -> String::setValue(), and a
        // fresh walk + the Text interface must show it. The write must cost
        // exactly one frame.
        AtspiEditableText* editable = atspi_accessible_get_editable_text(refs.entry);

        if (editable == nullptr) {
            fprintf(stderr, "todo: --atspi: the entry exposes no EditableText interface\n");

            return 1;
        }

        const int insertedBeforeWrite = events.textInserted;
        const int valueBeforeWrite = events.valueChanged;
        const gboolean wrote = atspi_editable_text_set_text_contents(editable, "buy milk", nullptr);

        g_object_unref(editable);

        if (!wrote) {
            fprintf(stderr, "todo: --atspi: EditableText.SetTextContents returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        const u64 writeFrames = harness.pump();
        provider.publish(app);

        if (writeFrames != 1u) {
            fprintf(stderr, "todo: --atspi: the accessible write took %llu frames, want 1\n", static_cast<unsigned long long>(writeFrames));

            return 1;
        }

        if (cx::StringView(app.Input()->Value()) != u8"buy milk") {
            fprintf(stderr, "todo: --atspi: SetTextContents did not reach the model\n");

            return 1;
        }

        if (!waitForAtspi([&events, insertedBeforeWrite, valueBeforeWrite] {
                return events.valueChanged > valueBeforeWrite && events.textInserted > insertedBeforeWrite;
            })) {
            fprintf(stderr, "todo: --atspi: no PropertyChange/accessible-value and TextChanged after SetTextContents\n");

            return 1;
        }
        gint characterCount = -1;
        char textValue[256]{};

        if (!atspiReadText(refs.entry, characterCount, textValue, sizeof(textValue)) || characterCount != 8 || strcmp(textValue, "buy milk") != 0) {
            fprintf(stderr, "todo: --atspi: text field reads count=%d text=\"%s\"\n", (int)characterCount, textValue);

            return 1;
        }

        // ---- B18: granular edits at a caret offset ------------------------
        //
        // Every write below is a real libatspi call: the provider validates the
        // view and queues it, drainAtspiRequests() applies it through the View
        // a11y text seam on this (app) thread, and harness.pump() counts the
        // frames it cost. A screen reader gets the selection/caret from the
        // published snapshot, which is republished after each write.
        AtspiText* entryText = atspi_accessible_get_text(refs.entry);
        AtspiEditableText* entryEditable = atspi_accessible_get_editable_text(refs.entry);

        if (entryText == nullptr || entryEditable == nullptr) {
            fprintf(stderr, "todo: --atspi: the entry exposes no Text/EditableText interface for granular edits\n");

            return 1;
        }

        const int caretBefore = atspi_text_get_caret_offset(entryText, nullptr);
        const int insertedEventsBefore = events.textInserted;
        const int deletedEventsBefore = events.textDeleted;
        const int caretEventsBefore = events.caretMoved;
        const int selectionEventsBefore = events.selectionChanged;
        const u32 insertOffset = 4u;
        const u32 insertChars = 5u;
        const u32 deleteStart = 4u;
        const u32 deleteEnd = 9u;
        const u32 caretTarget = 3u;
        const u32 selectionStart = 0u;
        const u32 selectionEnd = 3u;
        u64 caretFrames = 0;
        u64 insertFrames = 0;
        u64 deleteFrames = 0;
        u64 caretAfterFrames = 0;
        u64 selectionFrames = 0;
        u64 removeSelectionFrames = 0;
        u64 utf8InsertFrames = 0;
        u64 utf8DeleteFrames = 0;
        int caretOffset = -1;
        int nSelections = -1;
        int selectionReadStart = -1;
        int selectionReadEnd = -1;
        int nSelectionsAfterRemove = -1;
        int charsAfterInsert = -1;
        int utf8Chars = -1;
        char utf8TextRead[16]{};
        char editTextFinal[80]{};

        // 1. Text.SetCaretOffset(4): one frame, and the property plus the
        // TextCaretMoved signal both report character 4.
        if (!atspi_text_set_caret_offset(entryText, static_cast<gint>(insertOffset), nullptr)) {
            fprintf(stderr, "todo: --atspi: Text.SetCaretOffset(%u) returned false\n", (unsigned)insertOffset);

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        caretFrames = harness.pump();
        provider.publish(app);

        if (caretFrames != 1u) {
            fprintf(stderr, "todo: --atspi: SetCaretOffset took %llu frames, want 1\n", static_cast<unsigned long long>(caretFrames));

            return 1;
        }

        caretOffset = atspi_text_get_caret_offset(entryText, nullptr);

        if (caretOffset != static_cast<int>(insertOffset)) {
            fprintf(stderr, "todo: --atspi: caret reads %d after SetCaretOffset(%u)\n", caretOffset, (unsigned)insertOffset);

            return 1;
        }

        if (!waitForAtspi([&events, caretEventsBefore] {
                return events.caretMoved > caretEventsBefore && events.lastCaret == static_cast<int>(insertOffset);
            })) {
            fprintf(stderr, "todo: --atspi: no TextCaretMoved(position=%u) after SetCaretOffset (caret events=%d)\n", (unsigned)insertOffset, events.caretMoved);

            return 1;
        }

        // 2. EditableText.InsertText(4, "cold ", 5) in the middle of the value:
        // one frame, the String gains the text at the caret, and TextChanged
        // reports the insert span at character 4 with length 5.
        if (!atspi_editable_text_insert_text(entryEditable, static_cast<gint>(insertOffset), "cold ", static_cast<gint>(insertChars), nullptr)) {
            fprintf(stderr, "todo: --atspi: EditableText.InsertText returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        insertFrames = harness.pump();
        provider.publish(app);

        if (insertFrames != 1u) {
            fprintf(stderr, "todo: --atspi: InsertText took %llu frames, want 1\n", static_cast<unsigned long long>(insertFrames));

            return 1;
        }

        if (cx::StringView(app.Input()->Value()) != u8"buy cold milk") {
            fprintf(stderr, "todo: --atspi: InsertText produced \"%.*s\", want \"buy cold milk\"\n", (int)app.Input()->Value().length(), reinterpret_cast<char const*>(app.Input()->Value().data()));

            return 1;
        }

        charsAfterInsert = atspi_text_get_character_count(entryText, nullptr);

        {
            gchar* span = atspi_text_get_text(entryText, static_cast<gint>(insertOffset), static_cast<gint>(insertOffset + insertChars), nullptr);
            const bool spanOk = span != nullptr && strcmp(span, "cold ") == 0;

            if (span != nullptr) {
                g_free(span);
            }

            if (!spanOk || charsAfterInsert != 13) {
                fprintf(stderr, "todo: --atspi: after InsertText the Text interface reads chars=%d, span=[4,9)=\"cold \" failed\n", charsAfterInsert);

                return 1;
            }
        }

        if (!waitForAtspi([&events, insertedEventsBefore] {
                return events.textInserted > insertedEventsBefore && events.lastInsertStart == 4 && events.lastInsertLength == 5;
            })) {
            fprintf(stderr, "todo: --atspi: no TextChanged insert span 4+5 after InsertText (events=%d start=%d len=%d)\n", events.textInserted, events.lastInsertStart, events.lastInsertLength);

            return 1;
        }

        // 3. EditableText.DeleteText(4, 9) removes exactly that span: one frame
        // and a TextChanged delete span of the same shape.
        if (!atspi_editable_text_delete_text(entryEditable, static_cast<gint>(deleteStart), static_cast<gint>(deleteEnd), nullptr)) {
            fprintf(stderr, "todo: --atspi: EditableText.DeleteText returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        deleteFrames = harness.pump();
        provider.publish(app);

        if (deleteFrames != 1u) {
            fprintf(stderr, "todo: --atspi: DeleteText took %llu frames, want 1\n", static_cast<unsigned long long>(deleteFrames));

            return 1;
        }

        if (cx::StringView(app.Input()->Value()) != u8"buy milk") {
            fprintf(stderr, "todo: --atspi: DeleteText produced \"%.*s\", want \"buy milk\"\n", (int)app.Input()->Value().length(), reinterpret_cast<char const*>(app.Input()->Value().data()));

            return 1;
        }

        if (!waitForAtspi([&events, deletedEventsBefore] {
                return events.textDeleted > deletedEventsBefore && events.lastDeleteStart == 4 && events.lastDeleteLength == 5;
            })) {
            fprintf(stderr, "todo: --atspi: no TextChanged delete span 4+5 after DeleteText (events=%d start=%d len=%d)\n", events.textDeleted, events.lastDeleteStart, events.lastDeleteLength);

            return 1;
        }

        // 4. The caret is usable inside the value, not only at its end.
        if (!atspi_text_set_caret_offset(entryText, static_cast<gint>(caretTarget), nullptr)) {
            fprintf(stderr, "todo: --atspi: Text.SetCaretOffset(%u) returned false\n", (unsigned)caretTarget);

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        caretAfterFrames = harness.pump();
        provider.publish(app);

        caretOffset = atspi_text_get_caret_offset(entryText, nullptr);

        if (caretAfterFrames != 1u || caretOffset != static_cast<int>(caretTarget)) {
            fprintf(stderr, "todo: --atspi: caret did not land on %u (frames=%llu)\n", (unsigned)caretTarget, static_cast<unsigned long long>(caretAfterFrames));

            return 1;
        }

        // 5. A selection is visible to a client as one Text selection range.
        if (!atspi_text_add_selection(entryText, static_cast<gint>(selectionStart), static_cast<gint>(selectionEnd), nullptr)) {
            fprintf(stderr, "todo: --atspi: Text.AddSelection returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        selectionFrames = harness.pump();
        provider.publish(app);

        nSelections = atspi_text_get_n_selections(entryText, nullptr);

        {
            AtspiRange* range = atspi_text_get_selection(entryText, 0, nullptr);

            if (range != nullptr) {
                selectionReadStart = range->start_offset;
                selectionReadEnd = range->end_offset;
                g_free(range);
            }
        }

        if (selectionFrames != 1u || nSelections != 1 || selectionReadStart != static_cast<int>(selectionStart) || selectionReadEnd != static_cast<int>(selectionEnd)) {
            fprintf(
                stderr,
                "todo: --atspi: AddSelection reads n=%d range=%d,%d frames=%llu, want n=1 range=%u,%u frames=1\n",
                nSelections,
                selectionReadStart,
                selectionReadEnd,
                static_cast<unsigned long long>(selectionFrames),
                (unsigned)selectionStart,
                (unsigned)selectionEnd
            );

            return 1;
        }

        if (!waitForAtspi([&events, selectionEventsBefore] {
                return events.selectionChanged > selectionEventsBefore && events.lastSelectionStart == 0 && events.lastSelectionEnd == 3;
            })) {
            fprintf(stderr, "todo: --atspi: no TextSelectionChanged 0..3 after AddSelection (events=%d)\n", events.selectionChanged);

            return 1;
        }

        // 6. RemoveSelection collapses onto the caret: no selection again, one
        // frame, one TextSelectionChanged.
        if (!atspi_text_remove_selection(entryText, 0, nullptr)) {
            fprintf(stderr, "todo: --atspi: Text.RemoveSelection returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        removeSelectionFrames = harness.pump();
        provider.publish(app);

        nSelectionsAfterRemove = atspi_text_get_n_selections(entryText, nullptr);

        if (removeSelectionFrames != 1u || nSelectionsAfterRemove != 0) {
            fprintf(stderr, "todo: --atspi: RemoveSelection left n=%d frames=%llu, want n=0 frames=1\n", nSelectionsAfterRemove, static_cast<unsigned long long>(removeSelectionFrames));

            return 1;
        }

        if (!waitForAtspi([&events, selectionEventsBefore] { return events.selectionChanged > selectionEventsBefore; })) {
            fprintf(stderr, "todo: --atspi: no TextSelectionChanged after RemoveSelection\n");

            return 1;
        }

        // 7. Character offsets, not bytes: "é" is two UTF-8 bytes but one
        // AT-SPI character, so InsertText(0, "é", 2) inserts one character and
        // the Text interface reports 9 of them.
        if (!atspi_text_set_caret_offset(entryText, 0, nullptr)) {
            fprintf(stderr, "todo: --atspi: Text.SetCaretOffset(0) returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        (void)harness.pump();
        provider.publish(app);

        if (!atspi_editable_text_insert_text(entryEditable, 0, "\xC3\xA9", 2, nullptr)) {
            fprintf(stderr, "todo: --atspi: EditableText.InsertText of a two-byte character returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        utf8InsertFrames = harness.pump();
        provider.publish(app);

        utf8Chars = atspi_text_get_character_count(entryText, nullptr);

        {
            gchar* first = atspi_text_get_text(entryText, 0, 1, nullptr);

            if (first != nullptr) {
                snprintf(utf8TextRead, sizeof(utf8TextRead), "%s", first);
                g_free(first);
            }
        }

        if (utf8InsertFrames != 1u || utf8Chars != 9 || strcmp(utf8TextRead, "\xC3\xA9") != 0) {
            fprintf(stderr, "todo: --atspi: UTF-8 insert reads chars=%d first=\"%s\" frames=%llu\n", utf8Chars, utf8TextRead, static_cast<unsigned long long>(utf8InsertFrames));

            return 1;
        }

        // 8. Delete exactly that one character (character offset, two bytes).
        if (!atspi_editable_text_delete_text(entryEditable, 0, 1, nullptr)) {
            fprintf(stderr, "todo: --atspi: EditableText.DeleteText of a two-byte character returned false\n");

            return 1;
        }

        drainAtspiRequests(provider, app, harness);
        utf8DeleteFrames = harness.pump();
        provider.publish(app);

        snprintf(editTextFinal, sizeof(editTextFinal), "%.*s", static_cast<int>(app.Input()->Value().length()), reinterpret_cast<char const*>(app.Input()->Value().data()));

        if (utf8DeleteFrames != 1u || cx::StringView(app.Input()->Value()) != u8"buy milk") {
            fprintf(stderr, "todo: --atspi: UTF-8 delete did not restore \"buy milk\" (frames=%llu)\n", static_cast<unsigned long long>(utf8DeleteFrames));

            return 1;
        }

        g_object_unref(entryEditable);
        g_object_unref(entryText);

        // The Add button: name, control type, extents, Contains and the Action
        // interface that must change the todo model.
        AtspiAccessible* button = atspiFind(refs.frame, "Add", ATSPI_ROLE_BUTTON, 0);

        if (button == nullptr) {
            fprintf(stderr, "todo: --atspi: no \"Add\" push button in the accessible tree\n");

            return 1;
        }

        if (!atspiCheckRole(button, ATSPI_ROLE_BUTTON, "\"Add\"")) {
            g_object_unref(button);

            return 1;
        }

        const cx::Rect stored = app.Add()->bounds();
        const gint wantX = static_cast<gint>(stored.x + 0.5f);
        const gint wantY = static_cast<gint>(stored.y + 0.5f);
        const gint wantW = static_cast<gint>(stored.w + 0.5f);
        const gint wantH = static_cast<gint>(stored.h + 0.5f);
        AtspiComponent* component = atspi_accessible_get_component(button);
        AtspiRect* extents = component != nullptr ? atspi_component_get_extents(component, ATSPI_COORD_TYPE_SCREEN, nullptr) : nullptr;

        if (extents == nullptr || extents->x != wantX || extents->y != wantY || extents->width != wantW || extents->height != wantH) {
            fprintf(
                stderr,
                "todo: --atspi: \"Add\" extents %d,%d,%d,%d want %d,%d,%d,%d\n",
                extents != nullptr ? extents->x : -1,
                extents != nullptr ? extents->y : -1,
                extents != nullptr ? extents->width : -1,
                extents != nullptr ? extents->height : -1,
                (int)wantX,
                (int)wantY,
                (int)wantW,
                (int)wantH
            );
            g_free(extents);

            if (component != nullptr) {
                g_object_unref(component);
            }

            g_object_unref(button);

            return 1;
        }

        const gboolean inside = atspi_component_contains(component, wantX + wantW / 2, wantY + wantH / 2, ATSPI_COORD_TYPE_SCREEN, nullptr);

        if (!inside) {
            fprintf(stderr, "todo: --atspi: Component.Contains says the button centre is outside its extents\n");
            g_free(extents);

            if (component != nullptr) {
                g_object_unref(component);
            }

            g_object_unref(button);

            return 1;
        }

        g_free(extents);

        if (component != nullptr) {
            g_object_unref(component);
        }
        AtspiAction* action = atspi_accessible_get_action(button);
        gint actionCount = 0;
        gboolean invoked = FALSE;

        if (action != nullptr) {
            actionCount = atspi_action_get_n_actions(action, nullptr);
            invoked = atspi_action_do_action(action, 0, nullptr);
            g_object_unref(action);
        }

        if (action == nullptr || actionCount < 1 || !invoked) {
            fprintf(stderr, "todo: --atspi: the \"Add\" button exposed no click action (n=%d invoked=%d)\n", (int)actionCount, invoked ? 1 : 0);
            g_object_unref(button);

            return 1;
        }

        // The provider only queues the activation; the app thread executes it on
        // its own loop, exactly like a click.
        const u32 rowsBefore = model.count();
        u32 attempts = 0;

        while (model.count() == rowsBefore && attempts < 500) {
            harness.pump();
            drainAtspiRequests(provider, app, harness);
            provider.publish(app);
            ++attempts;

            usleep(1000);
        }
        const u32 rowsAfter = model.count();

        if (rowsAfter != rowsBefore + 1u) {
            fprintf(stderr, "todo: --atspi: DoAction did not add a row (rows %u -> %u)\n", (unsigned)rowsBefore, (unsigned)rowsAfter);
            g_object_unref(button);

            return 1;
        }
        // The list grew from zero children to one: the virtualized pool had no
        // row view before the first item, so this is a real tree change.
        if (!waitForAtspi([&events] { return events.childrenAdded > 0; })) {
            fprintf(stderr, "todo: --atspi: no ChildrenChanged event after Add (children=%d)\n", events.childrenAdded);
            g_object_unref(button);

            return 1;
        }
        // The added row is part of the tree the client walks next.
        harness.pump();
        provider.publish(app);

        g_object_unref(refs.frame);
        refs.frame = atspi_accessible_get_child_at_index(refs.appRoot, 0, nullptr);

        if (refs.frame == nullptr) {
            fprintf(stderr, "todo: --atspi: the frame vanished after the action\n");
            g_object_unref(button);

            return 1;
        }

        AtspiAccessible* list = atspiFind(refs.frame, nullptr, ATSPI_ROLE_LIST, 0);
        gint listChildren = -1;

        if (list != nullptr) {
            listChildren = atspi_accessible_get_child_count(list, nullptr);
        }

        if (listChildren != 1) {
            fprintf(stderr, "todo: --atspi: the list reports %d children after one add\n", (int)listChildren);

            if (list != nullptr) {
                g_object_unref(list);
            }

            g_object_unref(button);

            return 1;
        }

        AtspiAccessible* rowLabel = atspiFind(list, "buy milk", ATSPI_ROLE_LABEL, 0);
        AtspiAccessible* rowItem = atspiFind(list, "buy milk", ATSPI_ROLE_LIST_ITEM, 0);

        if (rowLabel == nullptr || rowItem == nullptr) {
            fprintf(stderr, "todo: --atspi: the new row has no \"buy milk\" label/list item in the accessible tree\n");

            if (rowLabel != nullptr) {
                g_object_unref(rowLabel);
            }

            if (rowItem != nullptr) {
                g_object_unref(rowItem);
            }

            g_object_unref(list);
            g_object_unref(button);

            return 1;
        }

        g_object_unref(rowLabel);
        g_object_unref(rowItem);
        g_object_unref(list);

        // ---- the added row: AddAccessible, and GetItems reflects it --------
        if (!atspiWaitForCacheSignals(cacheClient, cacheSignals, [&cacheSignals] {
            return cacheSignals.added > 0u;
        })) {
            fprintf(stderr, "todo: --atspi: no Cache.AddAccessible after the row was added (added=%u)\n", cacheSignals.added);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!cacheSignals.addedPathResolved) {
            fprintf(stderr, "todo: --atspi: an AddAccessible path was not servable when the signal arrived\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!cacheClient.getItems(cacheAfterAdd) || cacheAfterAdd.count <= cacheBefore.count) {
            fprintf(stderr, "todo: --atspi: cache items %u -> %u after the row was added\n", cacheBefore.count, cacheAfterAdd.count);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        const AtspiRawItem* addedLabel = atspiFindItem(cacheAfterAdd, "buy milk", static_cast<unsigned>(ATSPI_ROLE_LABEL));
        const AtspiRawItem* addedRow = atspiFindItem(cacheAfterAdd, "buy milk", static_cast<unsigned>(ATSPI_ROLE_LIST_ITEM));

        if (addedLabel == nullptr || addedRow == nullptr) {
            fprintf(stderr, "todo: --atspi: the cache has no \"buy milk\" label/list item after the add\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiSignalNames(cacheSignals.addedPaths, cacheSignals.added, addedLabel->ref.path) || !atspiSignalNames(cacheSignals.addedPaths, cacheSignals.added, addedRow->ref.path)) {
            fprintf(stderr, "todo: --atspi: no AddAccessible for the new row paths (added=%u)\n", cacheSignals.added);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiVerifyCache(cacheClient, cacheAfterAdd)) {
            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        // ---- deleting the row again: RemoveAccessible and the cache shrinks --
        TodoRow* deletedRow = harness.scene().rowView(0u);

        if (deletedRow == nullptr || deletedRow->deleteButton() == nullptr) {
            fprintf(stderr, "todo: --atspi: the list has no deletable row view after the add\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        harness.click(harness.scene().screenCenter(deletedRow->deleteButton()));
        harness.pump();
        provider.publish(app);

        if (model.count() != 0u) {
            fprintf(stderr, "todo: --atspi: the row delete click left %u rows\n", static_cast<unsigned>(model.count()));

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiWaitForCacheSignals(cacheClient, cacheSignals, [&cacheSignals] {
            return cacheSignals.removed > 0u;
        })) {
            fprintf(stderr, "todo: --atspi: no Cache.RemoveAccessible after the row was deleted (removed=%u)\n", cacheSignals.removed);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiSignalNames(cacheSignals.removedPaths, cacheSignals.removed, addedLabel->ref.path)
            || !atspiSignalNames(cacheSignals.removedPaths, cacheSignals.removed, addedRow->ref.path)) {
            fprintf(stderr, "todo: --atspi: no RemoveAccessible for the deleted row paths (removed=%u)\n", cacheSignals.removed);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!cacheClient.getItems(cacheAfterRemove) || cacheAfterRemove.count != cacheBefore.count
            || atspiFindItem(cacheAfterRemove, "buy milk", static_cast<unsigned>(ATSPI_ROLE_LABEL)) != nullptr) {
            fprintf(stderr, "todo: --atspi: cache items %u after the delete, want %u without \"buy milk\"\n", cacheAfterRemove.count, cacheBefore.count);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        unsigned goneRole = 0;

        if (cacheClient.callGetRole(cacheClient.app, addedLabel->ref.path, goneRole)) {
            fprintf(stderr, "todo: --atspi: the removed path %s still resolves\n", addedLabel->ref.path);

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiSameCacheShape(cacheAfterRemove, cacheBefore)) {
            fprintf(stderr, "todo: --atspi: the cache did not return to its pre-add shape after the delete\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiVerifyCache(cacheClient, cacheAfterRemove)) {
            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        // ---- no change between two calls: the same reply, no extra walk -----
        const u64 cacheBuildsBefore = provider.cacheBuilds();
        const u64 cacheGetsBefore = provider.cacheGets();

        if (!cacheClient.getItems(cacheRepeat) || !cacheClient.getItems(cacheRepeat)) {
            fprintf(stderr, "todo: --atspi: repeated Cache.GetItems failed\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (provider.cacheBuilds() != cacheBuildsBefore) {
            fprintf(
                stderr,
                "todo: --atspi: Cache.GetItems rebuilt the snapshot/cache (%llu -> %llu builds)\n",
                static_cast<unsigned long long>(cacheBuildsBefore),
                static_cast<unsigned long long>(provider.cacheBuilds())
            );

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (provider.cacheGets() - cacheGetsBefore != 2u) {
            fprintf(stderr, "todo: --atspi: Cache.GetItems was counted %llu times, want 2\n", static_cast<unsigned long long>(provider.cacheGets() - cacheGetsBefore));

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        if (!atspiSameCache(cacheAfterRemove, cacheRepeat)) {
            fprintf(stderr, "todo: --atspi: two Cache.GetItems replies with no publish in between differ\n");

            if (button != nullptr) {
                g_object_unref(button);
            }

            return 1;
        }

        // Enabled state comes from the real tree now: disabling the button in
        // the app must drop ENABLED and emit StateChanged/enabled with 0.
        app.Add()->setDisabled(true);
        provider.publish(app);

        if (!waitForAtspi([&events] { return events.disabled > 0; })) {
            fprintf(stderr, "todo: --atspi: no StateChanged/enabled=0 after disabling the button\n");
            g_object_unref(button);

            return 1;
        }

        if (!atspiStateIs(button, ATSPI_STATE_ENABLED, false)) {
            fprintf(stderr, "todo: --atspi: the disabled button still reports ATSPI_STATE_ENABLED\n");
            g_object_unref(button);

            return 1;
        }

        // The Action interface stays visible (the role has one), but the
        // disabled node must refuse the invocation instead of queueing work.
        AtspiAction* disabledAction = atspi_accessible_get_action(button);
        gboolean disabledInvoked = TRUE;

        if (disabledAction != nullptr) {
            disabledInvoked = atspi_action_do_action(disabledAction, 0, nullptr);
            g_object_unref(disabledAction);
        }

        if (disabledInvoked) {
            fprintf(stderr, "todo: --atspi: the disabled button accepted Action.DoAction\n");
            g_object_unref(button);

            return 1;
        }

        app.Add()->setDisabled(false);
        provider.publish(app);

        if (!waitForAtspi([&events] { return events.enabled > 0; })) {
            fprintf(stderr, "todo: --atspi: no StateChanged/enabled=1 after re-enabling the button\n");
            g_object_unref(button);

            return 1;
        }

        if (!atspiStateIs(button, ATSPI_STATE_ENABLED, true)) {
            fprintf(stderr, "todo: --atspi: the re-enabled button does not report ATSPI_STATE_ENABLED\n");
            g_object_unref(button);

            return 1;
        }

        // The entry is the second enabled source: disabling the String must
        // drop AT-SPI ENABLED on the entry, keep it in the tree with its value,
        // and refuse the editable action (EditableText.SetTextContents). The
        // Add action above already cleared the draft, so the value is whatever
        // the tree holds now; the refused write must not change it.
        const int disabledBeforeEntry = events.disabled;
        stl::Buffer valueBeforeRefusal;

        valueBeforeRefusal = app.Input()->Value();

        app.Input()->setDisabled(true);
        provider.publish(app);

        if (!waitForAtspi([&events, disabledBeforeEntry] { return events.disabled > disabledBeforeEntry; })) {
            fprintf(stderr, "todo: --atspi: no StateChanged/enabled=0 after disabling the entry\n");
            g_object_unref(button);

            return 1;
        }

        if (!atspiStateIs(refs.entry, ATSPI_STATE_ENABLED, false)) {
            fprintf(stderr, "todo: --atspi: the disabled entry still reports ATSPI_STATE_ENABLED\n");
            g_object_unref(button);

            return 1;
        }

        AtspiEditableText* disabledEditable = atspi_accessible_get_editable_text(refs.entry);

        if (disabledEditable == nullptr) {
            fprintf(stderr, "todo: --atspi: the disabled entry fell out of the EditableText interface\n");
            g_object_unref(button);

            return 1;
        }

        const gboolean refused = atspi_editable_text_set_text_contents(disabledEditable, "nope", nullptr);

        g_object_unref(disabledEditable);

        if (refused) {
            fprintf(stderr, "todo: --atspi: EditableText.SetTextContents was accepted on a disabled entry\n");
            g_object_unref(button);

            return 1;
        }

        if (cx::StringView(app.Input()->Value()) != stl::StringView(valueBeforeRefusal)) {
            fprintf(
                stderr,
                "todo: --atspi: the refused write changed the entry value to \"%.*s\"\n",
                (int)app.Input()->Value().length(),
                reinterpret_cast<char const*>(app.Input()->Value().data())
            );
            g_object_unref(button);

            return 1;
        }

        // Re-enabling restores ENABLED and leaves the value in place.
        app.Input()->setDisabled(false);
        provider.publish(app);

        if (!atspiStateIs(refs.entry, ATSPI_STATE_ENABLED, true)) {
            fprintf(stderr, "todo: --atspi: the re-enabled entry does not report ATSPI_STATE_ENABLED\n");
            g_object_unref(button);

            return 1;
        }

        // A name change on an existing node is the PropertyChange proof that
        // does not depend on a whole subtree appearing (the added row was new,
        // so its label's name was never a change of an existing node).
        app.setTitle(u8"Todos!");
        harness.pump();
        provider.publish(app);

        if (!waitForAtspi([&events] { return events.nameChanged > 0; })) {
            fprintf(stderr, "todo: --atspi: no PropertyChange/accessible-name after the title change\n");
            g_object_unref(button);

            return 1;
        }

        if (strcmp(events.lastName, "Todos!") != 0) {
            fprintf(stderr, "todo: --atspi: last accessible-name event is \"%s\", want \"Todos!\"\n", events.lastName);
            g_object_unref(button);

            return 1;
        }

        app.setTitle(u8"Todos");
        harness.pump();
        provider.publish(app);

        g_object_unref(button);
        static cx::A11ySnapshot snapshot;
        cx::buildA11ySnapshot(app, snapshot);

        printf(
            "todo atspi ok app=\"%s\" nodes=%u role=application frame=\"Todos\" button=\"Add\" extents=%d,%d,%d,%d "
            "focused=entry name=\"What needs doing?\" text=\"buy milk\" chars=%d rows=%u rows_after_remove=%u action=click "
            "write_frames=%llu cache_items=%u cache_after_add=%u cache_after_remove=%u cache_adds=%u cache_removes=%u "
            "cache_getitems=%llu cache_builds=%llu cache_walk_nodes=%u cache_walk_calls=%llu cache_property_calls=%llu "
            "insert_offset=%u insert_chars=%u insert_frames=%llu chars_after_insert=%d edit_text=\"%s\" "
            "delete_start=%u delete_chars=%u delete_frames=%llu "
            "caret_before=%d caret_offset=%d caret_frames=%llu caret_after_frames=%llu "
            "selection_start=%u selection_end=%u n_selections=%d selection_frames=%llu remove_selection_frames=%llu n_selections_after_remove=%d "
            "utf8_insert_chars=%d utf8_insert_frames=%llu utf8_delete_frames=%llu utf8_text=\"%s\" "
            "spans=insert:%u+%u,delete:%u+%u edit_frames=%llu "
            "events=focus,name,value,text,children,enabled,caret,selection cache=items,add,remove\n",
            atspiAppName,
            (unsigned)snapshot.nodeCount,
            (int)wantX,
            (int)wantY,
            (int)wantW,
            (int)wantH,
            (int)characterCount,
            (unsigned)rowsAfter,
            static_cast<unsigned>(model.count()),
            static_cast<unsigned long long>(writeFrames),
            cacheBefore.count,
            cacheAfterAdd.count,
            cacheAfterRemove.count,
            cacheSignals.added,
            cacheSignals.removed,
            static_cast<unsigned long long>(provider.cacheGets()),
            static_cast<unsigned long long>(provider.cacheBuilds()),
            walkNodes,
            static_cast<unsigned long long>(walkCalls),
            static_cast<unsigned long long>(perPropertyCalls),
            (unsigned)insertOffset,
            (unsigned)insertChars,
            static_cast<unsigned long long>(insertFrames),
            charsAfterInsert,
            editTextFinal,
            (unsigned)deleteStart,
            (unsigned)(deleteEnd - deleteStart),
            static_cast<unsigned long long>(deleteFrames),
            caretBefore,
            caretOffset,
            static_cast<unsigned long long>(caretFrames),
            static_cast<unsigned long long>(caretAfterFrames),
            (unsigned)selectionStart,
            (unsigned)selectionEnd,
            nSelections,
            static_cast<unsigned long long>(selectionFrames),
            static_cast<unsigned long long>(removeSelectionFrames),
            nSelectionsAfterRemove,
            utf8Chars,
            static_cast<unsigned long long>(utf8InsertFrames),
            static_cast<unsigned long long>(utf8DeleteFrames),
            utf8TextRead,
            (unsigned)insertOffset,
            (unsigned)insertChars,
            (unsigned)deleteStart,
            (unsigned)(deleteEnd - deleteStart),
            static_cast<unsigned long long>(
                caretFrames + insertFrames + deleteFrames + caretAfterFrames + selectionFrames + removeSelectionFrames + utf8InsertFrames + utf8DeleteFrames
            )
        );

        return 0;
    }
#endif

    int runHeadlessCheck(TodoPresentation const& presentation) {
        TodoHarness harness(todoDefaultWindow, TodoModel::defaultItemCapacity, &presentation);
        TodoApp& app = harness.app();
        TodoModel& model = harness.model();
        cx::ViewRoot& root = harness.scene().viewRoot();

        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: warm-up paint left the tree unsettled\n");
            return 1;
        }

        const u64 allocBase = model.memPool().allocations();

        // 1. Focus the input with a real click (focus is a tree change, one
        //    frame), then type a phrase: all key events coalesce into one frame.
        harness.click(harness.scene().screenCenter(app.Input()));
        const u64 focusFrames = harness.pump();
        const bool focused = root.focused() == app.Input();

        harness.typeText(u8"buy milk");
        const u64 typeFrames = harness.pump();
        const bool typed = app.Input()->Value() == cx::StringView(u8"buy milk");

        // 2. Enter submits the draft: one row, painted text.
        harness.key(cx::Key::Enter);
        const u64 submitFrames = harness.pump();
        const bool submitted = model.count() == 1u;
        const bool inputCleared = app.Input()->Value().empty();

        stl::Buffer dump;
        harness.lastFrame().toText(dump);
        const bool dumpHasText = containsText(dump, u8"\"buy milk\"");
        const bool dumpHasToggle = containsText(dump, u8"\"done\"");

        // 3. Add with an empty draft must not create a second row.
        harness.click(harness.scene().screenCenter(app.Add()));
        const u64 addFrames = harness.pump();
        const bool addRejectedEmpty = model.count() == 1u;

        // 4. Toggle the row through its button: model state, label and tone.
        TodoRow* row = harness.scene().rowView(0);
        const bool rowReady = row != nullptr && row->rowIndex() == 0u && row->toggleButton() != nullptr;

        if (!rowReady) {
            fprintf(stderr, "todo: the first list row is not bound to model row 0\n");
            return 1;
        }

        harness.click(harness.scene().screenCenter(row->toggleButton()));
        const u64 toggleFrames = harness.pump();
        const bool toggled = model.done(0u);

        stl::Buffer toggleDump;
        harness.lastFrame().toText(toggleDump);
        const bool dumpHasUndo = containsText(toggleDump, u8"\"undo\"");
        const bool dumpKeepsText = containsText(toggleDump, u8"\"buy milk\"");

        // 5. Delete the row through its button.
        harness.click(harness.scene().screenCenter(row->deleteButton()));
        const u64 deleteFrames = harness.pump();
        const bool deleted = model.count() == 0u;
        const u32 visibleAfterDelete = app.Items()->visibleRows();

        const u64 poolAllocDelta = model.memPool().allocations() - allocBase;

        // 6. Idle: zero frames, zero actions, zero pool allocations.
        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: idle gate precondition failed: frame work is still pending\n");
            return 1;
        }

        const u64 idleFramesBase = root.frame().frames();
        const u64 idleActionsBase = root.frame().actionsRun();
        const u64 idleAllocBase = model.memPool().allocations();
        const bool idleReady = harness.idleWait(selfCheckIdleMicros);
        const u64 idleFrames = root.frame().frames() - idleFramesBase;
        const u64 idleActions = root.frame().actionsRun() - idleActionsBase;
        const u64 idlePoolAllocDelta = model.memPool().allocations() - idleAllocBase;

        u32 failures = 0;

        const auto require = [&failures](bool ok, const char* what) {
            if (!ok) {
                fprintf(stderr, "todo: %s\n", what);
                ++failures;
            }
        };

        require(focused, "clicking the input did not focus it");
        require(withinInteractionBudget(focusFrames), "focus click was not 1..2 frames");
        require(withinInteractionBudget(typeFrames), "typing was not 1..2 frames");
        require(typed, "typed phrase did not reach the input");
        require(withinInteractionBudget(submitFrames), "submit was not 1..2 frames");
        require(submitted, "Enter did not add exactly one row");
        require(inputCleared, "submit did not clear the input");
        require(dumpHasText, "painted dump does not contain the submitted text");
        require(dumpHasToggle, "painted dump does not contain the toggle label");
        require(withinInteractionBudget(addFrames), "Add click was not 1..2 frames");
        require(addRejectedEmpty, "Add with an empty draft created a row");
        require(withinInteractionBudget(toggleFrames), "toggle was not 1..2 frames");
        require(toggled, "toggle did not change the model state");
        require(dumpHasUndo, "painted dump does not contain the toggled label");
        require(dumpKeepsText, "toggle lost the row text");
        require(withinInteractionBudget(deleteFrames), "delete was not 1..2 frames");
        require(deleted, "delete did not remove the row");
        require(visibleAfterDelete == 0u, "a deleted row is still bound to the viewport");
        require(poolAllocDelta == 0u, "an interaction allocated from the model pool");
        require(!idleReady, "idle wait reported a queued event");
        require(idleFrames == 0u, "idle window ran frames");
        require(idleActions == 0u, "idle window ran actions");
        require(idlePoolAllocDelta == 0u, "idle window allocated from the model pool");

        if (failures != 0u) {
            return 1;
        }

        printHeadlessSummary(1u, deleted ? 1u : 0u, focusFrames, typeFrames, submitFrames, addFrames, toggleFrames, deleteFrames, poolAllocDelta, idleFrames, idleActions, idlePoolAllocDelta);

        return 0;
    }

    void printBenchResult(char const* renderer, const TodoBenchResult& result) {
        printf(
            "todo bench ok renderer=%s canvas=%ux%u rows=%u steps=%u frames=%llu p50_us=%llu p95_us=%llu max_us=%llu "
            "arrange_p50_us=%llu arrange_p95_us=%llu paint_p50_us=%llu paint_p95_us=%llu "
            "raster_p50_us=%llu raster_p95_us=%llu raster_max_us=%llu rows_painted=%u rows_visible=%u rows_created=%u "
            "draw_commands=%u scroll_offset=%llu content_height=%llu\n",
            renderer,
            result.canvasWidth,
            result.canvasHeight,
            result.rows,
            result.steps,
            static_cast<unsigned long long>(result.frames),
            static_cast<unsigned long long>(result.p50Us),
            static_cast<unsigned long long>(result.p95Us),
            static_cast<unsigned long long>(result.maxUs),
            static_cast<unsigned long long>(result.arrangeP50Us),
            static_cast<unsigned long long>(result.arrangeP95Us),
            static_cast<unsigned long long>(result.paintP50Us),
            static_cast<unsigned long long>(result.paintP95Us),
            static_cast<unsigned long long>(result.rasterP50Us),
            static_cast<unsigned long long>(result.rasterP95Us),
            static_cast<unsigned long long>(result.rasterMaxUs),
            result.rowsPainted,
            result.rowsVisible,
            result.rowsCreated,
            result.drawCommands,
            static_cast<unsigned long long>(result.scrollOffset),
            static_cast<unsigned long long>(result.contentHeight)
        );
    }

    bool reportBench(char const* renderer, const TodoBenchResult& result) {
        printBenchResult(renderer, result);

        if (!todo_bench_detail::passed(result)) {
            fprintf(
                stderr,
                "todo: bench gate failed (renderer=%s): p95=%llu us (limit %llu), frames=%llu/%u, rows_created=%u, rows_visible=%u\n",
                renderer,
                static_cast<unsigned long long>(result.p95Us),
                static_cast<unsigned long long>(result.budgetUs),
                static_cast<unsigned long long>(result.frames),
                result.steps,
                result.rowsCreated,
                result.rowsVisible
            );
            return false;
        }

        return true;
    }

#if CX_TODO_GL
    void glBenchPresent(void* ctx, cx::DrawList const& list, cx::Canvas&) {
        auto* target = static_cast<todo_gl::GlTarget*>(ctx);

        target->draw(list);
        target->finish();
    }
#endif

    int runBench(bool fourK, TodoPresentation const& presentation) {
        cx::StubTextBackend stubBackend;
        cx::TextBackend& backend = presentation.backend != nullptr ? *presentation.backend : stubBackend;
        TodoBenchConfig config{};

        if (fourK) {
            config.canvas = cx::Size{3840.0f, 2160.0f};
            // B14: the limits and the software-GL rule live in mol/gl/budget.h;
            // the CPU rasterizer shares the hardware 60 fps budget at 4K.
            config.budgetUs = cx::gl::p95Budget60fpsUs;
            printf("budget: renderer=cpu p95_limit_us=%llu\n", static_cast<unsigned long long>(config.budgetUs));
        }

        int status = 0;

        if (!reportBench("cpu", runTodoBench(config, TodoBenchPresenter{&todoBenchPresentCpu, nullptr}, &presentation))) {
            status = 1;
        }

#if CX_TODO_GL
        if (status == 0 && fourK) {
            cx::sdl3glPreferOffscreen();
            todo_gl::GlTarget target;
            const i32 width = static_cast<i32>(config.canvas.w);
            const i32 height = static_cast<i32>(config.canvas.h);
            if (!target.init(width, height)) {
                fprintf(stderr, "todo: gl target init failed for the benchmark\n");
                return 1;
            }
            target.renderer.setTextBackend(&backend);

            // B14: the budget comes from the renderer that actually answered,
            // not from the platform: llvmpipe/softpipe/software fill 4K on the
            // CPU and are gated at 25 ms, a real GPU at 16.6 ms (60 fps). This
            // is the only place the decision is made; dev/accept.sh asserts the
            // limit printed here instead of hard-coding one.
            TodoBenchConfig glConfig = config;
            char const* glRenderer = target.surface.rendererString();
            char const* glVendor = reinterpret_cast<char const*>(cx::gl::api().GetString(cx::gl::Vendor));

            if (glRenderer == nullptr) {
                glRenderer = "";
            }
            if (glVendor == nullptr) {
                glVendor = "";
            }

            glConfig.budgetUs = cx::gl::p95BudgetUs(glRenderer, glVendor);
            printf(
                "budget: renderer=%s p95_limit_us=%llu gl_renderer=\"%s\" gl_vendor=\"%s\"\n",
                todo_gl::rendererName(),
                static_cast<unsigned long long>(glConfig.budgetUs),
                glRenderer,
                glVendor
            );

            const TodoBenchResult glResult = runTodoBench(glConfig, TodoBenchPresenter{&glBenchPresent, &target}, &presentation);
            if (!reportBench(todo_gl::rendererName(), glResult)) {
                status = 1;
            }
        }
#endif

        return status;
    }

    // ---- scaled CPU/GL comparison (B5) -----------------------------------
    //
    // The CPU rasterizer has no transform: it paints canvas pixels. A comparison
    // at a display density therefore needs both halves at that density — a
    // display list with its geometry multiplied by `scale` for the CPU, and the
    // logical list plus setContentScale(scale) + a physical FBO for the GPU. If
    // only the GPU is scaled, the comparison is "logical CPU vs magnified GPU",
    // which is exactly the state B5 removes.
#if CX_TODO_GL

    // Replays `source` into `out` with every coordinate multiplied by `scale`.
    // Clip commands are replayed as commands (the recorded effective clip is
    // recomputed by DrawList from the scaled stack), text spans stay borrowed.
    void scaleDisplayList(cx::DrawList const& source, cx::f32 scale, cx::DrawList& out) {
        out.clear();

        const auto scaledRect = [scale](cx::Rect value) noexcept {
            return cx::Rect{value.x * scale, value.y * scale, value.w * scale, value.h * scale};
        };
        const auto scaledPoint = [scale](cx::Point value) noexcept {
            return cx::Point{value.x * scale, value.y * scale};
        };

        for (size_t i = 0; i < source.size(); ++i) {
            const cx::DrawCommand& command = source.commands()[i];
            switch (command.kind) {
                case cx::DrawCommandKind::Rect:
                    out.rect(scaledRect(command.rect), command.color);
                    break;
                case cx::DrawCommandKind::Round:
                    out.round(scaledRect(command.rect), command.radius * scale, command.color);
                    break;
                case cx::DrawCommandKind::Text:
                    out.text(scaledPoint(command.point), command.text, command.color);
                    break;
                case cx::DrawCommandKind::Clip:
                    out.clip(scaledRect(command.rect));
                    break;
                case cx::DrawCommandKind::Unclip:
                    out.unclip();
                    break;
                case cx::DrawCommandKind::Image:
                    out.image(scaledRect(command.rect), command.image);
                    break;
            }
        }
    }

    // The CPU half of a density-aware comparison: the rasterizer always asks for
    // `defaultTextStyle()`, so the backend is wrapped to shape and measure at
    // `style.size * scale` — the same physical em the GL renderer rasterizes its
    // atlas at. `rasterize()` takes the already-shaped run, so it forwards.
    struct ScaledTextBackend final: cx::TextBackend {
        cx::TextBackend const* inner = nullptr;
        cx::f32 scale = 1.0f;

        ScaledTextBackend(cx::TextBackend const* source, cx::f32 density)
            : inner(source)
            , scale(density) {
        }

        bool match(stl::StringView family) const noexcept override {
            return inner->match(family);
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle style, cx::Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override {
            style.size *= scale;

            return inner->shape(text, style, glyphs, capacity);
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            return inner->rasterize(shaped, origin, mask, width, height, stride);
        }

        cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
            style.size *= scale;

            return inner->metrics(style);
        }
    };
#endif

    // B13: a shaped-run comparison scene. Two code points collapse into one
    // ligature glyph, Arabic joins inside a word and Arabic/Hebrew are RTL, so
    // the CPU paints the shaped outlines and the GPU atlas has to follow the
    // same glyph ids instead of the code points. Coordinates are logical
    // points: the scaled CPU list and the renderer's content scale both work
    // from here. The panel is a plain white background with dark text so the
    // pixel comparison does not depend on the theme.
    void paintScriptCompareScene(cx::DrawList& list, cx::TextBackend& backend) {
        list.rect(cx::Rect{0.0f, 0.0f, 800.0f, 600.0f}, cx::rgb(255, 255, 255));

        cx::f32 line = backend.metrics(cx::defaultTextStyle()).lineHeight;

        if (!(line >= 16.0f)) {
            line = 20.0f;
        }

        const cx::f32 step = line + 4.0f;
        // UTF-8: Latin ligatures, Arabic salaam / lam-alef / vocalized, mixed
        // bidi and Hebrew — all of them in DejaVu Sans coverage.
        const u8* samples[] = {
            u8"fi fl ffi office",
            u8"\u0633\u0644\u0627\u0645",
            u8"\u0644\u0627",
            u8"\u0633\u064E\u0644\u0627\u0645",
            u8"abc \u0633\u0644\u0627\u0645 xyz",
            u8"\u05E9\u05DC\u05D5\u05DD",
        };
        constexpr u32 sampleCount = sizeof(samples) / sizeof(samples[0]);

        // Every sample repeated down the canvas: the comparison mean over a
        // mostly white panel hides edge differences, and a shaped-vs-isolated
        // atlas differs only inside the ink. Enough rows make the joins move the
        // mean, while staying under the text-AA noise budget the 3 % edge gate
        // allows (that noise is identical for both atlases).
        u32 row = 0u;

        for (cx::f32 y = 32.0f; y < 400.0f; y += step, ++row) {
            const u8* sample = samples[row % sampleCount];
            size_t length = 0;

            while (sample[length] != u8'\0') {
                ++length;
            }

            list.text(cx::Point{24.0f, y}, stl::StringView{sample, length}, cx::rgb(16, 16, 16));
        }
    }

    // CPU vs GPU pixel comparison of one deterministic scene. Templated over the
    // target so the GL and the Vulkan halves share the scene, the tolerance and
    // the definition of "differing pixel": only the backend that produced the
    // pixels changes between `--compare` and `--compare --vk`. The scene is the
    // todo UI by default and the B13 shaped-run panel under `--script-scene`.
    template <typename Target>
    int runCompareWith(cx::f32 scale, bool scriptScene, Target& target, stl::StringView dumpPath, TodoPresentation const& presentation) {
        constexpr i32 width = 800;
        constexpr i32 height = 600;
        const i32 pixelWidth = static_cast<i32>(static_cast<cx::f32>(width) * scale + 0.5f);
        const i32 pixelHeight = static_cast<i32>(static_cast<cx::f32>(height) * scale + 0.5f);
        const cx::Size size{static_cast<float>(width), static_cast<float>(height)};

        TodoHarness harness(size, 20, &presentation);

        for (u32 i = 0; i < 20u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "item %u", static_cast<unsigned>(i));

            harness.model().add(cx::StringView(text, static_cast<size_t>(length)));
            if (i % 3u == 0u) {
                harness.model().toggle(i);
            }
        }

        harness.viewRoot().invalidate();
        harness.pump();
        harness.arrange();

        cx::DrawList& list = harness.lastFrame();
        harness.viewRoot().invalidate();
        list.clear();

        cx::TextBackend& backend = harness.viewRoot().textBackend();

        if (scriptScene) {
            paintScriptCompareScene(list, backend);
        } else {
            harness.viewRoot().paint(list);
        }

        if (scale != 1.0f && !cx::gl::scalesWithStyleSize(backend, scale)) {
            fprintf(
                stderr,
                "todo: --compare --scale=%g needs a text backend that scales with TextStyle::size (the installed one is size-invariant, so the CPU side cannot render at that density)\n",
                static_cast<double>(scale)
            );
            return 2;
        }

        // CPU: a physical-size canvas, the same list at physical geometry and the
        // backend at the same physical em.
        stl::Buffer pixels;
        pixels.grow(static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight) * 4u);
        std::memset(pixels.mutData(), 0, pixels.length());
        cx::Canvas canvas{pixelWidth, pixelHeight, pixelWidth * 4, static_cast<u8*>(pixels.mutData())};
        cx::DrawList scaledList;
        scaleDisplayList(list, scale, scaledList);
        ScaledTextBackend scaledBackend{&backend, scale};
        cx::rasterize(scaledList, canvas, &scaledBackend);

        if (!target.init(pixelWidth, pixelHeight)) {
            fprintf(stderr, "todo: --compare could not create the %s target: %s\n", target.renderer.backendName(), target.reason());

            return 1;
        }
        target.renderer.setTextBackend(&backend);
        // The renderer keeps the logical point size; only its viewport, scissor
        // and glyph rasterization follow the density.
        target.renderer.resize(width, height);
        target.renderer.setContentScale(scale);
        target.clear(cx::rgb(0, 0, 0));
        target.draw(list);
        target.finish();
        if (!target.read()) {
            fprintf(stderr, "todo: --compare could not read the %s framebuffer\n", target.renderer.backendName());

            return 1;
        }
        // Optional raw readback, so `dev/accept.sh` can `cmp` the classic and the
        // modern Vulkan path instead of trusting two tolerance statistics.
        if (!dumpPath.empty() && !target.writePixels(dumpPath)) {
            fprintf(stderr, "todo: --vk-dump could not write %.*s\n", static_cast<int>(dumpPath.length()), reinterpret_cast<char const*>(dumpPath.data()));

            return 1;
        }

        double sum = 0.0;
        size_t differing = 0;
        const size_t pixelsCount = static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight);

        for (i32 y = 0; y < pixelHeight; ++y) {
            const u8* row = canvas.row(y);

            for (i32 x = 0; x < pixelWidth; ++x) {
                const u8* cpu = row + static_cast<size_t>(x) * 4u;
                const cx::Color gpu = target.pixel(x, y);
                const int dr = static_cast<int>(cpu[0]) - static_cast<int>(gpu.r);
                const int dg = static_cast<int>(cpu[1]) - static_cast<int>(gpu.g);
                const int db = static_cast<int>(cpu[2]) - static_cast<int>(gpu.b);
                const int da = static_cast<int>(cpu[3]) - static_cast<int>(gpu.a);
                const int adr = dr < 0 ? -dr : dr;
                const int adg = dg < 0 ? -dg : dg;
                const int adb = db < 0 ? -db : db;
                const int ada = da < 0 ? -da : da;

                sum += static_cast<double>(adr + adg + adb + ada);
                if (adr > 32 || adg > 32 || adb > 32 || ada > 32) {
                    ++differing;
                }
            }
        }

        const double mean = sum / (static_cast<double>(pixelsCount) * 4.0);
        const double fraction = static_cast<double>(differing) / static_cast<double>(pixelsCount);
        const char* backendName = target.renderer.backendName();
        printf(
            "todo compare ok renderer=cpu,%s canvas=%dx%d scale=%.2f pixels=%zu mean_abs_diff=%.3f diff_fraction=%.4f %s=%s atlas_glyphs=%u atlas_size=%u scene=%s%s\n",
            target.rendererName(),
            pixelWidth,
            pixelHeight,
            static_cast<double>(scale),
            pixelsCount,
            mean,
            fraction,
            backendName,
            target.versionString(),
            target.renderer.atlasGlyphs(),
            target.renderer.atlasSize(),
            scriptScene ? "script" : "ui",
            target.extraSummary()
        );

        // The CPU rasterizer antialiases with exact area coverage, the GPU with a
        // one-pixel SDF; glyph edges therefore differ by design. The gate is on
        // the bulk: near-zero mean error and at most 3% edge pixels beyond 32.
        if (mean > 4.0 || fraction > 0.03) {
            fprintf(stderr, "todo: --compare outside tolerance: scale=%.2f mean=%.3f (max 4) fraction=%.4f (max 0.03)\n", static_cast<double>(scale), mean, fraction);

            return 1;
        }

        return 0;
    }

    int runCompare(cx::f32 scale, bool scriptScene, stl::StringView dumpPath, TodoPresentation const& presentation) {
#if CX_TODO_GL
        // Offscreen video: headless pixel comparison must not touch a desktop.
        cx::sdl3glPreferOffscreen();
        todo_gl::GlTarget target;

        return runCompareWith(scale, scriptScene, target, dumpPath, presentation);
#else
        fprintf(stderr, "todo: --compare needs a GL build (EGL headers not compiled in)\n");
        return 2;
#endif
    }

    // B11: the same scene through the Vulkan renderer, including the B13 shaped
    // run under `--script-scene`. An in-process environment without a usable ICD
    // is an honest SKIP, not a failure — the line names the reason (no loader,
    // no ICD, no graphics queue) and the exit code stays 0, so the acceptance
    // gate records "skip: ..." instead of going red on a host that simply has no
    // Vulkan. Windowed present is out of scope: this is the offscreen target plus
    // its readback.
    int runCompareVk(cx::f32 scale, bool scriptScene, stl::StringView dumpPath, TodoPresentation const& presentation) {
#if CX_TODO_VK
        if (!cx::vk::available()) {
            printf("todo compare skip renderer=cpu,vk reason=%s\n", cx::vk::unavailableReason());

            return 0;
        }
        todo_vk::VkTarget target;

        return runCompareWith(scale, scriptScene, target, dumpPath, presentation);
#else
        (void)scale;
        (void)scriptScene;
        printf("todo compare skip renderer=cpu,vk reason=this build has no Vulkan headers\n");

        return 0;
#endif
    }

    // B27: one scene, one process-wide device, two recorders. The classic
    // render pass and the modern dynamic-rendering path must produce the same
    // readback bytes — not the same statistics. A missing transition, a
    // different clear or a different blend shows up as a byte diff here, and
    // the gate treats any diff as a bug.
    int runVkIdentity(TodoPresentation const& presentation) {
#if CX_TODO_VK
        if (!cx::vk::available()) {
            printf("todo vk identity skip renderer=cpu,vk reason=%s\n", cx::vk::unavailableReason());

            return 0;
        }
        // A device without dynamic rendering (dzn is Vulkan 1.2) has nothing to
        // compare: the classic path is the only one there, and that SKIP is
        // honest rather than a fabricated pass.
        const cx::vk::route::Caps caps = cx::vk::deviceCaps();
        if (!cx::vk::route::supported(cx::vk::route::Path::Dynamic, caps)) {
            char version[16];

            cx::vk::apiVersionText(version, sizeof(version));
            printf(
                "todo vk identity skip renderer=cpu,vk reason=device is Vulkan %s without dynamic rendering: %s\n",
                version,
                cx::vk::route::unsupportedReason(cx::vk::route::Path::Dynamic, caps)
            );

            return 0;
        }

        constexpr i32 width = 320;
        constexpr i32 height = 240;
        const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
        cx::StubTextBackend stubBackend;
        cx::TextBackend& backend = presentation.backend != nullptr ? *presentation.backend : stubBackend;

        // One list, painted twice: rectangles, an SDF round, a translucent fill
        // and text (the atlas upload path), so the comparison covers the clear,
        // the blend, the scissor and the texture binding.
        cx::DrawList list;
        list.rect(cx::Rect{0.0f, 0.0f, 320.0f, 32.0f}, cx::rgb(40, 44, 52));
        list.round(cx::Rect{20.0f, 56.0f, 80.0f, 56.0f}, 12.0f, cx::rgb(90, 160, 220));
        list.rect(cx::Rect{140.0f, 64.0f, 120.0f, 40.0f}, cx::rgba(200, 120, 60, 160));
        list.text(cx::Point{20.0f, 150.0f}, u8"identity classic vs dynamic", cx::rgb(255, 255, 255));
        list.text(cx::Point{20.0f, 190.0f}, u8"same bytes, one device", cx::rgb(120, 200, 120));

        stl::Buffer classicPixels;
        {
            todo_vk::VkTarget target;
            if (!target.init(width, height, cx::vk::route::Request::Classic)) {
                fprintf(stderr, "todo: --vk-identity could not create the classic target: %s\n", target.reason());

                return 1;
            }
            target.renderer.setTextBackend(&backend);
            target.clear(cx::rgb(16, 18, 24));
            target.draw(list);
            target.finish();
            if (!target.read()) {
                fprintf(stderr, "todo: --vk-identity could not read the classic framebuffer\n");

                return 1;
            }
            classicPixels.grow(bytes);
            std::memcpy(classicPixels.mutData(), target.target.pixels(), bytes);
        }

        todo_vk::VkTarget modern;
        if (!modern.init(width, height, cx::vk::route::Request::Dynamic)) {
            fprintf(stderr, "todo: --vk-identity could not create the dynamic target: %s\n", modern.reason());

            return 1;
        }
        modern.renderer.setTextBackend(&backend);
        modern.clear(cx::rgb(16, 18, 24));
        modern.draw(list);
        modern.finish();
        if (!modern.read()) {
            fprintf(stderr, "todo: --vk-identity could not read the dynamic framebuffer\n");

            return 1;
        }

        const auto* classicBytes = static_cast<const u8*>(classicPixels.data());
        const auto* modernBytes = static_cast<const u8*>(modern.target.pixels());
        size_t diff = 0;
        int maxDiff = 0;

        for (size_t i = 0; i < bytes; ++i) {
            if (classicBytes[i] != modernBytes[i]) {
                ++diff;
                const int delta = static_cast<int>(classicBytes[i]) - static_cast<int>(modernBytes[i]);
                const int magnitude = delta < 0 ? -delta : delta;

                if (magnitude > maxDiff) {
                    maxDiff = magnitude;
                }
            }
        }

        char versionText[16];
        char features[64];

        cx::vk::apiVersionText(versionText, sizeof(versionText));
        cx::vk::featureText(cx::vk::route::Path::Dynamic, features, sizeof(features));

        printf(
            "todo vk identity ok renderer=cpu,vk bytes=%zu diff=%zu max_diff=%d path=classic,dynamic vk_api=%s vk_features=%s\n",
            bytes,
            diff,
            maxDiff,
            versionText,
            features
        );

        if (diff != 0u) {
            fprintf(stderr, "todo: --vk-identity classic and dynamic readbacks differ (%zu of %zu bytes)\n", diff, bytes);

            return 1;
        }

        return 0;
#else
        printf("todo vk identity skip renderer=cpu,vk reason=this build has no Vulkan headers\n");

        return 0;
#endif
    }

    // Interactive window: the same scene as the headless check, real font, a
    // real SDL3 window, and an idle loop that sleeps in Host::wait instead of
    // spinning.
    u64 heapInUse() noexcept {
#if defined(__GLIBC__)
        return static_cast<u64>(mallinfo2().uordblks);
#else
        return 0;
#endif
    }

    // M3: proves the interactive GL path is idle when nothing happens. An SDL
    // offscreen window holds the GL context; one warmed frame is drawn through
    // GlRenderer, then the loop only waits (no paints, no actions, no pool
    // allocations). One machine-readable line, non-zero on any idle work.
    int runGlIdle(TodoPresentation const& presentation) {
#if CX_TODO_GL
        cx::StubTextBackend stubBackend;
        cx::TextBackend& backend = presentation.backend != nullptr ? *presentation.backend : stubBackend;
        cx::sdl3glPreferOffscreen();

        cx::SDL3Host host(cx::HostConfig{u8"cxmol todo gl-idle", todoDefaultWindow, 1.0f});

        if (!host.available()) {
            fprintf(stderr, "todo: --gl-idle needs an SDL3 window (offscreen driver)\n");
            return 2;
        }
        if (!host.enableGl()) {
            fprintf(stderr, "todo: --gl-idle could not create a GL context\n");
            return 2;
        }

        cx::gl::GlRenderer renderer;

        if (!renderer.init(*host.glSurface())) {
            fprintf(stderr, "todo: --gl-idle could not initialise the GL renderer\n");
            return 2;
        }
        renderer.setTextBackend(&backend);

        TodoHarness harness(host.size(), 16, &presentation);

        for (u32 i = 0; i < 16u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "gl item %u", static_cast<unsigned>(i));

            harness.model().add(cx::StringView(text, static_cast<size_t>(length)));
        }

        cx::ViewRoot& root = harness.viewRoot();
        cx::DrawList& list = harness.lastFrame();

        root.invalidate();
        harness.pump();

        u64 frames = 0;
        u64 presentedRects = 0;

        for (u32 i = 0; i < 3u; ++i) {
            harness.arrange();
            root.invalidate();
            list.clear();
            if (!root.paint(list)) {
                break;
            }

            cx::Damage taken{};
            root.takeDamage(taken);
            presentedRects += static_cast<u64>(taken.count());
            renderer.draw(list, taken.rects(), taken.count());
            host.glSurface()->swap();
            ++frames;
        }

        const u64 allocBase = heapInUse();
        u64 idleFrames = 0;
        u64 idleActions = 0;

        for (u32 i = 0; i < 50u; ++i) {
            cx::Event event;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    continue;
                }

                ++idleActions;
                root.handle(event);
            }

            if (root.frameNeeded()) {
                ++idleFrames;
                list.clear();
                if (root.paint(list)) {
                    renderer.draw(list);
                    host.glSurface()->swap();
                } else {
                    root.frame().run();
                }
            }

            host.wait(cx::nowUs() + 2000u);
        }

        const u64 idleAllocDelta = heapInUse() - allocBase;

        printf(
            "todo gl-idle ok frames=%llu idle_frames=%llu idle_actions=%llu idle_pool_alloc_delta=%llu presented_rects=%llu renderer=%s\n",
            static_cast<unsigned long long>(frames),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idleAllocDelta),
            static_cast<unsigned long long>(presentedRects),
            todo_gl::rendererName()
        );

        return (frames > 0u && idleFrames == 0u && idleActions == 0u && idleAllocDelta == 0u) ? 0 : 1;
#else
        fprintf(stderr, "todo: --gl-idle needs a GL build\n");
        return 2;
#endif
    }

#if !defined(_WIN32)
    // B15: one interactive session on a real display. Unlike --gl-idle this
    // never selects the offscreen SDL driver: the window is created visible and
    // OpenGL-capable (HostConfig::gl), frames go through GlRenderer and are
    // presented with real swap() calls, and the last frame is read back from the
    // GL back buffer before its swap, so the BMP is the frame the compositor
    // was handed. The idle window then blocks in SDL_WaitEventTimeout, exactly
    // like the interactive loop. dev/live.sh samples /proc/<pid>/stat across the
    // idle window and owns the CPU verdict; this function prints the frame,
    // swap and idle counters and the capture extent.
    int runLiveIdle(stl::StringView bmpPath, TodoPresentation const& presentation) {
#if CX_TODO_GL
        cx::StubTextBackend stubBackend;
        cx::TextBackend& backend = presentation.backend != nullptr ? *presentation.backend : stubBackend;
        cx::SDL3Host host(cx::HostConfig{u8"cxmol-live", cx::Size{960.0f, 600.0f}, 1.0f, true});

        if (!host.available()) {
            fprintf(stderr, "todo: --live-idle needs a real SDL3 display (no window was created)\n");
            return 2;
        }

        const stl::StringView driver = host.videoDriver();

        if (driver.empty() || driver == u8"offscreen") {
            fprintf(stderr, "todo: --live-idle refuses the '%s' video driver (it is not a real display)\n", driver.empty() ? "none" : reinterpret_cast<char const*>(driver.data()));
            return 2;
        }

        // Explicit, like Win32Host::show(): the window must be on screen, not
        // only created, for the swap counts below to mean anything.
        host.show();

        if (!host.enableGl() || host.glSurface() == nullptr) {
            fprintf(stderr, "todo: --live-idle could not create a window GL context (driver=%.*s)\n", static_cast<int>(driver.length()), reinterpret_cast<char const*>(driver.data()));
            return 2;
        }

        cx::gl::GlRenderer renderer;

        if (!renderer.init(*host.glSurface())) {
            fprintf(stderr, "todo: --live-idle could not initialise the GL renderer\n");
            return 2;
        }

        renderer.setTextBackend(&backend);

        const cx::Size logical = host.size();

        renderer.resize(static_cast<i32>(logical.w + 0.5f), static_cast<i32>(logical.h + 0.5f));
        renderer.setContentScale(host.dpiScale());

        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);

        for (u32 i = 0; i < 8u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "live item %u", static_cast<unsigned>(i));

            scene.model().add(cx::StringView(text, static_cast<size_t>(length)));
        }
        scene.model().toggle(1u);
        scene.arrange(logical);

        cx::ViewRoot& root = scene.viewRoot();
        cx::DrawList list;
        stl::Buffer rgba;
        u64 frames = 0;
        u64 presentedRects = 0;
        bool readBack = false;

        constexpr u32 warmFrames = 4u;

        for (u32 i = 0; i < warmFrames; ++i) {
            scene.arrange(logical);
            root.invalidate();
            list.clear();
            if (!root.paint(list)) {
                break;
            }

            cx::Damage taken{};

            root.takeDamage(taken);
            presentedRects += static_cast<u64>(taken.count());
            renderer.draw(list, taken.rects(), taken.count());

            // The back buffer holds this frame only until swap(): read it here
            // so the capture is exactly what the compositor is handed.
            if (i + 1u == warmFrames) {
                readBack = host.readGlPixels(rgba);
            }

            host.glSurface()->swap();
            ++frames;
        }

        const u64 swaps = host.glSwapCount();
        const cx::Size pixelSize = host.pixelSize();
        const i32 width = pixelSize.w > 0.0f ? static_cast<i32>(pixelSize.w + 0.5f) : 0;
        const i32 height = pixelSize.h > 0.0f ? static_cast<i32>(pixelSize.h + 0.5f) : 0;

        if (frames == 0u || swaps != frames) {
            fprintf(stderr, "todo: --live-idle presented no frame (frames=%llu swaps=%llu)\n", static_cast<unsigned long long>(frames), static_cast<unsigned long long>(swaps));
            return 1;
        }
        if (!readBack || width <= 0 || height <= 0) {
            fprintf(stderr, "todo: --live-idle could not read the GL back buffer\n");
            return 1;
        }

        const cx::Canvas canvas{width, height, width * 4, static_cast<u8*>(rgba.mutData())};
        const u8* first = canvas.row(0);
        u64 nonblank = 0;

        for (i32 y = 0; y < canvas.height; ++y) {
            const u8* row = canvas.row(y);

            for (i32 x = 0; x < canvas.width; ++x) {
                const u8* pixel = row + static_cast<size_t>(x) * 4u;

                if (pixel[0] != first[0] || pixel[1] != first[1] || pixel[2] != first[2]) {
                    ++nonblank;
                }
            }
        }

        if (nonblank == 0u) {
            fprintf(stderr, "todo: --live-idle read a uniform GL frame\n");
            return 1;
        }

        if (!bmpPath.empty() && !writeBmpFile(bmpPath, canvas)) {
            fprintf(stderr, "todo: --live-idle could not write the BMP to %.*s\n", static_cast<int>(bmpPath.length()), reinterpret_cast<char const*>(bmpPath.data()));
            return 1;
        }

        char const* glVersion = "?";

#if CX_SDL_GL_COMPILED_IN
        if (auto* surface = static_cast<cx::Sdl3GlSurface*>(host.glSurface()); surface != nullptr) {
            glVersion = surface->versionString();
        }
#endif

        printf(
            "todo live-ready platform=%.*s window=cxmol-live size=%dx%d pixels=%dx%d frames=%llu swaps=%llu presented_rects=%llu nonblank=%llu bmp=%.*s renderer=%s gl=%s\n",
            static_cast<int>(driver.length()),
            reinterpret_cast<char const*>(driver.data()),
            static_cast<int>(logical.w + 0.5f),
            static_cast<int>(logical.h + 0.5f),
            width,
            height,
            static_cast<unsigned long long>(frames),
            static_cast<unsigned long long>(swaps),
            static_cast<unsigned long long>(presentedRects),
            static_cast<unsigned long long>(nonblank),
            static_cast<int>(bmpPath.length()),
            reinterpret_cast<char const*>(bmpPath.data()),
            todo_gl::rendererName(),
            glVersion
        );
        fflush(stdout);

        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: --live-idle warm-up left the tree unsettled\n");
            return 1;
        }

        constexpr u64 liveIdleMicros = 6000000u;

        const i64 heapBase = static_cast<i64>(heapInUse());
        const u64 poolBase = scene.model().memPool().allocations();
        const u64 frameBase = root.frame().frames();
        const u64 actionBase = root.frame().actionsRun();
        const u64 swapBase = host.glSwapCount();
        u64 idleEvents = 0;
        const u64 idleStart = cx::nowUs();

        for (;;) {
            const u64 elapsed = cx::nowUs() - idleStart;

            if (elapsed >= liveIdleMicros) {
                break;
            }

            // One blocking wait for the rest of the window, like the interactive
            // loop's Host::wait(nextDeadline()): a quiet window wakes once at the
            // end instead of every 100 ms, so the /proc sample can only see the
            // idle path, not a polling loop of our own.
            const bool eventReady = host.wait(idleStart + liveIdleMicros);
            cx::Event event;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    continue;
                }
                ++idleEvents;
                root.handle(event);
            }

            if (root.frameNeeded()) {
                scene.arrange(logical);
                list.clear();
                if (root.paint(list)) {
                    cx::Damage taken{};

                    root.takeDamage(taken);
                    renderer.draw(list, taken.rects(), taken.count());
                    host.glSurface()->swap();
                } else {
                    root.frame().run();
                }
            }

            if (!eventReady) {
                break;
            }
        }

        const u64 idleMicros = cx::nowUs() - idleStart;
        const u64 idleFrames = root.frame().frames() - frameBase;
        const u64 idleActions = root.frame().actionsRun() - actionBase;
        const u64 idlePoolAllocDelta = scene.model().memPool().allocations() - poolBase;
        const i64 idleHeapDelta = static_cast<i64>(heapInUse()) - heapBase;
        const u64 idleSwaps = host.glSwapCount() - swapBase;
        // A real desktop may deliver pointer motion over the window during the
        // sample; that is input, so a hover frame is expected. With no input at
        // all the window must do nothing. Pool allocations are the allocator
        // gate everywhere; the heap delta is reported (SDL may lazily allocate
        // its event machinery once) but never asserted.
        const bool quiet = idleEvents == 0u;
        const bool ok = idlePoolAllocDelta == 0u && idleSwaps <= idleFrames && (!quiet || (idleFrames == 0u && idleSwaps == 0u));

        printf(
            "todo live-idle ok idle_ms=%llu idle_frames=%llu idle_actions=%llu idle_events=%llu idle_pool_alloc_delta=%llu idle_heap_delta=%lld idle_swaps=%llu\n",
            static_cast<unsigned long long>(idleMicros / 1000u),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(idleEvents),
            static_cast<unsigned long long>(idlePoolAllocDelta),
            static_cast<long long>(idleHeapDelta),
            static_cast<unsigned long long>(idleSwaps)
        );

        return ok ? 0 : 1;
#else
        (void)bmpPath;
        fprintf(stderr, "todo: --live-idle needs a GL build\n");
        return 2;
#endif
    }
#endif

    struct GateCanvas {
        stl::Buffer pixels;
        cx::Canvas canvas{0, 0, 0, nullptr};
        i32 lastWidth = 0;
        i32 lastHeight = 0;

        void resize(cx::Size size) {
            const i32 width = static_cast<i32>(size.w);
            const i32 height = static_cast<i32>(size.h);

            if (width == lastWidth && height == lastHeight) {
                return;
            }

            lastWidth = width;
            lastHeight = height;
            const i32 stride = width > 0 ? width * 4 : 0;
            const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(height > 0 ? height : 0);

            if (bytes == 0) {
                canvas = cx::Canvas{0, 0, 0, nullptr};
                return;
            }

            pixels.zero(bytes);
            canvas = cx::Canvas{width, height, stride, static_cast<u8*>(pixels.mutData())};
        }
    };

    // CPU present at the window's physical density. A logical canvas on a HiDPI
    // window is stretched by the window system (COLORONCOLOR, i.e. nearest
    // neighbour), so every stroke becomes a 1.25 px block and text reads as
    // pixelated; instead the display list is scaled and rasterized into a
    // physical canvas and presented 1:1. The 100% path is untouched: same
    // canvas, same rasterize, same partial present.
    void presentCpu(cx::Host& host, cx::DrawList const& list, GateCanvas& frame, cx::DrawList& scratch, cx::TextBackend& backend) {
        // The ratio the host actually presents at, not a cached DPI hint: a
        // hidden or just-shown window can report 96 for a moment, and the pixels
        // are the ground truth.
        const cx::Size pixels = host.pixelSize();
        const cx::Size logical = host.size();
        cx::f32 scale = host.dpiScale();

        if (logical.w > 0.0f && pixels.w > 0.0f && logical.h > 0.0f && pixels.h > 0.0f) {
            const cx::f32 ratioW = pixels.w / logical.w;
            const cx::f32 ratioH = pixels.h / logical.h;

            if (ratioW > 1.0f || ratioH > 1.0f) {
                scale = ratioW > ratioH ? ratioW : ratioH;
            }
        }

        if (!(scale > 1.0f)) {
            frame.resize(host.size());
            cx::rasterize(list, frame.canvas, &backend);
            host.present(frame.canvas);
            return;
        }

        // The geometry scales with the list; ScaledTextBackend asks the backend
        // for a physical em. A backend that ignores TextStyle::size (the stub)
        // then magnifies its logical mask, exactly like it does under the GL
        // renderer, instead of leaving the text at its logical size.
        scaleDisplayList(list, scale, scratch);
        ScaledTextBackend scaled{&backend, scale};
        frame.resize(pixels);
        cx::rasterize(scratch, frame.canvas, &scaled);
        host.present(frame.canvas);
    }

    // `--shot=<path>`: the same todo scene, painted by the CPU rasterizer through
    // the platform's text backend, written as a BMP. Portable on purpose: it is
    // the cross-platform screenshot (Linux Pango/FreeType vs Windows DirectWrite)
    // and it needs no window, no display and no GPU. `--scale` renders it at a
    // display density, exactly like the comparison gate does.
    int runShot(stl::StringView path, cx::f32 scale, TodoPresentation const& presentation) {
        constexpr i32 width = 1000;
        constexpr i32 height = 700;
        const i32 pixelWidth = static_cast<i32>(static_cast<cx::f32>(width) * scale + 0.5f);
        const i32 pixelHeight = static_cast<i32>(static_cast<cx::f32>(height) * scale + 0.5f);
        const cx::Size logical{static_cast<float>(width), static_cast<float>(height)};

        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);

        for (u32 i = 0; i < 6u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "item %u", static_cast<unsigned>(i));

            scene.model().add(stl::StringView(text, static_cast<size_t>(length)));
        }
        scene.model().toggle(1u);
        scene.arrange(logical);

        cx::ViewRoot& root = scene.viewRoot();
        root.invalidate();

        cx::DrawList list;

        if (!root.paint(list)) {
            fprintf(stderr, "todo: --shot could not paint a frame\n");
            return 1;
        }

        cx::DrawList scaled;
        scaleDisplayList(list, scale, scaled);

        stl::Buffer pixels;
        pixels.grow(static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight) * 4u);
        std::memset(pixels.mutData(), 0, pixels.length());
        cx::Canvas canvas{pixelWidth, pixelHeight, pixelWidth * 4, static_cast<u8*>(pixels.mutData())};
        ScaledTextBackend backend{&scene.viewRoot().textBackend(), scale};

        cx::rasterize(scaled, canvas, &backend);

#if defined(_WIN32)
        const bool written = cx::Win32Host::writeBmp(path, canvas);
#else
        const bool written = writeBmpFile(path, canvas);
#endif

        if (!written) {
            fprintf(stderr, "todo: --shot could not write the BMP to %.*s\n", static_cast<int>(path.length()), reinterpret_cast<char const*>(path.data()));
            return 1;
        }

        printf(
            "todo shot ok path=%.*s canvas=%dx%d scale=%.2f\n",
            static_cast<int>(path.length()),
            reinterpret_cast<char const*>(path.data()),
            canvas.width,
            canvas.height,
            static_cast<double>(scale)
        );

        return 0;
    }

#if defined(_WIN32)
    // ---- Windows interactive-host gates -----------------------------------

    // Same fixed-buffer canvas as runInteractive, owned by a gate so a frame
    // never allocates.
    // Host Key -> Windows virtual-key code for the scripted sequence. Posted
    // messages go through the same translation as real keys, so the gate
    // exercises wndProc and not a test-only event queue.
    WPARAM virtualKey(cx::Key key) noexcept {
        if (key >= cx::Key::A && key <= cx::Key::Z) {
            return static_cast<WPARAM>('A' + (static_cast<u16>(key) - static_cast<u16>(cx::Key::A)));
        }
        if (key >= cx::Key::Digit0 && key <= cx::Key::Digit9) {
            return static_cast<WPARAM>('0' + (static_cast<u16>(key) - static_cast<u16>(cx::Key::Digit0)));
        }

        switch (key) {
            case cx::Key::Space:
                return VK_SPACE;
            case cx::Key::Enter:
                return VK_RETURN;
            case cx::Key::Tab:
                return VK_TAB;
            case cx::Key::Escape:
                return VK_ESCAPE;
            case cx::Key::Backspace:
                return VK_BACK;
            default:
                return 0;
        }
    }

    // `--win32-idle [--gl]`: the headless self-check's scripted sequence,
    // driven through a real (hidden, never activated) Win32Host. Input is
    // posted as real window messages, every painted frame goes through
    // present() (CPU) or GlRenderer::draw + swap (--gl), and the idle window
    // blocks in Win32Host::wait (MsgWaitForMultipleObjects, so it pumps messages
    // instead of sleeping) with an empty queue. Exactly one machine-readable
    // line; any idle frame/action/allocation, a frame outside the 1..2 budget
    // or a failed scripted assertion exits non-zero.
    int runWin32Idle(bool useGl, TodoPresentation const& presentation) {
        cx::StubTextBackend stubBackend;
        cx::TextBackend& backend = presentation.backend != nullptr ? *presentation.backend : stubBackend;
        cx::Win32Host host(cx::HostConfig{u8"cxmol todo win32-idle", todoDefaultWindow, 1.0f});

        if (!host.available()) {
            fprintf(stderr, "todo: --win32-idle needs a real Win32 window\n");
            return 2;
        }

        // --gl: the real windowed WGL surface (default framebuffer, SwapBuffers).
        // The scene stays laid out in logical points; the renderer scales its
        // viewport to the physical client pixels.
        cx::gl::GlRenderer glRenderer;
        bool glReady = false;

        if (useGl) {
            if (!host.enableGl() || host.glSurface() == nullptr || !glRenderer.init(*host.glSurface())) {
                fprintf(stderr, "todo: --win32-idle --gl could not create a window GL surface\n");
                return 2;
            }

            glRenderer.setTextBackend(&backend);
            glRenderer.setContentScale(host.dpiScale());
            glRenderer.resize(static_cast<i32>(host.size().w), static_cast<i32>(host.size().h));
            glReady = true;
        }

        HWND window = static_cast<HWND>(host.windowHandle());
        const cx::f32 scale = host.dpiScale();

        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);
        TodoApp& app = scene.app();
        TodoModel& model = scene.model();
        cx::ViewRoot& root = scene.viewRoot();
        cx::DrawList drawList;
        cx::DrawList scaledList;
        GateCanvas frame;

        const auto pump = [&]() -> u64 {
            cx::Event event;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    continue;
                }
                if (event.type == cx::EventType::Resize) {
                    frame.resize(event.size);
                    if (glReady) {
                        glRenderer.resize(static_cast<i32>(event.size.w), static_cast<i32>(event.size.h));
                        glRenderer.setContentScale(host.dpiScale());
                    }
                    root.invalidate();
                    continue;
                }
                root.handle(event);
            }

            u64 presents = 0;

            while (root.frameNeeded()) {
                scene.arrange(host.size());
                drawList.clear();

                if (root.paint(drawList)) {
                    if (glReady) {
                        cx::Damage taken{};
                        root.takeDamage(taken);
                        glRenderer.draw(drawList, taken.rects(), taken.count());
                        host.glSurface()->swap();
                    } else {
                        presentCpu(host, drawList, frame, scaledList, scene.viewRoot().textBackend());
                    }
                    ++presents;
                } else {
                    root.frame().run();
                }
            }

            return presents;
        };

        const auto click = [&](cx::Point point) {
            auto x = static_cast<LONG>(point.x * scale + 0.5f);
            auto y = static_cast<LONG>(point.y * scale + 0.5f);
            LPARAM at = MAKELPARAM(static_cast<WORD>(x), static_cast<WORD>(y));

            PostMessageW(window, WM_MOUSEMOVE, 0, at);
            PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, at);
            PostMessageW(window, WM_LBUTTONUP, 0, at);
        };

        const auto key = [&](cx::Key code) {
            const WPARAM vk = virtualKey(code);

            if (vk == 0) {
                return;
            }

            PostMessageW(window, WM_KEYDOWN, vk, 0);
            PostMessageW(window, WM_KEYUP, vk, 0);
        };

        const auto typeText = [&key](stl::StringView text) {
            for (u8 ch : text) {
                if (ch >= u8'a' && ch <= u8'z') {
                    key(static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(ch - u8'a')));
                } else if (ch >= u8'A' && ch <= u8'Z') {
                    key(static_cast<cx::Key>(static_cast<u16>(cx::Key::A) + static_cast<u16>(ch - u8'A')));
                } else if (ch >= u8'0' && ch <= u8'9') {
                    key(static_cast<cx::Key>(static_cast<u16>(cx::Key::Digit0) + static_cast<u16>(ch - u8'0')));
                } else if (ch == u8' ') {
                    key(cx::Key::Space);
                }
            }
        };

        // Warm up like TodoHarness's constructor: size the canvas, arrange and
        // settle the initial frame, then drain creation messages.
        frame.resize(host.size());
        scene.arrange(host.size());
        pump();
        host.clearFrameNeeded();

        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: --win32-idle warm-up paint left the tree unsettled\n");
            return 1;
        }

        const u64 allocBase = model.memPool().allocations();
        u64 frames = 0;

        click(scene.screenCenter(app.Input()));
        const u64 focusFrames = pump();
        frames += focusFrames;
        const bool focused = root.focused() == app.Input();

        typeText(u8"buy milk");
        const u64 typeFrames = pump();
        frames += typeFrames;
        const bool typed = app.Input()->Value() == cx::StringView(u8"buy milk");

        key(cx::Key::Enter);
        const u64 submitFrames = pump();
        frames += submitFrames;
        const bool submitted = model.count() == 1u;
        const bool inputCleared = app.Input()->Value().empty();

        stl::Buffer dump;
        drawList.toText(dump);
        const bool dumpHasText = containsText(dump, u8"\"buy milk\"");
        const bool dumpHasToggle = containsText(dump, u8"\"done\"");

        click(scene.screenCenter(app.Add()));
        const u64 addFrames = pump();
        frames += addFrames;
        const bool addRejectedEmpty = model.count() == 1u;

        TodoRow* row = scene.rowView(0);
        const bool rowReady = row != nullptr && row->rowIndex() == 0u && row->toggleButton() != nullptr;

        if (!rowReady) {
            fprintf(stderr, "todo: the first list row is not bound to model row 0\n");
            return 1;
        }

        click(scene.screenCenter(row->toggleButton()));
        const u64 toggleFrames = pump();
        frames += toggleFrames;
        const bool toggled = model.done(0u);

        stl::Buffer toggleDump;
        drawList.toText(toggleDump);
        const bool dumpHasUndo = containsText(toggleDump, u8"\"undo\"");
        const bool dumpKeepsText = containsText(toggleDump, u8"\"buy milk\"");

        click(scene.screenCenter(row->deleteButton()));
        const u64 deleteFrames = pump();
        frames += deleteFrames;
        const bool deleted = model.count() == 0u;
        const u32 visibleAfterDelete = app.Items()->visibleRows();

        const u64 poolAllocDelta = model.memPool().allocations() - allocBase;

        if (!idlePreconditionsHold(root)) {
            fprintf(stderr, "todo: --win32-idle idle precondition failed: frame work is still pending\n");
            return 1;
        }

        const u64 idleFramesBase = root.frame().frames();
        const u64 idleActionsBase = root.frame().actionsRun();
        const u64 idleAllocBase = model.memPool().allocations();
        const u64 idleGlSwapsBase = host.glSwapCount();
        const bool idleReady = host.wait(cx::nowUs() + selfCheckIdleMicros);
        const u64 idleFrames = root.frame().frames() - idleFramesBase;
        const u64 idleActions = root.frame().actionsRun() - idleActionsBase;
        const u64 idlePoolAllocDelta = model.memPool().allocations() - idleAllocBase;
        const u64 idleGlSwaps = host.glSwapCount() - idleGlSwapsBase;

        const u64 interactionFrames[] = {focusFrames, typeFrames, submitFrames, addFrames, toggleFrames, deleteFrames};
        u64 clickLow = interactionFrames[0];
        u64 clickHigh = interactionFrames[0];

        for (u64 value : interactionFrames) {
            if (value < clickLow) {
                clickLow = value;
            }
            if (value > clickHigh) {
                clickHigh = value;
            }
        }

        u32 failures = 0;

        const auto require = [&failures](bool ok, const char* what) {
            if (!ok) {
                fprintf(stderr, "todo: %s\n", what);
                ++failures;
            }
        };

        require(focused, "clicking the input did not focus it");
        require(withinInteractionBudget(focusFrames), "focus click was not 1..2 frames");
        require(withinInteractionBudget(typeFrames), "typing was not 1..2 frames");
        require(typed, "typed phrase did not reach the input");
        require(withinInteractionBudget(submitFrames), "submit was not 1..2 frames");
        require(submitted, "Enter did not add exactly one row");
        require(inputCleared, "submit did not clear the input");
        require(dumpHasText, "painted dump does not contain the submitted text");
        require(dumpHasToggle, "painted dump does not contain the toggle label");
        require(withinInteractionBudget(addFrames), "Add click was not 1..2 frames");
        require(addRejectedEmpty, "Add with an empty draft created a row");
        require(withinInteractionBudget(toggleFrames), "toggle was not 1..2 frames");
        require(toggled, "toggle did not change the model state");
        require(dumpHasUndo, "painted dump does not contain the toggled label");
        require(dumpKeepsText, "toggle lost the row text");
        require(withinInteractionBudget(deleteFrames), "delete was not 1..2 frames");
        require(deleted, "delete did not remove the row");
        require(visibleAfterDelete == 0u, "a deleted row is still bound to the viewport");
        require(poolAllocDelta == 0u, "an interaction allocated from the model pool");
        require(frames > 0u, "the scripted sequence presented no frame");
        require(!idleReady, "idle wait reported a queued event");
        require(idleFrames == 0u, "idle window ran frames");
        require(idleActions == 0u, "idle window ran actions");
        require(idlePoolAllocDelta == 0u, "idle window allocated from the model pool");
        require(idleGlSwaps == 0u, "idle window swapped a GL frame");
        require(!host.quitRequested(), "the hidden window was closed");

        if (failures != 0u) {
            return 1;
        }

        printf(
            "todo win32-idle ok frames=%llu idle_frames=%llu idle_actions=%llu click_frames=%llu..%llu idle_pool_alloc_delta=%llu presents=%llu swaps=%llu renderer=%s scale=%.2f logical=%.0fx%.0f pixels=%.0fx%.0f canvas=%dx%d\n",
            static_cast<unsigned long long>(frames),
            static_cast<unsigned long long>(idleFrames),
            static_cast<unsigned long long>(idleActions),
            static_cast<unsigned long long>(clickLow),
            static_cast<unsigned long long>(clickHigh),
            static_cast<unsigned long long>(idlePoolAllocDelta),
            static_cast<unsigned long long>(host.presentCount()),
            static_cast<unsigned long long>(host.glSwapCount()),
            glReady ? "win32+gl" : "win32",
            static_cast<double>(host.dpiScale()),
            static_cast<double>(host.size().w),
            static_cast<double>(host.size().h),
            static_cast<double>(host.pixelSize().w),
            static_cast<double>(host.pixelSize().h),
            frame.canvas.width,
            frame.canvas.height
        );

        return 0;
    }

    // `--uia-provider`: the provider half of the cross-process UI Automation
    // gate (dev/uia.sh). It publishes the arranged todo scene through the Win32
    // provider, prints one machine-readable attach line with its *Windows* pid
    // and HWND, and then stays alive: the message loop keeps answering
    // WM_GETOBJECT and applying the UIA writes/actions a client queues (focus,
    // IValueProvider::SetValue, Invoke) on the app thread, republishing after
    // each change. A different process (app/uia_client, a separate .exe with no
    // cxmol code) attaches by that pid and subscribes to the events; only after
    // it reports "handlers registered" (named event derived from this pid) does
    // the scripted sequence below change the app, so no event can be missed.
    //
    // The scripted changes are the ones a real user or a real app would make:
    // the input takes focus (focus + HasKeyboardFocus), the Add label is renamed
    // (name), a row is added (structure), the Add button is disabled (enabled);
    // the value change is the client's own cross-process write. Exit status: 0
    // when a client attached, the script ran and the client's write reached the
    // input; 3 when no client ever attached; 1 on a short script or a missing
    // write; 2 when the window or the provider is unavailable.
    struct ComScope {
        bool initialized = false;

        ~ComScope() {
            if (initialized) {
                CoUninitialize();
            }
        }
    };

    int runUiaProvider(TodoPresentation const& presentation) {
        // UIA marshals the provider object between the processes through COM;
        // the hosting thread initializes before the window exists so no WndProc
        // call ever arrives with COM uninitialized.
        ComScope com;
        const HRESULT comStatus = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        if (SUCCEEDED(comStatus)) {
            com.initialized = true;
        } else if (comStatus != RPC_E_CHANGED_MODE) {
            fprintf(stderr, "todo: --uia-provider could not initialize COM (0x%08lx)\n", static_cast<unsigned long>(comStatus));
            return 2;
        }

        cx::Win32Host host(cx::HostConfig{u8"cxmol uia-xproc", todoDefaultWindow, 1.0f});

        if (!host.available()) {
            fprintf(stderr, "todo: --uia-provider needs a real Win32 window\n");
            return 2;
        }

        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);
        TodoApp& app = scene.app();
        cx::ViewRoot& root = scene.viewRoot();
        cx::DrawList drawList;
        GateCanvas frame;

        frame.resize(host.size());
        scene.arrange(host.size());
        host.clearFrameNeeded();

        if (!host.enableUia(app)) {
            fprintf(stderr, "todo: --uia-provider could not create the UIA provider\n");
            return 2;
        }

        host.publishUia(app);

        const DWORD pid = GetCurrentProcessId();
        HWND window = static_cast<HWND>(host.windowHandle());
        wchar_t goName[64] = {};
        wchar_t doneName[64] = {};

        swprintf(goName, 64, L"Local\\cxmol-uia-xproc-go-%lu", static_cast<unsigned long>(pid));
        swprintf(doneName, 64, L"Local\\cxmol-uia-xproc-done-%lu", static_cast<unsigned long>(pid));

        HANDLE goEvent = CreateEventW(nullptr, TRUE, FALSE, goName);
        HANDLE doneEvent = CreateEventW(nullptr, TRUE, FALSE, doneName);

        printf("uia-provider: pid=%lu hwnd=%p title=cxmol-uia-xproc\n", static_cast<unsigned long>(pid), static_cast<void*>(window));
        fflush(stdout);

        // Bounded waits: the attach window is what the gate's client gets to
        // start, the script cap covers a client that dies after attaching.
        constexpr u64 attachTimeoutUs = 15000000u;
        constexpr u64 scriptCapUs = 15000000u;
        const u64 attachDeadline = cx::nowUs() + attachTimeoutUs;

        u64 scriptStart = 0;
        u32 scriptStep = 0;
        u64 appliedFocus = 0;
        u64 appliedEdit = 0;
        u64 appliedInvoke = 0;
        u64 appliedSelect = 0;
        bool clientAttached = false;
        bool scriptDone = false;

        for (;;) {
            cx::Event event;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Resize) {
                    frame.resize(event.size);
                    scene.arrange(host.size());
                    root.invalidate();
                } else {
                    root.handle(event);
                }
            }

            // Queued UIA requests, applied on the app thread (never from the
            // provider callback thread).
            bool changed = false;
            const cx::View* target = nullptr;
            stl::Buffer editText;

            while (host.takeUiaFocus(target)) {
                if (target == app.Input()) {
                    app.Input()->focus();
                    ++appliedFocus;
                    changed = true;
                }
            }

            while (host.takeUiaEdit(target, editText)) {
                if (target == app.Input()) {
                    const cx::StringView text(static_cast<const u8*>(editText.data()), editText.length());

                    if (app.Input()->a11ySetValue(text)) {
                        ++appliedEdit;
                        changed = true;
                    }
                }
            }

            u32 selectStart = 0;
            u32 selectEnd = 0;

            while (host.takeUiaSelection(target, selectStart, selectEnd)) {
                if (target == app.Input()) {
                    if (app.Input()->a11ySetSelection(selectStart, selectEnd)) {
                        ++appliedSelect;
                        changed = true;
                    }
                }
            }

            while (host.takeUiaAction(target)) {
                if (target == app.Add()) {
                    app.Add()->invokeClick();
                    ++appliedInvoke;
                    changed = true;
                }
            }

            if (!clientAttached && goEvent != nullptr && WaitForSingleObject(goEvent, 0) == WAIT_OBJECT_0) {
                clientAttached = true;
                scriptStart = cx::nowUs();
                scriptStep = 1;
                fprintf(stderr, "todo: --uia-provider client attached\n");
            }

            if (scriptStep != 0) {
                const u64 elapsed = cx::nowUs() - scriptStart;

                if (scriptStep == 1 && elapsed >= 200000u) {
                    app.Input()->focus();
                    ++appliedFocus;
                    scriptStep = 2;
                    changed = true;
                } else if (scriptStep == 2 && elapsed >= 450000u) {
                    app.Add()->setLabel(u8"Add now");
                    scriptStep = 3;
                    changed = true;
                } else if (scriptStep == 3 && elapsed >= 700000u) {
                    scene.model().add(u8"from provider");
                    scriptStep = 4;
                    changed = true;
                } else if (scriptStep == 4 && elapsed >= 950000u) {
                    app.Add()->setDisabled(true);
                    scriptStep = 5;
                    scriptDone = true;
                    changed = true;
                }
            }

            if (changed || root.frameNeeded()) {
                // Arrange first: the snapshot carries window-space bounds, so a
                // republish must see the laid-out tree.
                scene.arrange(host.size());

                if (changed) {
                    host.publishUia(app);
                }

                drawList.clear();

                if (root.paint(drawList)) {
                    cx::rasterize(drawList, frame.canvas, &scene.viewRoot().textBackend());
                    host.present(frame.canvas);
                } else {
                    root.frame().run();
                }
            }

            const bool clientFinished = doneEvent != nullptr && WaitForSingleObject(doneEvent, 0) == WAIT_OBJECT_0;
            const u64 now = cx::nowUs();

            if (clientFinished && scriptDone) {
                break;
            }

            if (!clientAttached && now >= attachDeadline) {
                break;
            }

            if (clientAttached && now - scriptStart >= scriptCapUs) {
                break;
            }

            host.wait(now + 15000u);
        }

        if (goEvent != nullptr) {
            CloseHandle(goEvent);
        }

        if (doneEvent != nullptr) {
            CloseHandle(doneEvent);
        }

        printf(
            "uia-provider: done pid=%lu client=%s script=%u applied_focus=%llu applied_edit=%llu applied_invoke=%llu applied_select=%llu\n",
            static_cast<unsigned long>(pid),
            clientAttached ? "yes" : "no",
            static_cast<unsigned>(scriptStep),
            static_cast<unsigned long long>(appliedFocus),
            static_cast<unsigned long long>(appliedEdit),
            static_cast<unsigned long long>(appliedInvoke),
            static_cast<unsigned long long>(appliedSelect)
        );
        fflush(stdout);

        if (!clientAttached) {
            fprintf(stderr, "todo: --uia-provider saw no UIA client\n");
            return 3;
        }

        if (!scriptDone) {
            fprintf(stderr, "todo: --uia-provider script did not finish\n");
            return 1;
        }

        if (appliedEdit == 0u) {
            fprintf(stderr, "todo: --uia-provider never received the client's value write\n");
            return 1;
        }

        if (appliedSelect == 0u) {
            fprintf(stderr, "todo: --uia-provider never applied the client's text selection/caret\n");
            return 1;
        }

        return 0;
    }

    // `--win32-shot=<path> [--gl]`: one real frame through the Win32 present
    // path, then a 24-bit BMP of the client area. The CPU path (the default)
    // shows the window without activating it, reads the window DC or the
    // retained DIB and writes it unchanged. With --gl the frame is drawn
    // through the windowed WGL surface (default framebuffer 0), read back with
    // glReadPixels from the back buffer and swapped only afterwards: a windowed
    // GL surface is not reliably GDI-readable, and a swap may discard the back
    // buffer. The GL window stays hidden — that is what makes the shot
    // deterministic (ARCH section 9). The BMP and the gate line have the same
    // shape; the GL run appends `renderer=win32+gl` and reports
    // capture=backbuffer.
    int runWin32Shot(stl::StringView path, bool useGl, TodoPresentation const& presentation) {
        if (path.empty()) {
            fprintf(stderr, "todo: --win32-shot needs a Windows path (--win32-shot=C:\\...)\n");
            return 2;
        }

        cx::Win32Host host(cx::HostConfig{u8"cxmol todo win32-shot", todoDefaultWindow, 1.0f});

        if (!host.available()) {
            fprintf(stderr, "todo: --win32-shot needs a real Win32 window\n");
            return 2;
        }

        // Deterministic content so the capture has rows and text, not just the
        // page background.
        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);

        for (u32 i = 0; i < 6u; ++i) {
            u8 text[24];
            const int length = snprintf(reinterpret_cast<char*>(text), sizeof(text), "win32 item %u", static_cast<unsigned>(i));

            scene.model().add(stl::StringView(text, static_cast<size_t>(length)));
        }
        scene.model().toggle(1u);
        scene.arrange(host.size());

        GateCanvas frame;
        frame.resize(host.size());

        cx::DrawList drawList;
        cx::ViewRoot& root = scene.viewRoot();

        root.invalidate();

        if (useGl) {
            cx::gl::GlRenderer renderer;

            if (!host.enableGl() || host.glSurface() == nullptr || !renderer.init(*host.glSurface())) {
                fprintf(stderr, "todo: --win32-shot --gl could not create a window GL surface\n");
                return 2;
            }

            renderer.setTextBackend(&scene.viewRoot().textBackend());
            // Logical scene coordinates, physical client pixels.
            const cx::Size logical = host.size();

            renderer.resize(static_cast<i32>(logical.w), static_cast<i32>(logical.h));
            renderer.setContentScale(host.dpiScale());

            if (!root.paint(drawList)) {
                fprintf(stderr, "todo: --win32-shot could not paint a frame\n");
                return 1;
            }

            renderer.draw(drawList);

            // B17: the window stays hidden. Win32Host never shows the window on
            // construction, and a hidden window is what makes the capture
            // deterministic: no compositor, no DWM repaint and no activation
            // can change what the default framebuffer holds. The read is
            // strictly before the swap — SwapBuffers presents and may leave the
            // back buffer undefined, so a post-swap glReadPixels is a blank
            // capture (this rule is why `capture=backbuffer` is in the gate
            // line). Hidden and shown non-activating runs were measured
            // byte-identical: 1250x875, 950650 non-blank pixels, 3283054 bytes.
            stl::Buffer rgba;

            if (!host.readGlPixels(rgba)) {
                fprintf(stderr, "todo: --win32-shot --gl could not read the GL back buffer\n");
                return 1;
            }

            const cx::Size pixelSize = host.pixelSize();
            const i32 width = static_cast<i32>(pixelSize.w + 0.5f);
            const i32 height = static_cast<i32>(pixelSize.h + 0.5f);

            if (width <= 0 || height <= 0) {
                fprintf(stderr, "todo: --win32-shot --gl read an empty client area\n");
                return 1;
            }

            const cx::Canvas canvas{width, height, width * 4, static_cast<u8*>(rgba.mutData())};
            const u8* first = canvas.row(0);
            u64 nonblank = 0;

            for (i32 y = 0; y < canvas.height; ++y) {
                const u8* row = canvas.row(y);

                for (i32 x = 0; x < canvas.width; ++x) {
                    const u8* pixel = row + static_cast<size_t>(x) * 4u;

                    if (pixel[0] != first[0] || pixel[1] != first[1] || pixel[2] != first[2]) {
                        ++nonblank;
                    }
                }
            }

            if (nonblank == 0u) {
                fprintf(stderr, "todo: --win32-shot --gl captured a blank GL frame\n");
                return 1;
            }

            if (!cx::Win32Host::writeBmp(path, canvas)) {
                fprintf(stderr, "todo: --win32-shot could not write %.*s (use a Windows path, e.g. %%TEMP%%)\n", static_cast<int>(path.length()), reinterpret_cast<char const*>(path.data()));
                return 1;
            }

            // The frame was read from the back buffer; swap only now, then
            // report the counters the window actually produced.
            host.glSurface()->swap();

            printf(
                "todo win32-shot ok path=%.*s width=%d height=%d nonblank=%llu presents=%llu swaps=%llu capture=backbuffer renderer=win32+gl\n",
                static_cast<int>(path.length()),
                reinterpret_cast<char const*>(path.data()),
                width,
                height,
                static_cast<unsigned long long>(nonblank),
                static_cast<unsigned long long>(host.presentCount()),
                static_cast<unsigned long long>(host.glSwapCount())
            );

            return 0;
        }

        if (!root.paint(drawList)) {
            fprintf(stderr, "todo: --win32-shot could not paint a frame\n");
            return 1;
        }

        // Show the window BEFORE painting: a hidden window reports the system DPI
        // (96 here) instead of the monitor's, so presentCpu would take its 100%
        // branch and the capture would be a nearest-neighbour stretch of a
        // logical canvas rather than a frame rasterized at the display density.
        host.showNoActivate();

        cx::Event event;

        while (host.poll(event)) {
        }

        // The capture must be what the window actually shows: presentCpu paints a
        // physical canvas at the display density, so the window DC holds a 1:1
        // frame.
        cx::DrawList scaledList;
        presentCpu(host, drawList, frame, scaledList, scene.viewRoot().textBackend());

        // The show queues a WM_PAINT; drain it, then present again so the window
        // DC holds the frame that is captured.
        while (host.poll(event)) {
        }

        host.present(frame.canvas);

        stl::Buffer rgba;
        const cx::Win32Host::Capture capture = host.captureClientArea(rgba, true);

        if (capture.canvas.empty()) {
            fprintf(stderr, "todo: --win32-shot could not capture the client area\n");
            return 1;
        }

        const u8* first = capture.canvas.row(0);
        u64 nonblank = 0;

        for (i32 y = 0; y < capture.canvas.height; ++y) {
            const u8* row = capture.canvas.row(y);

            for (i32 x = 0; x < capture.canvas.width; ++x) {
                const u8* pixel = row + static_cast<size_t>(x) * 4u;

                if (pixel[0] != first[0] || pixel[1] != first[1] || pixel[2] != first[2]) {
                    ++nonblank;
                }
            }
        }

        if (!capture.varied || nonblank == 0u) {
            fprintf(stderr, "todo: --win32-shot captured a blank client area\n");
            return 1;
        }

        if (!cx::Win32Host::writeBmp(path, capture.canvas)) {
            fprintf(stderr, "todo: --win32-shot could not write %.*s (use a Windows path, e.g. %%TEMP%%)\n", static_cast<int>(path.length()), reinterpret_cast<char const*>(path.data()));
            return 1;
        }

        printf(
            "todo win32-shot ok path=%.*s width=%d height=%d nonblank=%llu capture=%s\n",
            static_cast<int>(path.length()),
            reinterpret_cast<char const*>(path.data()),
            capture.canvas.width,
            capture.canvas.height,
            static_cast<unsigned long long>(nonblank),
            capture.fromWindow ? "window" : "dib"
        );

        return 0;
    }
#endif

    int runInteractive(cx::Host& host, bool useGl, TodoPresentation const& presentation) {
        TodoScene scene(TodoModel::defaultItemCapacity, &presentation);
        cx::ViewRoot& root = scene.viewRoot();
        cx::DrawList drawList;
        cx::DrawList scaledList;
        GateCanvas canvas;

        const auto resizeCanvas = [&canvas](cx::Size size) { canvas.resize(size); };

        cx::gl::GlRenderer glRenderer;
        bool glReady = false;

        if (useGl) {
            // Both window hosts lend an interactive surface: SDL3 on Linux and
            // the Win32 host's WGL surface on the Windows target. A host
            // without GL keeps the CPU present path instead of failing.
            if (!host.enableGl() || host.glSurface() == nullptr || !glRenderer.init(*host.glSurface())) {
                fprintf(stderr, "todo: --gl has no window GL surface on this host; using the CPU path\n");
            } else {
                glRenderer.setTextBackend(&scene.viewRoot().textBackend());
                glRenderer.resize(static_cast<i32>(host.size().w), static_cast<i32>(host.size().h));
                glRenderer.setContentScale(host.dpiScale());
                glReady = true;
            }
        }

        resizeCanvas(host.size());
        scene.arrange(host.size());

        for (;;) {
            cx::Event event;
            bool quit = false;

            while (host.poll(event)) {
                if (event.type == cx::EventType::Quit) {
                    quit = true;
                    break;
                }
                if (event.type == cx::EventType::Resize) {
                    resizeCanvas(event.size);
                    if (glReady) {
                        glRenderer.resize(static_cast<i32>(event.size.w), static_cast<i32>(event.size.h));
                        glRenderer.setContentScale(host.dpiScale());
                    }
                    scene.arrange(event.size);
                    root.invalidate();
                    continue;
                }

                root.handle(event);
            }

            if (quit) {
                break;
            }

            // The view tree owns the cursor request (a String asks for Text, a
            // Button for Hand); the host only touches the window when the shape
            // actually changed.
            host.setCursor(root.cursor());

            if (root.frameNeeded()) {
                // Arrange after handling input: the list rebinds its visible row
                // window to the new scroll offset / row count here.
                scene.arrange(host.size());
                drawList.clear();

                if (root.paint(drawList)) {
                    if (glReady) {
                        cx::Damage taken{};
                        root.takeDamage(taken);
                        glRenderer.draw(drawList, taken.rects(), taken.count());
                        host.glSurface()->swap();
                    } else {
                        presentCpu(host, drawList, canvas, scaledList, scene.viewRoot().textBackend());
                    }
                } else {
                    // Only a pending action or deadline can get here; run it so
                    // the loop cannot spin.
                    root.frame().run();
                }
            } else {
                // Idle: sleep until an event or the next frame deadline. No
                // polling loop, no requested frame.
                host.wait(root.frame().nextDeadline());
            }
        }

        return 0;
    }
}

int main(int argc, char** argv) {
    bool forceHeadless = false;
    bool inspector = false;
    bool bench = false;
    bool bench4k = false;
    bool compare = false;
    // B11: compare against the Vulkan renderer instead of the GL one.
    bool compareVk = false;
    // B27: classic-vs-dynamic byte identity, the gate's second Vulkan claim.
    bool vkIdentity = false;
    // --vk-dump=<path>: the compared Vulkan readback as raw RGBA, for the shell
    // gate's classic-vs-dynamic byte comparison.
    stl::StringView vkDumpPath;
    cx::f32 compareScale = 1.0f;
    // B13: the comparison scene is the shaped-run sample panel instead of the
    // todo tree; it implies --compare.
    bool scriptScene = false;
    bool glIdle = false;
    bool gl = false;
    bool a11y = false;
    bool win32Idle = false;
    bool win32Shot = false;
    bool uiaProvider = false;
    stl::StringView shotPath;
    stl::StringView win32ShotPath;
    bool liveIdle = false;
    stl::StringView liveShotPath;
    bool atspiMode = false;
    bool haveTextOption = false;
    stl::StringView textOption;
    cx::ThemeKind theme = cx::ThemeKind::Light;

    for (int i = 1; i < argc; ++i) {
        const stl::StringView arg(argv[i]);

        if (arg == u8"--headless") {
            forceHeadless = true;
            continue;
        }
        if (arg == u8"--inspector") {
            inspector = true;
            continue;
        }
        const stl::StringView themePrefix(u8"--theme=");

        if (arg.startsWith(themePrefix)) {
            // suffix(n) is the last n bytes, so take everything after the prefix.
            const stl::StringView value = arg.suffix(arg.length() - themePrefix.length());

            if (value == u8"light") {
                theme = cx::ThemeKind::Light;
            } else if (value == u8"dark") {
                theme = cx::ThemeKind::Dark;
            } else {
                fprintf(stderr, "todo: --theme must be light or dark\n");
                return 2;
            }
            continue;
        }
        if (arg == u8"--bench") {
            bench = true;
            continue;
        }
        if (arg == u8"--bench4k") {
            bench4k = true;
            continue;
        }
        if (arg == u8"--compare") {
            compare = true;
            continue;
        }
        if (arg.startsWith(u8"--vk-dump=")) {
            // --vk-dump= is 10 bytes; the rest is the file path.
            vkDumpPath = arg.suffix(arg.length() - 10u);
            continue;
        }
        if (arg == u8"--vk-identity") {
            // One scene, two recorders: the classic and the modern Vulkan path
            // must read back the same bytes.
            vkIdentity = true;

            continue;
        }
        if (arg == u8"--vk") {
            // Modifier of --compare: the same scene through mol/vk.
            compareVk = true;
            continue;
        }
        if (arg.startsWith(u8"--scale=")) {
            // A plain decimal density for the reproducible CPU/GL comparison:
            // 1.0, 1.25, 1.5 and 2.0 are the gates. Anything in [1, 4] is
            // accepted; the value is parsed here so a typo is an error, not a
            // silent 1.0.
            const stl::StringView value = arg.suffix(arg.length() - 8u);
            char buffer[32] = {};
            if (value.length() == 0u || value.length() >= sizeof(buffer)) {
                fprintf(stderr, "todo: --scale needs a number in [1, 4]\n");
                return 2;
            }
            std::memcpy(buffer, value.data(), value.length());
            char* end = nullptr;
            const float parsed = std::strtof(buffer, &end);
            if (end == buffer || *end != '\0' || !(parsed >= 1.0f && parsed <= 4.0f)) {
                fprintf(stderr, "todo: --scale needs a number in [1, 4]\n");
                return 2;
            }
            compareScale = parsed;
            continue;
        }
        if (arg == u8"--gl-idle") {
            glIdle = true;
            continue;
        }
        if (arg == u8"--gl") {
            gl = true;
            continue;
        }
        if (arg == u8"--a11y") {
            a11y = true;
            continue;
        }
        if (arg == u8"--win32-idle") {
            win32Idle = true;
            continue;
        }
        if (arg == u8"--uia-provider") {
            uiaProvider = true;
            continue;
        }
        if (arg.startsWith(u8"--shot=")) {
            // --shot= is 7 bytes; the rest is the BMP path.
            shotPath = arg.suffix(arg.length() - 7u);
            continue;
        }
        if (arg.startsWith(u8"--win32-shot=")) {
            // --win32-shot= is 13 bytes; the rest is the Windows path.
            win32Shot = true;
            win32ShotPath = arg.suffix(arg.length() - 13u);
            continue;
        }
        if (arg == u8"--live-idle") {
            liveIdle = true;
            continue;
        }
        if (arg == u8"--script-scene") {
            scriptScene = true;
            compare = true;
            continue;
        }
        if (arg.startsWith(u8"--live-shot=")) {
            // --live-shot= is 12 bytes; the rest is the BMP path.
            liveShotPath = arg.suffix(arg.length() - 12u);
            continue;
        }
        if (arg == u8"--atspi") {
            atspiMode = true;
            continue;
        }
        if (arg.startsWith(u8"--text=")) {
            haveTextOption = true;
            textOption = arg.suffix(arg.length() - 7u);
            continue;
        }

        fprintf(stderr, "todo: unknown argument (supported: --headless, --inspector, --theme=light|dark, --text=ttf|pango|dwrite|stub, --bench, --bench4k, --compare, --script-scene, --vk, --vk-dump=<path>, --vk-identity, --scale=<1..4>, --gl-idle, --gl, --live-idle, --live-shot=<path>, --a11y, --atspi, --win32-idle, --uia-provider, --win32-shot=<path>, --shot=<path>)\n");
        return 2;
    }

    // Only the reproducible comparison takes a density: every other mode either
    // has no display (headless/bench) or reads it from the host. Reject it
    // instead of silently ignoring it.
    if (compareScale != 1.0f && !compare && shotPath.empty()) {
        fprintf(stderr, "todo: --scale only applies to --compare and --shot\n");
        return 2;
    }

    if (!liveShotPath.empty() && !liveIdle) {
        fprintf(stderr, "todo: --live-shot needs --live-idle\n");
        return 2;
    }

    // The app-owned presentation before any tree is built: each scene installs
    // the theme kind and text backend on its root context.
    TodoPresentation presentation;
    presentation.kind = theme;

    // The real font when this build and host have SDL_ttf; the deterministic
    // stub otherwise. The font bytes are embedded in libmol, so no font file has
    // to exist (CX_FONT_PATH can still point at an experiment face). This must
    // happen before any tree is built: the list reads the line height while it
    // is constructed.
    cx::SdlTtfBackend ttf;
#if CX_PANGO_COMPILED_IN
    cx::PangoTextBackend pango;
#endif

    if (haveTextOption && textOption == u8"pango") {
#if CX_PANGO_COMPILED_IN
        if (!pango.valid()) {
            fprintf(stderr, "todo: --text=pango is unavailable (Pango/font not found)\n");
            return 2;
        }
        presentation.backend = &pango;
#else
        fprintf(stderr, "todo: --text=pango is unavailable in this build\n");
        return 2;
#endif
    } else if (haveTextOption && textOption == u8"dwrite") {
#if CX_DWRITE_COMPILED_IN
        // The Windows backend: the committed TTF through CX_DWRITE_FONT (a
        // Windows-visible path) and DirectWrite shaping/rasterization. A static
        // keeps the backend alive for the whole run; it is only built when the
        // option asks for it.
        static cx::DirectWriteTextBackend dwrite;

        if (!dwrite.valid()) {
            const stl::StringView failed = dwrite.lastErrorStep();

            fprintf(stderr, "todo: --text=dwrite is unavailable (DirectWrite/font not found at %s: %s)\n", reinterpret_cast<const char*>(cx::DirectWriteTextBackend::defaultFontPath().data()), failed.empty() ? "unknown step" : reinterpret_cast<const char*>(failed.data()));
            return 2;
        }

        presentation.backend = &dwrite;
        fprintf(stderr, "todo: text backend=dwrite\n");
#else
        fprintf(stderr, "todo: --text=dwrite is unavailable in this build (DirectWrite is Windows-only)\n");
        return 2;
#endif
    } else if (haveTextOption && textOption == u8"stub") {
        // The deterministic stub stays installed.
    } else if (!haveTextOption || textOption == u8"ttf") {
        if (ttf.valid()) {
            presentation.backend = &ttf;
        } else if (haveTextOption) {
            fprintf(stderr, "todo: --text=ttf is unavailable (SDL_ttf/font not found)\n");
            return 2;
        }
    } else {
        fprintf(stderr, "todo: --text must be ttf, pango, dwrite or stub\n");
        return 2;
    }

    // After the theme and the text backend: the shot must show the same fonts and
    // colours the windowed app would, so it cannot run earlier.
    if (!shotPath.empty()) {
        return runShot(shotPath, compareScale, presentation);
    }

    if (inspector) {
        return runInspector(presentation);
    }

    if (a11y) {
        return runA11y(presentation);
    }

    if (liveIdle) {
#if defined(_WIN32)
        fprintf(stderr, "todo: --live-idle needs a non-Windows SDL3 host; use --win32-idle/--win32-shot on Windows\n");
        return 2;
#else
        return runLiveIdle(liveShotPath, presentation);
#endif
    }

#if defined(_WIN32)
    if (uiaProvider) {
        return runUiaProvider(presentation);
    }

    if (win32Idle) {
        return runWin32Idle(gl, presentation);
    }

    if (win32Shot) {
        return runWin32Shot(win32ShotPath, gl, presentation);
    }
#else
    if (win32Idle || win32Shot || uiaProvider) {
        fprintf(stderr, "todo: --win32-idle, --uia-provider and --win32-shot need the Windows target\n");
        return 2;
    }
#endif

#if defined(CX_TODO_ATSPI)
    if (atspiMode) {
        return runAtspi(presentation);
    }
#else
    if (atspiMode) {
        fprintf(stderr, "todo: --atspi is unavailable in this build (needs dbus-1 and atspi-2)\n");
        return 2;
    }
#endif

    if (glIdle) {
        return runGlIdle(presentation);
    }

    if (vkIdentity) {
        return runVkIdentity(presentation);
    }

    if (compareVk) {
        if (!compare) {
            fprintf(stderr, "todo: --vk only applies to --compare\n");
            return 2;
        }
        return runCompareVk(compareScale, scriptScene, vkDumpPath, presentation);
    }

    if (compare) {
        return runCompare(compareScale, scriptScene, vkDumpPath, presentation);
    }

    if (bench || bench4k) {
        return runBench(bench4k, presentation);
    }

    if (!forceHeadless) {
#if defined(_WIN32)
        // On Windows the interactive window is the native Win32 host; SDL3 is
        // not part of the cross build.
        cx::Win32Host host(cx::HostConfig{u8"cxmol todo", todoDefaultWindow, 1.0f, gl});

        if (host.available()) {
            host.show();
            return runInteractive(host, gl, presentation);
        }
#else
        if (cx::sdl3Compiled) {
            // gl: a real display only lets an SDL_WINDOW_OPENGL window take a
            // GL context; the offscreen driver used to mask that.
            cx::SDL3Host host(cx::HostConfig{u8"cxmol todo", todoDefaultWindow, 1.0f, gl});

            if (host.available()) {
                host.show();
                return runInteractive(host, gl, presentation);
            }
        }
#endif
    }

    return runHeadlessCheck(presentation);
}
