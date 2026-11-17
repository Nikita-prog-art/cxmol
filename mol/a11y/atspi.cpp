#include <mol/a11y/atspi.h>

#include <std/lib/buffer.h>

#if defined(CX_WITH_ATSPI) && __has_include(<dbus/dbus.h>)
    #define CX_ATSPI_DBUS 1

    #include <dbus/dbus.h>

    #include <atomic>
    #include <chrono>
    #include <mutex>
    #include <thread>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace cx {
    namespace {
        // ---- snapshot -----------------------------------------------------

        // Window-space rectangle: arranged bounds minus every ancestor's scroll
        // offset, exactly the translation paintTree() applies while painting.
        Rect windowBoundsOf(View const& view) noexcept {
            Rect result = view.bounds();

            for (View const* ancestor = view.parent(); ancestor != nullptr; ancestor = ancestor->parent()) {
                const Point scroll = ancestor->scrollOffset();

                result.x -= scroll.x;
                result.y -= scroll.y;
            }

            return result;
        }

        bool isContinuationByte(u8 byte) noexcept {
            return (byte & 0xC0u) == 0x80u;
        }

        // Length of the UTF-8 sequence starting at `index`, clamped to `length`.
        // Malformed bytes count as one byte, like the text backends.
        u32 sequenceLength(u8 const* bytes, u32 length, u32 index) noexcept {
            if (index >= length) {
                return 0u;
            }

            const u8 lead = bytes[index];
            u32 want = 1u;

            if ((lead & 0xE0u) == 0xC0u) {
                want = 2u;
            } else if ((lead & 0xF0u) == 0xE0u) {
                want = 3u;
            } else if ((lead & 0xF8u) == 0xF0u) {
                want = 4u;
            }

            for (u32 i = 1u; i < want; ++i) {
                if (index + i >= length || !isContinuationByte(bytes[index + i])) {
                    return 1u;
                }
            }

            return want;
        }

        // Copies `name` into the snapshot's text arena, truncating on a code
        // point boundary when the arena is full. Returns true when it fit.
        bool appendName(A11ySnapshot& out, stl::StringView name) noexcept {
            const u32 available = a11ySnapshotMaxText - out.textUsed;
            u32 length = static_cast<u32>(name.length() < available ? name.length() : available);
            const u8* bytes = name.data();
            const bool fit = length == name.length();

            if (!fit) {
                while (length > 0u && isContinuationByte(bytes[length])) {
                    --length;
                }
            }

            A11ySnapshotNode& node = out.nodes[out.nodeCount - 1u];

            node.nameOffset = out.textUsed;
            node.nameLength = length;

            if (length != 0u) {
                memcpy(out.text + out.textUsed, bytes, length);
            }

            out.textUsed += length;

            return fit;
        }

        struct WalkState {
            A11ySnapshot& out;
            stl::Buffer& scratch;
            bool complete = true;
        };

        void walkSnapshot(WalkState& state, View const& view, u32 parent) noexcept {
            A11ySnapshot& out = state.out;

            if (out.nodeCount >= a11ySnapshotMaxNodes) {
                state.complete = false;

                return;
            }

            const u32 index = out.nodeCount++;
            A11ySnapshotNode& node = out.nodes[index];

            node.view = &view;
            node.role = a11yRoleOf(view);
            node.bounds = windowBoundsOf(view);
            node.parent = parent;
            node.focused = view.focused();
            // The mirror has no disabled source yet (M3c documents that
            // deviation), so a node is enabled until a brick provides one.
            node.enabled = true;

            state.scratch.reset();
            view.a11yText(state.scratch);

            if (!appendName(out, stl::StringView(static_cast<const u8*>(state.scratch.data()), state.scratch.length()))) {
                state.complete = false;
            }

            for (size_t slot = 0; slot < view.childCount(); ++slot) {
                View* child = view.child(slot);

                if (child != nullptr) {
                    walkSnapshot(state, *child, index);
                }
            }
        }

        bool buildSnapshot(View const& root, A11ySnapshot& out, stl::Buffer& scratch) noexcept {
            out.nodeCount = 0;
            out.linkCount = 0;
            out.textUsed = 0;

            WalkState state{out, scratch};

            walkSnapshot(state, root, a11yNoNode);

            const u32 nodeCount = out.nodeCount;
            u32 childCounts[a11ySnapshotMaxNodes]{};

            for (u32 i = 1u; i < nodeCount; ++i) {
                const u32 parent = out.nodes[i].parent;

                if (parent < nodeCount) {
                    ++childCounts[parent];
                }
            }

            u32 next = 0;
            for (u32 i = 0; i < nodeCount; ++i) {
                out.nodes[i].firstChild = next;
                out.nodes[i].childCount = childCounts[i];
                next += childCounts[i];
            }

            if (next > a11ySnapshotMaxLinks) {
                state.complete = false;
            }

            u32 filled[a11ySnapshotMaxNodes]{};
            for (u32 i = 1u; i < nodeCount; ++i) {
                const u32 parent = out.nodes[i].parent;

                if (parent >= nodeCount) {
                    continue;
                }

                const u32 slot = out.nodes[parent].firstChild + filled[parent];
                ++filled[parent];

                if (slot >= a11ySnapshotMaxLinks) {
                    state.complete = false;
                    continue;
                }

                out.childLinks[slot] = i;

                if (slot + 1u > out.linkCount) {
                    out.linkCount = slot + 1u;
                }
            }

            return state.complete;
        }

        // Names need a Buffer; one reused per thread keeps buildA11ySnapshot()
        // allocation-free after the first call while staying reentrant across
        // the app/provider threads.
        stl::Buffer& nameScratch() noexcept {
            static thread_local stl::Buffer buffer;

            return buffer;
        }
    }

    AtspiRole atspiRoleOf(A11yRole role) noexcept {
        switch (role) {
            case A11yRole::Page:
                return AtspiRole::Frame;
            case A11yRole::Button:
                return AtspiRole::Button;
            case A11yRole::Text:
                return AtspiRole::Label;
            case A11yRole::TextField:
                return AtspiRole::Entry;
            case A11yRole::List:
                return AtspiRole::List;
            case A11yRole::ListItem:
                return AtspiRole::ListItem;
            case A11yRole::Scroll:
                return AtspiRole::ScrollPane;
            case A11yRole::Row:
                return AtspiRole::Panel;
            default:
                return AtspiRole::Unknown;
        }
    }

    char const* atspiRoleName(AtspiRole role) noexcept {
        switch (role) {
            case AtspiRole::Frame:
                return "frame";
            case AtspiRole::Label:
                return "label";
            case AtspiRole::List:
                return "list";
            case AtspiRole::ListItem:
                return "list item";
            case AtspiRole::Panel:
                return "panel";
            case AtspiRole::Button:
                return "push button";
            case AtspiRole::ScrollPane:
                return "scroll pane";
            case AtspiRole::Text:
                return "text";
            case AtspiRole::Entry:
                return "entry";
            case AtspiRole::Application:
                return "application";
            case AtspiRole::Filler:
                return "filler";
            default:
                return "unknown";
        }
    }

    AtspiInterfaces atspiInterfacesOf(A11yRole role, bool applicationRoot) noexcept {
        if (applicationRoot) {
            return AtspiInterfaces::Accessible | AtspiInterfaces::Component | AtspiInterfaces::Application;
        }

        AtspiInterfaces result = AtspiInterfaces::Accessible | AtspiInterfaces::Component;

        switch (role) {
            case A11yRole::Button:
                result = result | AtspiInterfaces::Action;
                break;
            case A11yRole::TextField:
                result = result | AtspiInterfaces::Text;
                break;
            default:
                break;
        }

        return result;
    }

    AtspiState atspiStateOf(A11yRole role, bool focused) noexcept {
        AtspiState state = AtspiState::Enabled | AtspiState::Sensitive | AtspiState::Showing | AtspiState::Visible;

        if (focused) {
            state = state | AtspiState::Focused;
        }

        switch (role) {
            case A11yRole::Button:
            case A11yRole::TextField:
                state = state | AtspiState::Focusable;

                if (role == A11yRole::TextField) {
                    state = state | AtspiState::Editable | AtspiState::SingleLine;
                }

                break;
            default:
                break;
        }

        return state;
    }

    void buildA11ySnapshot(View const& root, A11ySnapshot& out) noexcept {
        buildSnapshot(root, out, nameScratch());
    }

    bool a11ySnapshotComplete(View const& root) noexcept {
        // The public API has no out-parameter for the walk's verdict; a snapshot
        // is complete exactly when its nodeCount is the tree's node count, which
        // this recomputes without another buffer.
        A11ySnapshot& probe = []() -> A11ySnapshot& {
            static thread_local A11ySnapshot snapshot;

            return snapshot;
        }();

        return buildSnapshot(root, probe, nameScratch());
    }
}

#if defined(CX_ATSPI_DBUS)
namespace cx {
    namespace {
        // ---- wire constants ----------------------------------------------

        constexpr char const* appRootPath = "/org/a11y/atspi/accessible/root";
        constexpr char const* nodePathPrefix = "/org/a11y/atspi/accessible/";
        constexpr char const* nullPath = "/org/a11y/atspi/null";
        // The app-side cache object libatspi asks for (Cache.GetItems) when it
        // talks to an application. We publish no cache, so the reply is empty
        // and the client falls back to direct calls (see dev/M4d-a11y.md).
        constexpr char const* cachePath = "/org/a11y/atspi/cache";
        constexpr char const* cacheIface = "org.a11y.atspi.Cache";
        constexpr char const* cacheItemSignature = "((so)(so)(so)a(so)assusau)";
        constexpr char const* registryBusName = "org.a11y.atspi.Registry";
        constexpr char const* registryRootPath = "/org/a11y/atspi/accessible/root";
        constexpr char const* accessibleIface = "org.a11y.atspi.Accessible";
        constexpr char const* componentIface = "org.a11y.atspi.Component";
        constexpr char const* actionIface = "org.a11y.atspi.Action";
        constexpr char const* textIface = "org.a11y.atspi.Text";
        constexpr char const* applicationIface = "org.a11y.atspi.Application";
        constexpr char const* socketIface = "org.a11y.atspi.Socket";
        constexpr char const* propertiesIface = "org.freedesktop.DBus.Properties";
        constexpr char const* introspectIface = "org.freedesktop.DBus.Introspectable";

        // AT-SPI coordinate types (AtspiCoordType). Screen and window space are
        // the same here: the provider publishes window coordinates and there is
        // no decorated window above them (see dev/M4d-a11y.md).
        constexpr u32 coordWindow = 1u;
        constexpr u32 coordParent = 2u;

        // AT-SPI layers (AtspiComponentLayer).
        constexpr u32 layerWindow = 2u;
        constexpr u32 layerWidget = 1u;

        constexpr u32 appRootNode = 0xFFFFFFFEu;

        i32 roundToI32(f32 value) noexcept {
            if (!(value > -1.0e9f && value < 1.0e9f)) {
                return 0;
            }

            return static_cast<i32>(value >= 0.0f ? value + 0.5f : value - 0.5f);
        }

        u32 textCharCount(stl::StringView text) noexcept {
            u32 count = 0;
            const u8* bytes = text.data();

            for (u32 i = 0; i < text.length(); ++i) {
                if (!isContinuationByte(bytes[i])) {
                    ++count;
                }
            }

            return count;
        }

        // Byte offset of character `charIndex`; clamps to the text length.
        u32 textByteOfChar(stl::StringView text, u32 charIndex) noexcept {
            const u8* bytes = text.data();
            u32 index = 0;
            u32 charAt = 0;

            while (index < text.length() && charAt < charIndex) {
                index += sequenceLength(bytes, static_cast<u32>(text.length()), index);
                ++charAt;
            }

            return index;
        }

        i32 textCodePointAt(stl::StringView text, u32 charIndex) noexcept {
            const u8* bytes = text.data();
            const u32 index = textByteOfChar(text, charIndex);

            if (index >= text.length()) {
                return -1;
            }

            const u32 length = sequenceLength(bytes, static_cast<u32>(text.length()), index);
            const u8 lead = bytes[index];

            if (length == 1u) {
                return static_cast<i32>(lead);
            }

            u32 value = lead & (0xFFu >> (length + 1u));

            for (u32 i = 1u; i < length; ++i) {
                value = (value << 6u) | (bytes[index + i] & 0x3Fu);
            }

            return static_cast<i32>(value);
        }

        void sendReply(DBusConnection* conn, DBusMessage* reply) noexcept {
            dbus_connection_send(conn, reply, nullptr);
            dbus_connection_flush(conn);
            dbus_message_unref(reply);
        }

        void sendEmpty(DBusConnection* conn, DBusMessage* call) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply != nullptr) {
                sendReply(conn, reply);
            }
        }

        void sendError(DBusConnection* conn, DBusMessage* call, char const* name) noexcept {
            DBusMessage* reply = dbus_message_new_error(call, name, name);

            if (reply != nullptr) {
                sendReply(conn, reply);
            }
        }

        void sendBool(DBusConnection* conn, DBusMessage* call, bool value) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            dbus_bool_t wire = value ? TRUE : FALSE;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_BOOLEAN, &wire);
            sendReply(conn, reply);
        }

        void sendInt(DBusConnection* conn, DBusMessage* call, i32 value) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            dbus_int32_t wire = value;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &wire);
            sendReply(conn, reply);
        }

        void sendUint(DBusConnection* conn, DBusMessage* call, u32 value) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            dbus_uint32_t wire = value;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &wire);
            sendReply(conn, reply);
        }

        void sendString(DBusConnection* conn, DBusMessage* call, char const* value) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &value);
            sendReply(conn, reply);
        }

        // Copies an arena name into a NUL-terminated buffer (libdbus strings are
        // C strings); truncates on a code point boundary.
        void copyName(char* out, size_t capacity, stl::StringView name) noexcept {
            if (capacity == 0u) {
                return;
            }

            size_t length = name.length() < capacity - 1u ? name.length() : capacity - 1u;
            const u8* bytes = name.data();

            while (length > 0u && length < name.length() && isContinuationByte(bytes[length])) {
                --length;
            }

            if (length != 0u) {
                memcpy(out, bytes, length);
            }

            out[length] = '\0';
        }

        bool getI32Arg(DBusMessage* call, i32& value) noexcept {
            DBusMessageIter iter;

            if (!dbus_message_iter_init(call, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) {
                return false;
            }

            dbus_int32_t wire = 0;
            dbus_message_iter_get_basic(&iter, &wire);
            value = wire;

            return true;
        }

        bool getU32ArgAt(DBusMessage* call, int index, u32& value) noexcept {
            DBusMessageIter iter;

            if (!dbus_message_iter_init(call, &iter)) {
                return false;
            }

            for (int i = 0; i < index; ++i) {
                if (!dbus_message_iter_next(&iter)) {
                    return false;
                }
            }

            if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) {
                return false;
            }

            dbus_uint32_t wire = 0;
            dbus_message_iter_get_basic(&iter, &wire);
            value = wire;

            return true;
        }

        bool getStringArgAt(DBusMessage* call, int index, char const*& value) noexcept {
            DBusMessageIter iter;

            if (!dbus_message_iter_init(call, &iter)) {
                return false;
            }

            for (int i = 0; i < index; ++i) {
                if (!dbus_message_iter_next(&iter)) {
                    return false;
                }
            }

            if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRING) {
                return false;
            }

            dbus_message_iter_get_basic(&iter, &value);

            return true;
        }

        // Appends an accessible reference: the connection's unique name plus the
        // object path of `node` (appRootNode for the synthetic application root,
        // a11yNoNode for the AT-SPI null reference).
        void appendRef(DBusMessageIter* iter, char const* busName, u32 node) noexcept {
            DBusMessageIter structure;
            dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, nullptr, &structure);

            char path[64];

            if (node == a11yNoNode) {
                dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
                char const* nil = nullPath;
                dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &nil);
            } else {
                if (node == appRootNode) {
                    snprintf(path, sizeof(path), "%s", appRootPath);
                } else {
                    snprintf(path, sizeof(path), "%s%u", nodePathPrefix, static_cast<unsigned>(node));
                }

                dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
                char const* objectPath = path;
                dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &objectPath);
            }

            dbus_message_iter_close_container(iter, &structure);
        }
    }

    struct AtspiProvider::Impl {
        DBusConnection* conn = nullptr;
        std::mutex mutex;

        A11ySnapshot snapshot;
        stl::Buffer scratch;

        char busAddress[512]{};
        char uniqueName[128]{};
        char appName[64]{};
        char toolkitName[64]{};
        char toolkitVersion[32]{};
        char socketName[128]{};
        char socketPath[128]{};

        i32 startTimeoutMs = 5000;

        std::atomic<bool> running{false};
        std::atomic<bool> stopRequested{false};
        std::atomic<u64> handled{0};
        std::atomic<View const*> pendingAction{nullptr};

        std::thread dispatcher;
        bool dispatcherStarted = false;

        // Snapshot views; every one requires `mutex` to be held.
        u32 nodeRoleIndex(u32 node) const noexcept;
        AtspiRole wireRole(u32 node) const noexcept;
        Rect boundsOf(u32 node) const noexcept;
        stl::StringView nameOf(u32 node) const noexcept;
        u32 childCountOf(u32 node) const noexcept;
        u32 childAt(u32 node, u32 slot) const noexcept;
        u32 parentOf(u32 node) const noexcept;
        bool actionable(u32 node) const noexcept;
        stl::StringView textOf(u32 node) const noexcept;

        void dispatch(DBusConnection* connection, DBusMessage* call);
        void dispatchAccessible(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchComponent(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchAction(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchText(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchApplication(DBusConnection* connection, DBusMessage* call, char const* member);
        void dispatchProperties(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchIntrospect(DBusConnection* connection, DBusMessage* call, u32 node);
        bool appendProperty(DBusMessageIter* iter, char const* interface, char const* property, u32 node);
        void enqueueAction(u32 node) noexcept;

        static u32 pumpMessages(Impl& impl, u32 maxMessages, i32 waitMs) noexcept;
        static DBusHandlerResult filter(DBusConnection* connection, DBusMessage* message, void* data) noexcept;
    };

    namespace {
        bool readReference(DBusMessage* message, char* name, size_t nameCapacity, char* path, size_t pathCapacity) noexcept {
            DBusMessageIter iter;
            DBusMessageIter structure;

            if (!dbus_message_iter_init(message, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRUCT) {
                return false;
            }

            dbus_message_iter_recurse(&iter, &structure);

            if (dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_STRING) {
                return false;
            }

            char const* busName = nullptr;
            dbus_message_iter_get_basic(&structure, &busName);

            if (!dbus_message_iter_next(&structure) || dbus_message_iter_get_arg_type(&structure) != DBUS_TYPE_OBJECT_PATH) {
                return false;
            }

            char const* objectPath = nullptr;
            dbus_message_iter_get_basic(&structure, &objectPath);

            snprintf(name, nameCapacity, "%s", busName != nullptr ? busName : "");
            snprintf(path, pathCapacity, "%s", objectPath != nullptr ? objectPath : "");

            return true;
        }

        bool getI32ArgAt(DBusMessage* call, int index, i32& value) noexcept {
            DBusMessageIter iter;

            if (!dbus_message_iter_init(call, &iter)) {
                return false;
            }

            for (int i = 0; i < index; ++i) {
                if (!dbus_message_iter_next(&iter)) {
                    return false;
                }
            }

            if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_INT32) {
                return false;
            }

            dbus_int32_t wire = 0;
            dbus_message_iter_get_basic(&iter, &wire);
            value = wire;

            return true;
        }

        void sendIntPair(DBusConnection* conn, DBusMessage* call, i32 first, i32 second) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            dbus_int32_t a = first;
            dbus_int32_t b = second;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &a);
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &b);
            sendReply(conn, reply);
        }

        void sendQuad(DBusConnection* conn, DBusMessage* call, Rect rect) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            // (iiii): one struct, not four out arguments (dbind checks the
            // signature and rejects "iiii").
            DBusMessageIter structure;
            dbus_message_iter_open_container(&iter, DBUS_TYPE_STRUCT, nullptr, &structure);

            dbus_int32_t x = roundToI32(rect.x);
            dbus_int32_t y = roundToI32(rect.y);
            dbus_int32_t w = roundToI32(rect.w);
            dbus_int32_t h = roundToI32(rect.h);
            dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &x);
            dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &y);
            dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &w);
            dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &h);
            dbus_message_iter_close_container(&iter, &structure);
            sendReply(conn, reply);
        }

        void appendEmptyAttributes(DBusMessageIter* iter) noexcept {
            DBusMessageIter array;
            dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "{ss}", &array);
            dbus_message_iter_close_container(iter, &array);
        }

        void sendStringPair(DBusConnection* conn, DBusMessage* call, char const* text, i32 start, i32 end) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            dbus_int32_t startWire = start;
            dbus_int32_t endWire = end;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &text);
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &startWire);
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &endWire);
            sendReply(conn, reply);
        }

        void sendAttributesWithRange(DBusConnection* conn, DBusMessage* call, i32 start, i32 end) noexcept {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            appendEmptyAttributes(&iter);

            dbus_int32_t startWire = start;
            dbus_int32_t endWire = end;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &startWire);
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &endWire);
            sendReply(conn, reply);
        }

        void appendInterfaceNames(DBusMessageIter* iter, AtspiInterfaces interfaces) noexcept {
            DBusMessageIter array;
            dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "s", &array);

            struct Entry {
                AtspiInterfaces bit;
                char const* name;
            };

            constexpr Entry entries[] = {
                {AtspiInterfaces::Accessible, accessibleIface},
                {AtspiInterfaces::Component, componentIface},
                {AtspiInterfaces::Action, actionIface},
                {AtspiInterfaces::Text, textIface},
                {AtspiInterfaces::Application, applicationIface},
            };

            for (Entry const& entry : entries) {
                if (hasInterface(interfaces, entry.bit)) {
                    char const* name = entry.name;
                    dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &name);
                }
            }

            dbus_message_iter_close_container(iter, &array);
        }

        Rect coordinateToParent(Rect rect, Rect parent) noexcept {
            return Rect{rect.x - parent.x, rect.y - parent.y, rect.w, rect.h};
        }
    }

        u32 AtspiProvider::Impl::pumpMessages(Impl& impl, u32 maxMessages, i32 waitMs) noexcept {
            if (impl.conn == nullptr) {
                return 0u;
            }

            if (!dbus_connection_read_write(impl.conn, waitMs)) {
                return 0u;
            }

            u32 handled = 0u;

            while (handled < maxMessages) {
                if (dbus_connection_get_dispatch_status(impl.conn) != DBUS_DISPATCH_DATA_REMAINS) {
                    break;
                }

                dbus_connection_dispatch(impl.conn);
                ++handled;
            }

            return handled;
        }

        DBusHandlerResult AtspiProvider::Impl::filter(DBusConnection* connection, DBusMessage* message, void* data) noexcept {
            if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
                return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            }

            char const* path = dbus_message_get_path(message);

            if (path == nullptr) {
                return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            }

            if (getenv("CX_ATSPI_TRACE") != nullptr) {
                fprintf(
                    stderr,
                    "atspi trace: path=%s interface=%s member=%s dest=%s\n",
                    path,
                    dbus_message_get_interface(message) != nullptr ? dbus_message_get_interface(message) : "(null)",
                    dbus_message_get_member(message) != nullptr ? dbus_message_get_member(message) : "(null)",
                    dbus_message_get_destination(message) != nullptr ? dbus_message_get_destination(message) : "(null)"
                );
            }

            const bool applicationRoot = strcmp(path, appRootPath) == 0;
            const bool childPath = strncmp(path, nodePathPrefix, strlen(nodePathPrefix)) == 0;
            const bool cacheObject = strcmp(path, cachePath) == 0;

            if (!applicationRoot && !childPath && !cacheObject) {
                return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            }

            Impl& impl = *static_cast<Impl*>(data);

            impl.handled.fetch_add(1u);
            impl.dispatch(connection, message);

            return DBUS_HANDLER_RESULT_HANDLED;
        }

    u32 AtspiProvider::Impl::nodeRoleIndex(u32 node) const noexcept {
        if (node == appRootNode) {
            return static_cast<u32>(AtspiRole::Application);
        }

        if (node >= snapshot.nodeCount) {
            return static_cast<u32>(AtspiRole::Invalid);
        }

        return static_cast<u32>(atspiRoleOf(snapshot.nodes[node].role));
    }

    AtspiRole AtspiProvider::Impl::wireRole(u32 node) const noexcept {
        return static_cast<AtspiRole>(nodeRoleIndex(node));
    }

    Rect AtspiProvider::Impl::boundsOf(u32 node) const noexcept {
        if (node == appRootNode || node >= snapshot.nodeCount) {
            return Rect{0.0f, 0.0f, 0.0f, 0.0f};
        }

        return snapshot.nodes[node].bounds;
    }

    stl::StringView AtspiProvider::Impl::nameOf(u32 node) const noexcept {
        if (node == appRootNode) {
            return stl::StringView(appName);
        }

        return snapshot.nameOf(node);
    }

    stl::StringView AtspiProvider::Impl::textOf(u32 node) const noexcept {
        // The mirror has one text channel (M3c), so a text field's Text content
        // is the same text that names it.
        return nameOf(node);
    }

    u32 AtspiProvider::Impl::childCountOf(u32 node) const noexcept {
        if (node == appRootNode) {
            return snapshot.nodeCount > 0u ? 1u : 0u;
        }

        if (node >= snapshot.nodeCount) {
            return 0u;
        }

        return snapshot.nodes[node].childCount;
    }

    u32 AtspiProvider::Impl::childAt(u32 node, u32 slot) const noexcept {
        if (node == appRootNode) {
            return slot == 0u && snapshot.nodeCount > 0u ? 0u : a11yNoNode;
        }

        return snapshot.childAt(node, slot);
    }

    u32 AtspiProvider::Impl::parentOf(u32 node) const noexcept {
        if (node == appRootNode) {
            return a11yNoNode;
        }

        if (node >= snapshot.nodeCount) {
            return a11yNoNode;
        }

        const u32 parent = snapshot.nodes[node].parent;

        return parent == a11yNoNode ? appRootNode : parent;
    }

    bool AtspiProvider::Impl::actionable(u32 node) const noexcept {
        return node != appRootNode && node < snapshot.nodeCount && snapshot.nodes[node].role == A11yRole::Button && snapshot.nodes[node].view != nullptr;
    }

    void AtspiProvider::Impl::enqueueAction(u32 node) noexcept {
        if (!actionable(node)) {
            return;
        }

        View const* expected = nullptr;
        pendingAction.compare_exchange_strong(expected, snapshot.nodes[node].view);
    }

    void AtspiProvider::Impl::dispatch(DBusConnection* connection, DBusMessage* call) {
        char const* path = dbus_message_get_path(call);
        char const* interface = dbus_message_get_interface(call);
        char const* member = dbus_message_get_member(call);

        if (path == nullptr || member == nullptr) {
            sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);

            return;
        }

        if (strcmp(path, cachePath) == 0) {
            if (strcmp(interface, cacheIface) == 0 && strcmp(member, "GetItems") == 0) {
                DBusMessage* reply = dbus_message_new_method_return(call);

                if (reply == nullptr) {
                    return;
                }

                DBusMessageIter iter;
                DBusMessageIter array;
                dbus_message_iter_init_append(reply, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, cacheItemSignature, &array);
                dbus_message_iter_close_container(&iter, &array);
                sendReply(connection, reply);
            } else {
                sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
            }

            return;
        }

        const bool applicationRoot = strcmp(path, appRootPath) == 0;
        u32 node = appRootNode;

        if (!applicationRoot) {
            char const* digits = path + strlen(nodePathPrefix);
            char* end = nullptr;
            const unsigned long parsed = strtoul(digits, &end, 10);

            if (end == digits || end == nullptr || *end != '\0') {
                sendError(connection, call, DBUS_ERROR_UNKNOWN_OBJECT);

                return;
            }

            node = static_cast<u32>(parsed);
        }

        std::lock_guard<std::mutex> lock(mutex);

        if (node != appRootNode && node >= snapshot.nodeCount) {
            sendError(connection, call, DBUS_ERROR_UNKNOWN_OBJECT);

            return;
        }

        if (interface == nullptr) {
            sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);

            return;
        }

        if (strcmp(interface, accessibleIface) == 0) {
            dispatchAccessible(connection, call, node, member);
        } else if (strcmp(interface, componentIface) == 0) {
            dispatchComponent(connection, call, node, member);
        } else if (strcmp(interface, actionIface) == 0) {
            dispatchAction(connection, call, node, member);
        } else if (strcmp(interface, textIface) == 0) {
            dispatchText(connection, call, node, member);
        } else if (strcmp(interface, applicationIface) == 0) {
            dispatchApplication(connection, call, member);
        } else if (strcmp(interface, socketIface) == 0) {
            if (strcmp(member, "Embedded") == 0 || strcmp(member, "Unembed") == 0) {
                sendEmpty(connection, call);
            } else {
                sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
            }
        } else if (strcmp(interface, propertiesIface) == 0) {
            dispatchProperties(connection, call, node, member);
        } else if (strcmp(interface, introspectIface) == 0) {
            dispatchIntrospect(connection, call, node);
        } else {
            sendError(connection, call, DBUS_ERROR_UNKNOWN_INTERFACE);
        }
    }

    void AtspiProvider::Impl::dispatchAccessible(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        if (strcmp(member, "GetChildren") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "(so)", &array);

            const u32 count = childCountOf(node);

            for (u32 slot = 0; slot < count; ++slot) {
                const u32 child = childAt(node, slot);

                if (child != a11yNoNode) {
                    appendRef(&array, uniqueName, child);
                }
            }

            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetChildAtIndex") == 0) {
            i32 index = -1;

            if (!getI32Arg(call, index) || index < 0) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            const u32 child = static_cast<u32>(index) < childCountOf(node) ? childAt(node, static_cast<u32>(index)) : a11yNoNode;
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendRef(&iter, uniqueName, child);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetIndexInParent") == 0) {
            i32 index = 0;

            if (node != appRootNode && node != 0u) {
                const u32 slot = snapshot.indexInParent(node);
                index = slot == a11yNoNode ? 0 : static_cast<i32>(slot);
            }

            sendInt(connection, call, index);
            return;
        }

        if (strcmp(member, "GetRelationSet") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "u(so)", &array);
            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetRole") == 0) {
            sendUint(connection, call, nodeRoleIndex(node));
            return;
        }

        if (strcmp(member, "GetRoleName") == 0 || strcmp(member, "GetLocalizedRoleName") == 0) {
            sendString(connection, call, atspiRoleName(wireRole(node)));
            return;
        }

        if (strcmp(member, "GetName") == 0) {
            char name[1024];
            copyName(name, sizeof(name), nameOf(node));
            sendString(connection, call, name);
            return;
        }

        if (strcmp(member, "GetDescription") == 0) {
            sendString(connection, call, "");
            return;
        }

        if (strcmp(member, "GetState") == 0) {
            AtspiState state;

            if (node == appRootNode) {
                state = AtspiState::Enabled | AtspiState::Sensitive | AtspiState::Showing | AtspiState::Visible;
            } else {
                state = atspiStateOf(snapshot.nodes[node].role, snapshot.nodes[node].focused);
            }

            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "u", &array);

            // libatspi requires exactly two u32 words (state bit N is bit
            // N % 32 of word N / 32); one word gets an empty state set.
            dbus_uint32_t words[2] = {static_cast<dbus_uint32_t>(state), 0u};
            dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &words[0]);
            dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &words[1]);
            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetAttributes") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendEmptyAttributes(&iter);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetApplication") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendRef(&iter, uniqueName, appRootNode);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetInterfaces") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            const AtspiInterfaces interfaces = node == appRootNode
                ? atspiInterfacesOf(A11yRole::Unknown, true)
                : atspiInterfacesOf(snapshot.nodes[node].role);

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendInterfaceNames(&iter, interfaces);
            sendReply(connection, reply);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    void AtspiProvider::Impl::dispatchComponent(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        if (strcmp(member, "GetExtents") == 0) {
            u32 coord = coordWindow;

            if (!getU32ArgAt(call, 0, coord)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            Rect rect = boundsOf(node);

            if (coord == coordParent) {
                const u32 parent = parentOf(node);

                if (parent != a11yNoNode && parent != appRootNode) {
                    rect = coordinateToParent(rect, boundsOf(parent));
                }
            }

            sendQuad(connection, call, rect);
            return;
        }

        if (strcmp(member, "GetPosition") == 0) {
            u32 coord = coordWindow;

            if (!getU32ArgAt(call, 0, coord)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            Rect rect = boundsOf(node);

            if (coord == coordParent) {
                const u32 parent = parentOf(node);

                if (parent != a11yNoNode && parent != appRootNode) {
                    rect = coordinateToParent(rect, boundsOf(parent));
                }
            }

            sendIntPair(connection, call, roundToI32(rect.x), roundToI32(rect.y));
            return;
        }

        if (strcmp(member, "GetSize") == 0) {
            const Rect rect = boundsOf(node);
            sendIntPair(connection, call, roundToI32(rect.w), roundToI32(rect.h));
            return;
        }

        if (strcmp(member, "Contains") == 0) {
            i32 x = 0;
            i32 y = 0;
            u32 coord = coordWindow;

            if (!getI32ArgAt(call, 0, x) || !getI32ArgAt(call, 1, y) || !getU32ArgAt(call, 2, coord)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            Point point{static_cast<f32>(x), static_cast<f32>(y)};

            if (coord == coordParent) {
                const u32 parent = parentOf(node);

                if (parent != a11yNoNode && parent != appRootNode) {
                    const Rect parentRect = boundsOf(parent);
                    point.x += parentRect.x;
                    point.y += parentRect.y;
                }
            }

            sendBool(connection, call, boundsOf(node).contains(point));
            return;
        }

        if (strcmp(member, "GetAccessibleAtPoint") == 0) {
            i32 x = 0;
            i32 y = 0;
            u32 coord = coordWindow;

            if (!getI32ArgAt(call, 0, x) || !getI32ArgAt(call, 1, y) || !getU32ArgAt(call, 2, coord)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            Point point{static_cast<f32>(x), static_cast<f32>(y)};

            if (coord == coordParent) {
                const u32 parent = parentOf(node);

                if (parent != a11yNoNode && parent != appRootNode) {
                    const Rect parentRect = boundsOf(parent);
                    point.x += parentRect.x;
                    point.y += parentRect.y;
                }
            }

            u32 hit = a11yNoNode;

            if (!snapshot.nodes[0].bounds.contains(point) == false) {
                hit = snapshot.nodeAt(point);
            }

            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendRef(&iter, uniqueName, hit);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetLayer") == 0) {
            sendUint(connection, call, node == appRootNode || node == 0u ? layerWindow : layerWidget);
            return;
        }

        if (strcmp(member, "GetMDIZOrder") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            dbus_int16_t order = 0;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT16, &order);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetAlpha") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            double alpha = 1.0;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_DOUBLE, &alpha);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GrabFocus") == 0) {
            // Focus is app state; the provider reports it but does not move it
            // (see dev/M4d-a11y.md).
            sendBool(connection, call, false);
            return;
        }

        if (strcmp(member, "SetExtents") == 0 || strcmp(member, "SetPosition") == 0 || strcmp(member, "SetSize") == 0 || strcmp(member, "ScrollTo") == 0 || strcmp(member, "ScrollToPoint") == 0) {
            sendBool(connection, call, false);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    void AtspiProvider::Impl::dispatchAction(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        const bool hasAction = actionable(node);

        if (strcmp(member, "GetActions") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "(sss)", &array);

            if (hasAction) {
                DBusMessageIter entry;
                dbus_message_iter_open_container(&array, DBUS_TYPE_STRUCT, nullptr, &entry);
                char const* name = "click";
                char const* description = "Clicks the button";
                char const* binding = "";
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &description);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &binding);
                dbus_message_iter_close_container(&array, &entry);
            }

            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetName") == 0) {
            sendString(connection, call, hasAction ? "click" : "");
            return;
        }

        if (strcmp(member, "GetLocalizedName") == 0) {
            sendString(connection, call, hasAction ? "Click" : "");
            return;
        }

        if (strcmp(member, "GetDescription") == 0) {
            sendString(connection, call, hasAction ? "Clicks the button" : "");
            return;
        }

        if (strcmp(member, "GetKeyBinding") == 0) {
            sendString(connection, call, "");
            return;
        }

        if (strcmp(member, "DoAction") == 0) {
            i32 index = -1;

            if (!getI32Arg(call, index)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (index != 0 || !hasAction) {
                sendBool(connection, call, false);
                return;
            }

            enqueueAction(node);
            sendBool(connection, call, true);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    void AtspiProvider::Impl::dispatchText(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        const stl::StringView text = textOf(node);
        const u32 characterCount = textCharCount(text);

        if (strcmp(member, "GetText") == 0) {
            i32 start = 0;
            i32 end = static_cast<i32>(characterCount);

            if (!getI32ArgAt(call, 0, start) || !getI32ArgAt(call, 1, end)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (start < 0) {
                start = 0;
            }

            if (end > static_cast<i32>(characterCount)) {
                end = static_cast<i32>(characterCount);
            }

            if (end < start) {
                end = start;
            }

            const u32 byteStart = textByteOfChar(text, static_cast<u32>(start));
            const u32 byteEnd = textByteOfChar(text, static_cast<u32>(end));
            char buffer[1024];
            const u32 length = byteEnd - byteStart < sizeof(buffer) - 1u ? byteEnd - byteStart : static_cast<u32>(sizeof(buffer) - 1u);

            if (length != 0u) {
                memcpy(buffer, text.data() + byteStart, length);
            }

            buffer[length] = '\0';
            sendString(connection, call, buffer);
            return;
        }

        if (strcmp(member, "GetStringAtOffset") == 0 || strcmp(member, "GetTextAtOffset") == 0 || strcmp(member, "GetTextBeforeOffset") == 0 || strcmp(member, "GetTextAfterOffset") == 0) {
            i32 offset = 0;

            if (!getI32ArgAt(call, 0, offset)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            i32 start = 0;
            i32 end = static_cast<i32>(characterCount);

            if (offset >= 0 && static_cast<u32>(offset) < characterCount) {
                // Character granularity is exact; word/sentence granularity
                // degrades to the whole value (documented limitation).
                if (strcmp(member, "GetStringAtOffset") == 0) {
                    u32 granularity = 0;

                    if (getU32ArgAt(call, 1, granularity) && granularity == 0u) {
                        start = offset;
                        end = offset + 1;
                    }
                }
            } else if (offset >= static_cast<i32>(characterCount)) {
                start = static_cast<i32>(characterCount);
                end = start;
            }

            const u32 byteStart = textByteOfChar(text, static_cast<u32>(start));
            const u32 byteEnd = textByteOfChar(text, static_cast<u32>(end));
            char buffer[1024];
            const u32 length = byteEnd - byteStart < sizeof(buffer) - 1u ? byteEnd - byteStart : static_cast<u32>(sizeof(buffer) - 1u);

            if (length != 0u) {
                memcpy(buffer, text.data() + byteStart, length);
            }

            buffer[length] = '\0';
            sendStringPair(connection, call, buffer, start, end);
            return;
        }

        if (strcmp(member, "GetCharacterAtOffset") == 0) {
            i32 offset = 0;

            if (!getI32ArgAt(call, 0, offset)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (offset < 0 || static_cast<u32>(offset) >= characterCount) {
                sendInt(connection, call, -1);
                return;
            }

            sendInt(connection, call, textCodePointAt(text, static_cast<u32>(offset)));
            return;
        }

        if (strcmp(member, "GetAttributeValue") == 0) {
            sendString(connection, call, "");
            return;
        }

        if (strcmp(member, "GetAttributes") == 0) {
            sendAttributesWithRange(connection, call, 0, static_cast<i32>(characterCount));
            return;
        }

        if (strcmp(member, "GetAttributeRun") == 0) {
            sendAttributesWithRange(connection, call, 0, static_cast<i32>(characterCount));
            return;
        }

        if (strcmp(member, "GetDefaultAttributes") == 0 || strcmp(member, "GetDefaultAttributeSet") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);
            appendEmptyAttributes(&iter);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetCharacterExtents") == 0 || strcmp(member, "GetRangeExtents") == 0) {
            u32 coord = coordWindow;

            if (strcmp(member, "GetCharacterExtents") == 0) {
                getU32ArgAt(call, 1, coord);
            } else {
                getU32ArgAt(call, 2, coord);
            }

            Rect rect = boundsOf(node);

            if (coord == coordParent) {
                const u32 parent = parentOf(node);

                if (parent != a11yNoNode && parent != appRootNode) {
                    rect = coordinateToParent(rect, boundsOf(parent));
                }
            }

            sendQuad(connection, call, rect);
            return;
        }

        if (strcmp(member, "GetOffsetAtPoint") == 0) {
            sendInt(connection, call, 0);
            return;
        }

        if (strcmp(member, "GetNSelections") == 0) {
            sendInt(connection, call, 0);
            return;
        }

        if (strcmp(member, "GetSelection") == 0) {
            sendIntPair(connection, call, 0, 0);
            return;
        }

        if (strcmp(member, "AddSelection") == 0 || strcmp(member, "RemoveSelection") == 0 || strcmp(member, "SetSelection") == 0 || strcmp(member, "SetCaretOffset") == 0 || strcmp(member, "ScrollSubstringTo") == 0 || strcmp(member, "ScrollSubstringToPoint") == 0) {
            sendBool(connection, call, false);
            return;
        }

        if (strcmp(member, "GetBoundedRanges") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "iisv", &array);
            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    void AtspiProvider::Impl::dispatchApplication(DBusConnection* connection, DBusMessage* call, char const* member) {
        if (strcmp(member, "GetLocale") == 0) {
            sendString(connection, call, "C");
            return;
        }

        if (strcmp(member, "GetApplicationBusAddress") == 0) {
            // Empty means "no peer-to-peer bus, keep using the accessibility
            // bus". Returning a bus address here would make libatspi open it as
            // a P2P connection: that connection never sends Hello, so the daemon
            // drops its calls (sender=:not.active.yet). See dev/M4d-a11y.md.
            sendString(connection, call, "");
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    void AtspiProvider::Impl::dispatchProperties(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        if (strcmp(member, "Get") == 0) {
            char const* interface = nullptr;
            char const* property = nullptr;

            if (!getStringArgAt(call, 0, interface) || !getStringArgAt(call, 1, property)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(reply, &iter);

            if (!appendProperty(&iter, interface, property, node)) {
                dbus_message_unref(reply);
                sendError(connection, call, DBUS_ERROR_UNKNOWN_PROPERTY);
                return;
            }

            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "GetAll") == 0) {
            char const* interface = nullptr;

            if (!getStringArgAt(call, 0, interface)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            static char const* const accessibleProperties[] = {"Name", "Description", "Parent", "ChildCount", "Locale", "AccessibleId", "HelpText"};
            static char const* const applicationProperties[] = {"ToolkitName", "Version", "ToolkitVersion", "AtspiVersion", "InterfaceVersion", "Id"};
            static char const* const actionProperties[] = {"NActions", "version"};
            static char const* const textProperties[] = {"CharacterCount", "CaretOffset", "version"};

            char const* const* names = nullptr;
            u32 count = 0;

            if (strcmp(interface, accessibleIface) == 0) {
                names = accessibleProperties;
                count = sizeof(accessibleProperties) / sizeof(accessibleProperties[0]);
            } else if (strcmp(interface, applicationIface) == 0) {
                names = applicationProperties;
                count = sizeof(applicationProperties) / sizeof(applicationProperties[0]);
            } else if (strcmp(interface, actionIface) == 0) {
                names = actionProperties;
                count = sizeof(actionProperties) / sizeof(actionProperties[0]);
            } else if (strcmp(interface, textIface) == 0) {
                names = textProperties;
                count = sizeof(textProperties) / sizeof(textProperties[0]);
            }

            DBusMessage* reply = dbus_message_new_method_return(call);

            if (reply == nullptr) {
                return;
            }

            DBusMessageIter iter;
            DBusMessageIter array;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &array);

            for (u32 i = 0; i < count; ++i) {
                DBusMessageIter entry;
                dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                char const* name = names[i];
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);

                if (!appendProperty(&entry, interface, name, node)) {
                    char const* empty = "";
                    DBusMessageIter variant;
                    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
                    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &empty);
                    dbus_message_iter_close_container(&entry, &variant);
                }

                dbus_message_iter_close_container(&array, &entry);
            }

            dbus_message_iter_close_container(&iter, &array);
            sendReply(connection, reply);
            return;
        }

        if (strcmp(member, "Set") == 0) {
            // The registry writes org.a11y.atspi.Application.Id when an
            // application embeds; we accept it and keep reporting 0.
            sendEmpty(connection, call);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
    }

    bool AtspiProvider::Impl::appendProperty(DBusMessageIter* iter, char const* interface, char const* property, u32 node) {
        if (interface == nullptr || property == nullptr) {
            return false;
        }

        if (strcmp(interface, accessibleIface) == 0) {
            if (strcmp(property, "Name") == 0) {
                char name[1024];
                copyName(name, sizeof(name), nameOf(node));
                char const* value = name;
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "Description") == 0 || strcmp(property, "HelpText") == 0 || strcmp(property, "Locale") == 0) {
                char const* value = strcmp(property, "Locale") == 0 ? "C" : "";
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "Parent") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "(so)", &variant);

                if (node == appRootNode) {
                    // The registry socket, as returned by Socket.Embed.
                    DBusMessageIter structure;
                    dbus_message_iter_open_container(&variant, DBUS_TYPE_STRUCT, nullptr, &structure);
                    char const* busName = socketName;
                    char const* objectPath = socketPath[0] != '\0' ? socketPath : appRootPath;
                    dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
                    dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &objectPath);
                    dbus_message_iter_close_container(&variant, &structure);
                } else {
                    appendRef(&variant, uniqueName, parentOf(node));
                }

                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "ChildCount") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &variant);
                dbus_int32_t count = static_cast<dbus_int32_t>(childCountOf(node));
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &count);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "AccessibleId") == 0) {
                char identifier[64];

                if (node == appRootNode) {
                    snprintf(identifier, sizeof(identifier), "%s", appRootPath);
                } else {
                    snprintf(identifier, sizeof(identifier), "%s%u", nodePathPrefix, static_cast<unsigned>(node));
                }

                char const* value = identifier;
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            return false;
        }

        if (strcmp(interface, applicationIface) == 0) {
            char const* text = nullptr;

            if (strcmp(property, "ToolkitName") == 0) {
                text = toolkitName;
            } else if (strcmp(property, "Version") == 0 || strcmp(property, "ToolkitVersion") == 0) {
                text = toolkitVersion;
            } else if (strcmp(property, "AtspiVersion") == 0) {
                text = "2.1";
            }

            if (text != nullptr) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &text);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "InterfaceVersion") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "u", &variant);
                dbus_uint32_t value = 1u;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "Id") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &variant);
                dbus_int32_t value = 0;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            return false;
        }

        if (strcmp(interface, actionIface) == 0) {
            if (strcmp(property, "NActions") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &variant);
                dbus_int32_t value = actionable(node) ? 1 : 0;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "version") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "u", &variant);
                dbus_uint32_t value = 1u;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            return false;
        }

        if (strcmp(interface, textIface) == 0) {
            if (strcmp(property, "CharacterCount") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &variant);
                dbus_int32_t value = static_cast<dbus_int32_t>(textCharCount(textOf(node)));
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "CaretOffset") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &variant);
                dbus_int32_t value = 0;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            if (strcmp(property, "version") == 0) {
                DBusMessageIter variant;
                dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "u", &variant);
                dbus_uint32_t value = 1u;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
                dbus_message_iter_close_container(iter, &variant);
                return true;
            }

            return false;
        }

        return false;
    }

    void AtspiProvider::Impl::dispatchIntrospect(DBusConnection* connection, DBusMessage* call, u32 node) {
        const AtspiInterfaces interfaces = node == appRootNode
            ? atspiInterfacesOf(A11yRole::Unknown, true)
            : atspiInterfacesOf(snapshot.nodes[node].role);

        static char const* const accessibleXml =
            "<interface name=\"org.a11y.atspi.Accessible\">"
            "<property name=\"Name\" type=\"s\" access=\"read\"/>"
            "<property name=\"Description\" type=\"s\" access=\"read\"/>"
            "<property name=\"Parent\" type=\"(so)\" access=\"read\"/>"
            "<property name=\"ChildCount\" type=\"i\" access=\"read\"/>"
            "<property name=\"Locale\" type=\"s\" access=\"read\"/>"
            "<method name=\"GetChildAtIndex\"><arg type=\"i\" direction=\"in\"/><arg type=\"(so)\" direction=\"out\"/></method>"
            "<method name=\"GetChildren\"><arg type=\"a(so)\" direction=\"out\"/></method>"
            "<method name=\"GetIndexInParent\"><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetRelationSet\"><arg type=\"a(ua(so))\" direction=\"out\"/></method>"
            "<method name=\"GetRole\"><arg type=\"u\" direction=\"out\"/></method>"
            "<method name=\"GetRoleName\"><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"GetState\"><arg type=\"au\" direction=\"out\"/></method>"
            "<method name=\"GetAttributes\"><arg type=\"a{ss}\" direction=\"out\"/></method>"
            "<method name=\"GetApplication\"><arg type=\"(so)\" direction=\"out\"/></method>"
            "<method name=\"GetInterfaces\"><arg type=\"as\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const componentXml =
            "<interface name=\"org.a11y.atspi.Component\">"
            "<method name=\"GetExtents\"><arg type=\"u\" direction=\"in\"/><arg type=\"(iiii)\" direction=\"out\"/></method>"
            "<method name=\"GetPosition\"><arg type=\"u\" direction=\"in\"/><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetSize\"><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"Contains\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"GetAccessibleAtPoint\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/><arg type=\"(so)\" direction=\"out\"/></method>"
            "<method name=\"GrabFocus\"><arg type=\"b\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const actionXml =
            "<interface name=\"org.a11y.atspi.Action\">"
            "<property name=\"NActions\" type=\"i\" access=\"read\"/>"
            "<method name=\"GetActions\"><arg type=\"a(sss)\" direction=\"out\"/></method>"
            "<method name=\"DoAction\"><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"GetName\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"GetDescription\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"GetKeyBinding\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const textXml =
            "<interface name=\"org.a11y.atspi.Text\">"
            "<property name=\"CharacterCount\" type=\"i\" access=\"read\"/>"
            "<method name=\"GetText\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"GetStringAtOffset\"><arg type=\"i\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetCharacterAtOffset\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetNSelections\"><arg type=\"i\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const applicationXml =
            "<interface name=\"org.a11y.atspi.Application\">"
            "<property name=\"ToolkitName\" type=\"s\" access=\"read\"/>"
            "<property name=\"Version\" type=\"s\" access=\"read\"/>"
            "<property name=\"AtspiVersion\" type=\"s\" access=\"read\"/>"
            "<method name=\"GetApplicationBusAddress\"><arg type=\"s\" direction=\"out\"/></method>"
            "</interface>";

        char xml[8192];
        snprintf(
            xml,
            sizeof(xml),
            "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
            "<node>%s%s%s%s%s</node>",
            accessibleXml,
            componentXml,
            hasInterface(interfaces, AtspiInterfaces::Action) ? actionXml : "",
            hasInterface(interfaces, AtspiInterfaces::Text) ? textXml : "",
            hasInterface(interfaces, AtspiInterfaces::Application) ? applicationXml : ""
        );

        sendString(connection, call, xml);
    }

    // ---- public API ------------------------------------------------------

    AtspiProvider::AtspiProvider() noexcept
        : impl_(new Impl()) {
    }

    AtspiProvider::~AtspiProvider() {
        stop();
        delete impl_;
        impl_ = nullptr;
    }

    bool AtspiProvider::available() noexcept {
        // libdbus is compiled in when the accessor exists at all; a session bus
        // address is the only cheap additional signal. start() is the real test.
        return getenv("DBUS_SESSION_BUS_ADDRESS") != nullptr;
    }

    bool AtspiProvider::start(View const& root, Config const& config) noexcept {
        Impl* impl = impl_;

        if (impl == nullptr) {
            return false;
        }

        if (impl->running.load()) {
            return true;
        }

        dbus_threads_init_default();

        DBusError error;
        dbus_error_init(&error);

        snprintf(impl->appName, sizeof(impl->appName), "%s", config.appName != nullptr ? config.appName : "cxmol");
        snprintf(impl->toolkitName, sizeof(impl->toolkitName), "%s", config.toolkitName != nullptr ? config.toolkitName : "cxmol");
        snprintf(impl->toolkitVersion, sizeof(impl->toolkitVersion), "%s", config.toolkitVersion != nullptr ? config.toolkitVersion : "0.1");
        impl->startTimeoutMs = config.startTimeoutMs > 0 ? config.startTimeoutMs : 5000;

        DBusConnection* session = dbus_bus_get_private(DBUS_BUS_SESSION, &error);

        if (session == nullptr) {
            dbus_error_free(&error);
            return false;
        }

        DBusMessage* request = dbus_message_new_method_call("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
        DBusMessage* addressReply = request != nullptr
            ? dbus_connection_send_with_reply_and_block(session, request, impl->startTimeoutMs, &error)
            : nullptr;

        if (request != nullptr) {
            dbus_message_unref(request);
        }

        bool gotAddress = false;

        if (addressReply != nullptr) {
            char const* address = nullptr;

            if (dbus_message_get_args(addressReply, &error, DBUS_TYPE_STRING, &address, DBUS_TYPE_INVALID)) {
                snprintf(impl->busAddress, sizeof(impl->busAddress), "%s", address != nullptr ? address : "");
                gotAddress = impl->busAddress[0] != '\0';
            }

            dbus_message_unref(addressReply);
        }

        dbus_connection_close(session);
        dbus_connection_unref(session);

        if (!gotAddress) {
            dbus_error_free(&error);
            return false;
        }

        impl->conn = dbus_connection_open_private(impl->busAddress, &error);

        if (impl->conn == nullptr) {
            dbus_error_free(&error);
            return false;
        }

        dbus_connection_set_exit_on_disconnect(impl->conn, FALSE);

        if (!dbus_bus_register(impl->conn, &error)) {
            dbus_error_free(&error);
            dbus_connection_close(impl->conn);
            dbus_connection_unref(impl->conn);
            impl->conn = nullptr;
            return false;
        }

        char const* unique = dbus_bus_get_unique_name(impl->conn);
        snprintf(impl->uniqueName, sizeof(impl->uniqueName), "%s", unique != nullptr ? unique : "");

        if (!dbus_connection_add_filter(impl->conn, &Impl::filter, impl, nullptr)) {
            dbus_connection_close(impl->conn);
            dbus_connection_unref(impl->conn);
            impl->conn = nullptr;
            return false;
        }

        dbus_threads_init_default();

        DBusMessage* embed = dbus_message_new_method_call(registryBusName, registryRootPath, socketIface, "Embed");

        if (embed == nullptr) {
            return false;
        }

        DBusMessageIter iter;
        DBusMessageIter structure;
        dbus_message_iter_init_append(embed, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_STRUCT, nullptr, &structure);
        char const* busName = impl->uniqueName;
        char const* rootPath = appRootPath;
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &rootPath);
        dbus_message_iter_close_container(&iter, &structure);

        DBusPendingCall* pending = nullptr;
        bool embedded = false;

        if (dbus_connection_send_with_reply(impl->conn, embed, &pending, impl->startTimeoutMs) && pending != nullptr) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(impl->startTimeoutMs);

            while (!dbus_pending_call_get_completed(pending)) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    dbus_pending_call_cancel(pending);
                    break;
                }

                // Keep serving: registryd may call our root before it replies.
                (void)Impl::pumpMessages(*impl, 8u, 10);
            }

            DBusMessage* embedReply = dbus_pending_call_steal_reply(pending);

            if (embedReply != nullptr) {
                if (dbus_message_get_type(embedReply) != DBUS_MESSAGE_TYPE_ERROR) {
                    embedded = readReference(embedReply, impl->socketName, sizeof(impl->socketName), impl->socketPath, sizeof(impl->socketPath));
                }

                dbus_message_unref(embedReply);
            }

            dbus_pending_call_unref(pending);
        }

        dbus_message_unref(embed);

        if (!embedded) {
            dbus_connection_close(impl->conn);
            dbus_connection_unref(impl->conn);
            impl->conn = nullptr;
            return false;
        }

        publish(root);
        impl->running.store(true);

        return true;
    }

    void AtspiProvider::stop() noexcept {
        Impl* impl = impl_;

        if (impl == nullptr) {
            return;
        }

        if (impl->dispatcherStarted) {
            impl->stopRequested.store(true);

            if (impl->dispatcher.joinable()) {
                impl->dispatcher.join();
            }

            impl->dispatcherStarted = false;
        }

        if (impl->conn != nullptr) {
            // Best effort: the registry also drops a plug whose bus name vanished.
            DBusMessage* unembed = dbus_message_new_method_call(registryBusName, registryRootPath, socketIface, "Unembed");

            if (unembed != nullptr) {
                DBusMessageIter iter;
                DBusMessageIter structure;
                dbus_message_iter_init_append(unembed, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_STRUCT, nullptr, &structure);
                char const* busName = impl->uniqueName;
                char const* rootPath = appRootPath;
                dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
                dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &rootPath);
                dbus_message_iter_close_container(&iter, &structure);
                dbus_connection_send(impl->conn, unembed, nullptr);
                dbus_connection_flush(impl->conn);
                dbus_message_unref(unembed);
            }

            dbus_connection_close(impl->conn);
            dbus_connection_unref(impl->conn);
            impl->conn = nullptr;
        }

        impl->socketName[0] = '\0';
        impl->socketPath[0] = '\0';
        impl->busAddress[0] = '\0';
        impl->running.store(false);
    }

    bool AtspiProvider::running() const noexcept {
        return impl_ != nullptr && impl_->running.load();
    }

    u32 AtspiProvider::pump(u32 maxMessages, i32 waitMs) noexcept {
        if (impl_ == nullptr || !impl_->running.load()) {
            return 0u;
        }

        return Impl::pumpMessages(*impl_, maxMessages, waitMs);
    }

    bool AtspiProvider::runThread() noexcept {
        Impl* impl = impl_;

        if (impl == nullptr || !impl->running.load() || impl->dispatcherStarted) {
            return impl != nullptr && impl->dispatcherStarted;
        }

        impl->stopRequested.store(false);
        impl->dispatcher = std::thread([impl]() {
            while (!impl->stopRequested.load()) {
                (void)Impl::pumpMessages(*impl, 32u, 10);
            }
        });
        impl->dispatcherStarted = true;

        return true;
    }

    void AtspiProvider::publish(View const& root) noexcept {
        Impl* impl = impl_;

        if (impl == nullptr) {
            return;
        }

        std::lock_guard<std::mutex> lock(impl->mutex);
        buildSnapshot(root, impl->snapshot, impl->scratch);
    }

    bool AtspiProvider::takeAction(View const*& target) noexcept {
        if (impl_ == nullptr) {
            return false;
        }

        View const* pending = impl_->pendingAction.exchange(nullptr);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    u64 AtspiProvider::handledMessages() const noexcept {
        return impl_ != nullptr ? impl_->handled.load() : 0u;
    }

    stl::StringView AtspiProvider::busAddress() const noexcept {
        return impl_ != nullptr ? stl::StringView(impl_->busAddress) : stl::StringView();
    }
}
#endif
