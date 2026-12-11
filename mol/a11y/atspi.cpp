#include <mol/a11y/atspi.h>

#include <std/alg/destruct.h>
#include <new>

#include <mol/a11y/atspi_cache.h>
#include <mol/a11y/events.h>
#include <mol/a11y/snapshot.h>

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
                result = result | AtspiInterfaces::Text | AtspiInterfaces::EditableText;
                break;
            default:
                break;
        }

        return result;
    }

    AtspiState atspiStateOf(A11yRole role, bool focused, bool enabled) noexcept {
        AtspiState state = AtspiState::Showing | AtspiState::Visible;

        if (enabled) {
            state = state | AtspiState::Enabled | AtspiState::Sensitive;
        }

        if (focused) {
            state = state | AtspiState::Focused;
        }

        switch (role) {
            case A11yRole::Button:
            case A11yRole::TextField:
                if (enabled) {
                    state = state | AtspiState::Focusable;
                }

                if (role == A11yRole::TextField) {
                    state = state | AtspiState::Editable | AtspiState::SingleLine;
                }

                break;
            default:
                break;
        }

        return state;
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
        // talks to an application, then keeps in sync with AddAccessible /
        // RemoveAccessible. The item is the current at-spi2-core signature: the
        // reference, the application, the parent, index/child count, interfaces,
        // name, role, description and states (the 2015 "ii" form, not the old
        // "a(so)" child-list form that Qt still emits; libatspi accepts both).
        constexpr char const* cachePath = "/org/a11y/atspi/cache";
        constexpr char const* cacheIface = "org.a11y.atspi.Cache";
        constexpr char const* cacheItemSignature = "((so)(so)(so)iiassusau)";
        constexpr u32 cacheVersion = 1u;
        constexpr char const* registryBusName = "org.a11y.atspi.Registry";
        constexpr char const* registryRootPath = "/org/a11y/atspi/accessible/root";
        constexpr char const* accessibleIface = "org.a11y.atspi.Accessible";
        constexpr char const* componentIface = "org.a11y.atspi.Component";
        constexpr char const* actionIface = "org.a11y.atspi.Action";
        constexpr char const* textIface = "org.a11y.atspi.Text";
        constexpr char const* editableTextIface = "org.a11y.atspi.EditableText";
        constexpr char const* eventObjectIface = "org.a11y.atspi.Event.Object";
        constexpr char const* applicationIface = "org.a11y.atspi.Application";
        constexpr char const* socketIface = "org.a11y.atspi.Socket";
        constexpr char const* propertiesIface = "org.freedesktop.DBus.Properties";
        constexpr char const* introspectIface = "org.freedesktop.DBus.Introspectable";

        // AT-SPI coordinate types (AtspiCoordType). Screen and window space are
        // the same here: the provider publishes window coordinates and there is
        // no decorated window above them (see docs/BACKLOG.md B21).
        constexpr u32 coordWindow = 1u;
        constexpr u32 coordParent = 2u;

        // AT-SPI layers (AtspiComponentLayer).
        constexpr u32 layerWindow = 2u;
        constexpr u32 layerWidget = 1u;

        constexpr u32 appRootNode = 0xFFFFFFFEu;

        // Longest accessible write accepted from a client (EditableText); longer
        // requests are truncated on a code point boundary, like names.
        constexpr u32 editMaxText = 1024u;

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

        // Character offset of byte offset `byte`: the inverse of textByteOfChar
        // and the wire unit of every AT-SPI Text method/property (at-spi2-core
        // counts code points, never bytes). A byte inside a sequence reports
        // the character that starts at or before it.
        u32 textCharOfByte(stl::StringView text, u32 byte) noexcept {
            const u32 limit = byte > text.length() ? static_cast<u32>(text.length()) : byte;
            const u8* bytes = text.data();
            u32 count = 0;

            for (u32 i = 0; i < limit; ++i) {
                if (!isContinuationByte(bytes[i])) {
                    ++count;
                }
            }

            return count;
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

        // Appends an explicit (bus name, object path) reference; used for the
        // registry's socket reference, which is not one of our node paths.
        void appendRefPath(DBusMessageIter* iter, char const* busName, char const* path) noexcept {
            DBusMessageIter structure;
            dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, nullptr, &structure);

            dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &busName);
            dbus_message_iter_append_basic(&structure, DBUS_TYPE_OBJECT_PATH, &path);
            dbus_message_iter_close_container(iter, &structure);
        }
    }

    struct AtspiProvider::Impl {
        DBusConnection* conn = nullptr;
        std::mutex mutex;

        // `snapshot` is what clients read; `next` is the freshly built copy and
        // `previous` the last published one, kept only to diff events.
        A11ySnapshot snapshot;
        A11ySnapshot next;
        A11ySnapshot previous;
        A11yEventList events;
        // The AT-SPI cache built from `next` on the app thread and published
        // with the snapshot. `cache` is the before side of the next diff; a
        // removal only needs the item index, which maps to the object path, so
        // no third copy of the previous cache is kept.
        AtspiCache cache;
        AtspiCache nextCache;
        bool hasSnapshot = false;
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
        std::atomic<u64> cacheBuilds{0};
        std::atomic<u64> cacheGets{0};
        std::atomic<View const*> pendingAction{nullptr};
        std::atomic<View const*> pendingFocus{nullptr};
        std::atomic<View const*> pendingEdit{nullptr};

        // Accessible writes carry a kind, two offsets and (for SetValue/Insert)
        // text, so the queue has one fixed slot under its own mutex; a burst
        // coalesces to the latest request.
        std::mutex editMutex;
        A11yTextEdit editRequest;
        char editText[editMaxText]{};

        std::thread dispatcher;
        bool dispatcherStarted = false;

        // Snapshot views; every one requires `mutex` to be held.
        u32 nodeRoleIndex(u32 node) const noexcept;
        AtspiRole wireRole(u32 node) const noexcept;
        Rect boundsOf(u32 node) const noexcept;
        stl::StringView nameOf(u32 node) const noexcept;
        stl::StringView valueOf(u32 node) const noexcept;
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
        void dispatchEditableText(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchApplication(DBusConnection* connection, DBusMessage* call, char const* member);
        void dispatchProperties(DBusConnection* connection, DBusMessage* call, u32 node, char const* member);
        void dispatchIntrospect(DBusConnection* connection, DBusMessage* call, u32 node);
        bool appendProperty(DBusMessageIter* iter, char const* interface, char const* property, u32 node);
        bool focusable(u32 node) const noexcept;
        bool writableText(u32 node) const noexcept;
        void enqueueAction(u32 node) noexcept;
        void enqueueFocus(u32 node) noexcept;
        void enqueueTextEdit(u32 node, A11yTextEditKind kind, u32 start, u32 end, char const* text) noexcept;

        // Appends one Cache item (the (so)(so)(so)iiassusau struct) built from
        // the published cache; serialization only, no snapshot walk.
        void appendCacheItem(DBusMessageIter* parent, u32 item) noexcept;
        void sendCacheItems(DBusConnection* connection, DBusMessage* call);
        void dispatchCache(DBusConnection* connection, DBusMessage* call, char const* interface, char const* member);

        // Signal emitters. `node` is a snapshot index (or a11yNoNode for a null
        // reference); they run on the app thread from publish(), never from a
        // client thread.
        void emitEventString(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, char const* text, u32 nodeCount) noexcept;
        void emitEventInt(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, u32 nodeCount) noexcept;
        void emitEventRef(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, u32 child, u32 nodeCount) noexcept;
        void emitEvents(A11yEventList const& events, A11ySnapshot const& before, A11ySnapshot const& after) noexcept;
        void emitCacheChanges(AtspiCacheChanges const& changes) noexcept;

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
                {AtspiInterfaces::EditableText, editableTextIface},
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

    stl::StringView AtspiProvider::Impl::valueOf(u32 node) const noexcept {
        if (node == appRootNode) {
            return stl::StringView();
        }

        return snapshot.valueOf(node);
    }

    stl::StringView AtspiProvider::Impl::textOf(u32 node) const noexcept {
        // Text content is the value channel; the name (the entry's hint) stays
        // separate since M5b, so typing no longer changes Accessible.Name.
        return valueOf(node);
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
        return node != appRootNode && node < snapshot.nodeCount && snapshot.nodes[node].role == A11yRole::Button
            && snapshot.nodes[node].enabled && snapshot.nodes[node].view != nullptr;
    }

    bool AtspiProvider::Impl::focusable(u32 node) const noexcept {
        if (node == appRootNode || node >= snapshot.nodeCount || !snapshot.nodes[node].enabled) {
            return false;
        }

        const A11yRole role = snapshot.nodes[node].role;

        return (role == A11yRole::Button || role == A11yRole::TextField) && snapshot.nodes[node].view != nullptr;
    }

    void AtspiProvider::Impl::enqueueAction(u32 node) noexcept {
        if (!actionable(node)) {
            return;
        }

        View const* expected = nullptr;
        pendingAction.compare_exchange_strong(expected, snapshot.nodes[node].view);
    }

    void AtspiProvider::Impl::enqueueFocus(u32 node) noexcept {
        if (!focusable(node)) {
            return;
        }

        View const* expected = nullptr;
        pendingFocus.compare_exchange_strong(expected, snapshot.nodes[node].view);
    }

    bool AtspiProvider::Impl::writableText(u32 node) const noexcept {
        // Same rule for every write: a live, enabled text field node. The
        // caller has already validated the view against its live tree.
        return node != appRootNode && node < snapshot.nodeCount && snapshot.nodes[node].role == A11yRole::TextField
            && snapshot.nodes[node].enabled && snapshot.nodes[node].view != nullptr;
    }

    void AtspiProvider::Impl::enqueueTextEdit(u32 node, A11yTextEditKind kind, u32 start, u32 end, char const* text) noexcept {
        if (!writableText(node)) {
            return;
        }

        std::lock_guard<std::mutex> lock(editMutex);
        editRequest.kind = kind;
        editRequest.start = start;
        editRequest.end = end;

        if (text != nullptr) {
            copyName(editText, sizeof(editText), stl::StringView(text));
        } else {
            editText[0] = '\0';
        }

        // Latest wins: a screen reader can issue a caret move right after an
        // insert, and the app should apply the newest request, not a stale one.
        pendingEdit.store(snapshot.nodes[node].view);
    }

    namespace {
        // Copies `text` from character offset `charOffset` into a NUL-terminated
        // buffer, truncating on a code point boundary (event payloads are libdbus
        // C strings).
        // Copies the character range [charOffset, charOffset + charLength) into
        // a NUL-terminated buffer, truncating on a code point boundary (event
        // payloads are libdbus C strings). This is the exact edited text of a
        // TextChanged signal, not the value's suffix.
        void copyTextRange(char* out, size_t capacity, stl::StringView text, u32 charOffset, u32 charLength) noexcept {
            const u32 begin = textByteOfChar(text, charOffset);
            const u32 end = textByteOfChar(text, charOffset + charLength);

            copyName(out, capacity, stl::StringView(text.data() + begin, end - begin));
        }
    }

    void AtspiProvider::Impl::emitEventString(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, char const* text, u32 nodeCount) noexcept {
        if (conn == nullptr || node == a11yNoNode || node >= nodeCount) {
            return;
        }

        char path[64];
        snprintf(path, sizeof(path), "%s%u", nodePathPrefix, static_cast<unsigned>(node));

        DBusMessage* signal = dbus_message_new_signal(path, eventObjectIface, member);

        if (signal == nullptr) {
            return;
        }

        DBusMessageIter iter;
        DBusMessageIter variant;
        dbus_message_iter_init_append(signal, &iter);

        char const* detailWire = detail != nullptr ? detail : "";
        dbus_int32_t first = arg1;
        dbus_int32_t second = arg2;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &detailWire);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &first);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &second);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "s", &variant);
        char const* textWire = text != nullptr ? text : "";
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &textWire);
        dbus_message_iter_close_container(&iter, &variant);

        // The signal's source accessible reference, as libatspi resolves it.
        appendRef(&iter, uniqueName, node);

        // Queue only: the dispatcher thread's read_write() writes pending
        // messages on its next wake-up. Flushing here would block the app thread
        // on the socket whenever the accessibility bus is busy delivering the
        // previous event to the client.
        dbus_connection_send(conn, signal, nullptr);
        dbus_message_unref(signal);
    }

    void AtspiProvider::Impl::emitEventInt(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, u32 nodeCount) noexcept {
        // Same wire shape as every Event.Object signal; TextCaretMoved and
        // TextSelectionChanged carry an "i" variant (atk-adaptor sends 0).
        if (conn == nullptr || node == a11yNoNode || node >= nodeCount) {
            return;
        }

        char path[64];
        snprintf(path, sizeof(path), "%s%u", nodePathPrefix, static_cast<unsigned>(node));

        DBusMessage* signal = dbus_message_new_signal(path, eventObjectIface, member);

        if (signal == nullptr) {
            return;
        }

        DBusMessageIter iter;
        DBusMessageIter variant;
        dbus_message_iter_init_append(signal, &iter);

        char const* detailWire = detail != nullptr ? detail : "";
        dbus_int32_t first = arg1;
        dbus_int32_t second = arg2;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &detailWire);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &first);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &second);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "i", &variant);
        dbus_int32_t zero = 0;
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &zero);
        dbus_message_iter_close_container(&iter, &variant);
        appendRef(&iter, uniqueName, node);
        dbus_connection_send(conn, signal, nullptr);
        dbus_message_unref(signal);
    }

    void AtspiProvider::Impl::emitEventRef(char const* member, u32 node, char const* detail, i32 arg1, i32 arg2, u32 child, u32 nodeCount) noexcept {
        if (conn == nullptr || node == a11yNoNode || node >= nodeCount) {
            return;
        }

        char path[64];
        snprintf(path, sizeof(path), "%s%u", nodePathPrefix, static_cast<unsigned>(node));

        DBusMessage* signal = dbus_message_new_signal(path, eventObjectIface, member);

        if (signal == nullptr) {
            return;
        }

        DBusMessageIter iter;
        DBusMessageIter variant;
        dbus_message_iter_init_append(signal, &iter);

        char const* detailWire = detail != nullptr ? detail : "";
        dbus_int32_t first = arg1;
        dbus_int32_t second = arg2;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &detailWire);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &first);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &second);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "(so)", &variant);

        // add: the new child; remove: the AT-SPI null reference.
        appendRef(&variant, uniqueName, child);
        dbus_message_iter_close_container(&iter, &variant);
        appendRef(&iter, uniqueName, node);

        dbus_connection_send(conn, signal, nullptr);
        dbus_connection_flush(conn);
        dbus_message_unref(signal);
    }

    void AtspiProvider::Impl::emitEvents(A11yEventList const& events, A11ySnapshot const& before, A11ySnapshot const& after) noexcept {
        char text[1024];
        const u32 nodeCount = after.nodeCount;

        for (u32 i = 0; i < events.count; ++i) {
            const A11yEvent& event = events.items[i];

            switch (event.kind) {
                case A11yEventKind::FocusLost:
                    emitEventString("StateChanged", event.node, "focused", 0, 0, "", nodeCount);
                    break;
                case A11yEventKind::FocusGained:
                    emitEventString("StateChanged", event.node, "focused", 1, 0, "", nodeCount);
                    break;
                case A11yEventKind::NameChanged:
                    copyName(text, sizeof(text), after.nameOf(event.node));
                    emitEventString("PropertyChange", event.node, "accessible-name", 0, 0, text, nodeCount);
                    break;
                case A11yEventKind::ValueChanged:
                    copyName(text, sizeof(text), after.valueOf(event.node));
                    emitEventString("PropertyChange", event.node, "accessible-value", 0, 0, text, nodeCount);
                    break;
                case A11yEventKind::TextInserted:
                    copyTextRange(text, sizeof(text), after.valueOf(event.node), event.offset, event.length);
                    emitEventString("TextChanged", event.node, "insert", static_cast<i32>(event.offset), static_cast<i32>(event.length), text, nodeCount);
                    break;
                case A11yEventKind::TextDeleted:
                    copyTextRange(text, sizeof(text), before.valueOf(event.child), event.offset, event.length);
                    emitEventString("TextChanged", event.node, "delete", static_cast<i32>(event.offset), static_cast<i32>(event.length), text, nodeCount);
                    break;
                case A11yEventKind::TextCaretMoved:
                    // object:text-caret-moved carries the new character offset
                    // in its first integer and an empty detail, like atk-adaptor.
                    emitEventInt("TextCaretMoved", event.node, "", static_cast<i32>(event.offset), 0, nodeCount);
                    break;
                case A11yEventKind::TextSelectionChanged:
                    // The signal's two untyped integers carry the new character
                    // bounds; a reader that wants the live value also has
                    // Text.GetSelection from the published snapshot.
                    emitEventInt(
                        "TextSelectionChanged",
                        event.node,
                        "",
                        static_cast<i32>(event.offset),
                        static_cast<i32>(event.offset + event.length),
                        nodeCount
                    );
                    break;
                case A11yEventKind::EnabledChanged:
                    emitEventString("StateChanged", event.node, "enabled", 1, 0, "", nodeCount);
                    break;
                case A11yEventKind::DisabledChanged:
                    emitEventString("StateChanged", event.node, "enabled", 0, 0, "", nodeCount);
                    break;
                case A11yEventKind::ChildAdded:
                    emitEventRef("ChildrenChanged", event.node, "add", static_cast<i32>(event.offset), 0, event.child, nodeCount);
                    break;
                case A11yEventKind::ChildRemoved:
                    emitEventRef("ChildrenChanged", event.node, "remove", static_cast<i32>(event.offset), 0, a11yNoNode, nodeCount);
                    break;
            }
        }
    }

    void AtspiProvider::Impl::emitCacheChanges(AtspiCacheChanges const& changes) noexcept {
        if (conn == nullptr) {
            return;
        }

        // Runs on the app thread after the new snapshot and cache are published:
        // a client that resolves an AddAccessible path immediately sees the new
        // object. Signals are queued, never flushed here (a same-process client
        // would block the app thread).
        for (u32 i = 0; i < changes.count; ++i) {
            const AtspiCacheChange& change = changes.items[i];
            char const* member = change.added ? "AddAccessible" : "RemoveAccessible";
            DBusMessage* signal = dbus_message_new_signal(cachePath, cacheIface, member);

            if (signal == nullptr) {
                return;
            }

            DBusMessageIter iter;
            dbus_message_iter_init_append(signal, &iter);

            if (change.added) {
                appendCacheItem(&iter, change.item);
            } else {
                // RemoveAccessible carries one (so) reference: appendRef opens
                // that struct itself, so the signal signature is exactly "(so)".
                appendRef(&iter, uniqueName, change.item == 0u ? appRootNode : change.item - 1u);
            }

            dbus_connection_send(conn, signal, nullptr);
            dbus_message_unref(signal);
        }
    }

    void AtspiProvider::Impl::appendCacheItem(DBusMessageIter* parent, u32 item) noexcept {
        const AtspiCacheItem& entry = cache.items[item];

        DBusMessageIter structure;
        dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, nullptr, &structure);

        // Item 0 is the synthetic application root (snapshot node a11yNoNode);
        // its wire path is the well-known application root path.
        appendRef(&structure, uniqueName, entry.node == a11yNoNode ? appRootNode : entry.node);
        appendRef(&structure, uniqueName, appRootNode);

        if (entry.node == a11yNoNode) {
            // A window/control reports its application as its parent; the
            // application itself reports the registry socket it embedded into,
            // which is what atk-adaptor and GTK4 send (the null reference here
            // confuses Orca). Fall back to the null reference when the Embed
            // reply carried no reference.
            if (socketName[0] != '\0' && socketPath[0] != '\0') {
                appendRefPath(&structure, socketName, socketPath);
            } else {
                appendRef(&structure, uniqueName, a11yNoNode);
            }
        } else if (entry.parent == a11yNoNode) {
            appendRef(&structure, uniqueName, appRootNode);
        } else {
            appendRef(&structure, uniqueName, entry.parent);
        }

        // index in parent / child count: libatspi places the item in its
        // parent's cached child array with `index` and sizes its own child array
        // from `childCount`. Both are the values GetIndexInParent and
        // GetChildCount serve.
        dbus_int32_t indexInParent = entry.indexInParent;
        dbus_int32_t childCount = entry.childCount;
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &indexInParent);
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_INT32, &childCount);
        appendInterfaceNames(&structure, entry.interfaces);

        char name[1024];
        copyName(name, sizeof(name), cache.nameOfItem(item));
        char const* nameWire = name;
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &nameWire);

        dbus_uint32_t role = static_cast<dbus_uint32_t>(entry.role);
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_UINT32, &role);

        char const* description = "";
        dbus_message_iter_append_basic(&structure, DBUS_TYPE_STRING, &description);

        // Same two u32 words the per-node GetState serves.
        DBusMessageIter states;
        dbus_message_iter_open_container(&structure, DBUS_TYPE_ARRAY, "u", &states);
        dbus_uint32_t words[2] = {static_cast<dbus_uint32_t>(entry.states), 0u};
        dbus_message_iter_append_basic(&states, DBUS_TYPE_UINT32, &words[0]);
        dbus_message_iter_append_basic(&states, DBUS_TYPE_UINT32, &words[1]);
        dbus_message_iter_close_container(&structure, &states);

        dbus_message_iter_close_container(parent, &structure);
    }

    void AtspiProvider::Impl::sendCacheItems(DBusConnection* connection, DBusMessage* call) {
        DBusMessage* reply = dbus_message_new_method_return(call);

        if (reply == nullptr) {
            return;
        }

        DBusMessageIter iter;
        DBusMessageIter array;
        dbus_message_iter_init_append(reply, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, cacheItemSignature, &array);
        {
            // One cache item per accessible object, straight from the published
            // list: no tree walk, no snapshot rebuild, no allocation.
            std::lock_guard<std::mutex> lock(mutex);
            cacheGets.fetch_add(1u);

            for (u32 i = 0; i < cache.count; ++i) {
                appendCacheItem(&array, i);
            }
        }
        dbus_message_iter_close_container(&iter, &array);
        sendReply(connection, reply);
    }

    void AtspiProvider::Impl::dispatchCache(DBusConnection* connection, DBusMessage* call, char const* interface, char const* member) {
        if (interface != nullptr && strcmp(interface, cacheIface) == 0) {
            if (strcmp(member, "GetItems") == 0) {
                sendCacheItems(connection, call);
                return;
            }

            sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
            return;
        }

        if (interface != nullptr && strcmp(interface, propertiesIface) == 0) {
            if (strcmp(member, "Get") == 0) {
                char const* ifaceName = nullptr;
                char const* property = nullptr;

                if (!getStringArgAt(call, 0, ifaceName) || !getStringArgAt(call, 1, property)) {
                    sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                    return;
                }

                if (strcmp(ifaceName, cacheIface) != 0 || strcmp(property, "version") != 0) {
                    sendError(connection, call, DBUS_ERROR_UNKNOWN_PROPERTY);
                    return;
                }

                DBusMessage* reply = dbus_message_new_method_return(call);

                if (reply == nullptr) {
                    return;
                }

                DBusMessageIter iter;
                DBusMessageIter variant;
                dbus_message_iter_init_append(reply, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "u", &variant);
                dbus_uint32_t version = cacheVersion;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &version);
                dbus_message_iter_close_container(&iter, &variant);
                sendReply(connection, reply);
                return;
            }

            if (strcmp(member, "GetAll") == 0) {
                DBusMessage* reply = dbus_message_new_method_return(call);

                if (reply == nullptr) {
                    return;
                }

                DBusMessageIter iter;
                DBusMessageIter array;
                DBusMessageIter entry;
                DBusMessageIter variant;
                dbus_message_iter_init_append(reply, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &array);
                dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                char const* name = "version";
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
                dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &variant);
                dbus_uint32_t version = cacheVersion;
                dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &version);
                dbus_message_iter_close_container(&entry, &variant);
                dbus_message_iter_close_container(&array, &entry);
                dbus_message_iter_close_container(&iter, &array);
                sendReply(connection, reply);
                return;
            }

            sendError(connection, call, DBUS_ERROR_UNKNOWN_METHOD);
            return;
        }

        if (interface != nullptr && strcmp(interface, introspectIface) == 0) {
            static char const* const cacheXml = "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
                                                "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
                                                "<node>"
                                                "<interface name=\"org.a11y.atspi.Cache\">"
                                                "<property name=\"version\" type=\"u\" access=\"read\"/>"
                                                "<method name=\"GetItems\"><arg type=\"a((so)(so)(so)iiassusau)\" direction=\"out\"/></method>"
                                                "<signal name=\"AddAccessible\"><arg type=\"((so)(so)(so)iiassusau)\"/></signal>"
                                                "<signal name=\"RemoveAccessible\"><arg type=\"(so)\"/></signal>"
                                                "</interface>"
                                                "</node>";
            sendString(connection, call, cacheXml);
            return;
        }

        sendError(connection, call, DBUS_ERROR_UNKNOWN_INTERFACE);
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
            dispatchCache(connection, call, interface, member);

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
        } else if (strcmp(interface, editableTextIface) == 0) {
            dispatchEditableText(connection, call, node, member);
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
                state = atspiStateOf(snapshot.nodes[node].role, snapshot.nodes[node].focused, snapshot.nodes[node].enabled);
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
            // Focus stays app state: queue the target and let the app thread
            // call View::focus(). Reporting success before the app has drained
            // it would be a lie, so the reply is true only when it was queued
            // and the resulting StateChanged event is the observable proof.
            if (!focusable(node)) {
                sendBool(connection, call, false);
                return;
            }

            enqueueFocus(node);
            sendBool(connection, call, true);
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

            // A disabled node exposes the Action interface (the role has one)
            // but must not perform the action: reply false instead of queueing
            // work that enqueueAction() would silently drop, so the client can
            // tell the invocation was refused.
            if (index != 0 || !hasAction || !actionable(node)) {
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
            const bool selected = node != appRootNode && node < snapshot.nodeCount
                && snapshot.nodes[node].selectionStart != a11yNoOffset
                && snapshot.nodes[node].selectionEnd != a11yNoOffset
                && snapshot.nodes[node].selectionEnd > snapshot.nodes[node].selectionStart;

            sendInt(connection, call, selected ? 1 : 0);
            return;
        }

        if (strcmp(member, "GetSelection") == 0) {
            i32 selectionNum = -1;

            if (!getI32ArgAt(call, 0, selectionNum)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            // One selection slot: the caret/anchor pair of the focused String.
            // No selection (or a slot other than 0) reports an empty range.
            i32 start = 0;
            i32 end = 0;

            if (selectionNum == 0 && node != appRootNode && node < snapshot.nodeCount
                && snapshot.nodes[node].selectionStart != a11yNoOffset
                && snapshot.nodes[node].selectionEnd != a11yNoOffset
                && snapshot.nodes[node].selectionEnd > snapshot.nodes[node].selectionStart) {
                start = static_cast<i32>(textCharOfByte(text, snapshot.nodes[node].selectionStart));
                end = static_cast<i32>(textCharOfByte(text, snapshot.nodes[node].selectionEnd));
            }

            sendIntPair(connection, call, start, end);
            return;
        }

        if (strcmp(member, "SetCaretOffset") == 0) {
            i32 offset = 0;

            if (!getI32ArgAt(call, 0, offset)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writableText(node) || offset < 0) {
                sendBool(connection, call, false);
                return;
            }

            // Queued for the app thread; AT-SPI counts characters, the View
            // seam counts UTF-8 bytes, so convert here, at the wire boundary.
            const u32 byte = textByteOfChar(text, static_cast<u32>(offset));

            enqueueTextEdit(node, A11yTextEditKind::SetCaret, byte, byte, nullptr);
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "AddSelection") == 0) {
            i32 start = 0;
            i32 end = 0;

            if (!getI32ArgAt(call, 0, start) || !getI32ArgAt(call, 1, end)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writableText(node) || start < 0 || end < start) {
                sendBool(connection, call, false);
                return;
            }

            enqueueTextEdit(
                node,
                A11yTextEditKind::SetSelection,
                textByteOfChar(text, static_cast<u32>(start)),
                textByteOfChar(text, static_cast<u32>(end)),
                nullptr
            );
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "SetSelection") == 0) {
            i32 selectionNum = -1;
            i32 start = 0;
            i32 end = 0;

            if (!getI32ArgAt(call, 0, selectionNum) || !getI32ArgAt(call, 1, start) || !getI32ArgAt(call, 2, end)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writableText(node) || selectionNum != 0 || start < 0 || end < start) {
                sendBool(connection, call, false);
                return;
            }

            enqueueTextEdit(
                node,
                A11yTextEditKind::SetSelection,
                textByteOfChar(text, static_cast<u32>(start)),
                textByteOfChar(text, static_cast<u32>(end)),
                nullptr
            );
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "RemoveSelection") == 0) {
            i32 selectionNum = -1;

            if (!getI32ArgAt(call, 0, selectionNum)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writableText(node) || selectionNum != 0) {
                sendBool(connection, call, false);
                return;
            }

            // Collapse the selection onto the caret: same write as Escape/arrow,
            // still one frame on the app thread.
            u32 caretByte = static_cast<u32>(text.length());

            if (node < snapshot.nodeCount && snapshot.nodes[node].caret != a11yNoOffset) {
                caretByte = snapshot.nodes[node].caret;
            }

            enqueueTextEdit(node, A11yTextEditKind::SetSelection, caretByte, caretByte, nullptr);
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "ScrollSubstringTo") == 0 || strcmp(member, "ScrollSubstringToPoint") == 0) {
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

    void AtspiProvider::Impl::dispatchEditableText(DBusConnection* connection, DBusMessage* call, u32 node, char const* member) {
        const bool writable = writableText(node);
        // EditableText's offsets are character offsets like the rest of the
        // Text interface; the queue stores UTF-8 byte offsets.
        const stl::StringView text = textOf(node);

        if (strcmp(member, "SetTextContents") == 0) {
            char const* value = nullptr;

            if (!getStringArgAt(call, 0, value)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writable) {
                sendBool(connection, call, false);
                return;
            }

            // Queued for the app thread, which applies it through
            // View::a11ySetValue(): one ordinary state change, one frame.
            enqueueTextEdit(node, A11yTextEditKind::SetValue, 0, 0, value);
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "GetTextContents") == 0) {
            char buffer[1024];
            copyName(buffer, sizeof(buffer), valueOf(node));
            sendString(connection, call, buffer);
            return;
        }

        if (strcmp(member, "InsertText") == 0) {
            i32 offset = 0;
            char const* inserted = nullptr;
            i32 length = 0;

            if (!getI32ArgAt(call, 0, offset) || !getStringArgAt(call, 1, inserted) || !getI32ArgAt(call, 2, length)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writable || offset < 0) {
                sendBool(connection, call, false);
                return;
            }

            // `length` is the byte count ATK hands to atk_text_insert_text();
            // libatspi clients pass the UTF-8 length. A negative length means
            // "the whole string", and an empty insert is a successful no-op.
            const size_t available = strlen(inserted);
            size_t bytes = length < 0 ? available : static_cast<size_t>(length);

            if (bytes > available) {
                bytes = available;
            }

            if (bytes == 0u) {
                sendBool(connection, call, true);
                return;
            }

            char buffer[editMaxText];
            copyName(buffer, sizeof(buffer), stl::StringView(reinterpret_cast<const u8*>(inserted), bytes));

            if (buffer[0] == '\0') {
                sendBool(connection, call, true);
                return;
            }

            const u32 byte = textByteOfChar(text, static_cast<u32>(offset));

            enqueueTextEdit(node, A11yTextEditKind::Insert, byte, byte, buffer);
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "DeleteText") == 0) {
            i32 start = 0;
            i32 end = 0;

            if (!getI32ArgAt(call, 0, start) || !getI32ArgAt(call, 1, end)) {
                sendError(connection, call, DBUS_ERROR_INVALID_ARGS);
                return;
            }

            if (!writable || start < 0 || end <= start) {
                sendBool(connection, call, false);
                return;
            }

            enqueueTextEdit(
                node,
                A11yTextEditKind::Delete,
                textByteOfChar(text, static_cast<u32>(start)),
                textByteOfChar(text, static_cast<u32>(end)),
                nullptr
            );
            sendBool(connection, call, true);
            return;
        }

        if (strcmp(member, "CopyText") == 0 || strcmp(member, "CutText") == 0
            || strcmp(member, "PasteText") == 0 || strcmp(member, "SetAttributes") == 0) {
            // Clipboard-mediated edits stay unimplemented: they would need the
            // host clipboard seam on the app thread, not a text write.
            sendBool(connection, call, false);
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
            // drops its calls (sender=:not.active.yet). The decision is a named
            // constant so a unit test pins it; see docs/BACKLOG.md B21.
            sendString(connection, call, atspiApplicationBusAddress);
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

                // Character offset of the snapshot caret; 0 for a node without
                // one (and for the application root).
                dbus_int32_t value = 0;

                if (node != appRootNode && node < snapshot.nodeCount && snapshot.nodes[node].caret != a11yNoOffset) {
                    value = static_cast<dbus_int32_t>(textCharOfByte(textOf(node), snapshot.nodes[node].caret));
                }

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
            "<property name=\"CaretOffset\" type=\"i\" access=\"read\"/>"
            "<method name=\"GetText\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"GetStringAtOffset\"><arg type=\"i\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetCharacterAtOffset\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"SetCaretOffset\"><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"GetNSelections\"><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"GetSelection\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>"
            "<method name=\"AddSelection\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"RemoveSelection\"><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"SetSelection\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const editableTextXml =
            "<interface name=\"org.a11y.atspi.EditableText\">"
            "<method name=\"SetTextContents\"><arg type=\"s\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"GetTextContents\"><arg type=\"s\" direction=\"out\"/></method>"
            "<method name=\"InsertText\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "<method name=\"DeleteText\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method>"
            "</interface>";
        static char const* const eventXml =
            "<interface name=\"org.a11y.atspi.Event.Object\">"
            "<signal name=\"StateChanged\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
            "<signal name=\"PropertyChange\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
            "<signal name=\"TextChanged\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
            "<signal name=\"TextCaretMoved\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
            "<signal name=\"TextSelectionChanged\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
            "<signal name=\"ChildrenChanged\"><arg type=\"s\"/><arg type=\"i\"/><arg type=\"i\"/><arg type=\"v\"/><arg type=\"(so)\"/></signal>"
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
            "<node>%s%s%s%s%s%s%s</node>",
            accessibleXml,
            componentXml,
            hasInterface(interfaces, AtspiInterfaces::Action) ? actionXml : "",
            hasInterface(interfaces, AtspiInterfaces::Text) ? textXml : "",
            hasInterface(interfaces, AtspiInterfaces::EditableText) ? editableTextXml : "",
            hasInterface(interfaces, AtspiInterfaces::Application) ? applicationXml : "",
            eventXml
        );

        sendString(connection, call, xml);
    }

    // ---- public API ------------------------------------------------------

    AtspiProvider::AtspiProvider() noexcept
        : AtspiProvider(OwnPool{}) {
    }

    AtspiProvider::AtspiProvider(OwnPool) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    AtspiProvider::AtspiProvider(stl::ObjPool* pool) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    void AtspiProvider::init() noexcept {
        impl_ = new (pool_->allocate(sizeof(Impl))) Impl();
    }

    AtspiProvider::~AtspiProvider() {
        stop();

        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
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
        impl->pendingAction.store(nullptr);
        impl->pendingFocus.store(nullptr);
        impl->pendingEdit.store(nullptr);
        impl->running.store(false);

        // Drop the published snapshot and the cache it fed: after stop() a
        // stale GetItems or a queued action must not answer from a tree that is
        // gone, and a later start() is a fresh baseline rather than a diff.
        {
            std::lock_guard<std::mutex> lock(impl->mutex);
            impl->snapshot = A11ySnapshot{};
            impl->next = A11ySnapshot{};
            impl->previous = A11ySnapshot{};
            impl->cache = AtspiCache{};
            impl->nextCache = AtspiCache{};
            impl->hasSnapshot = false;
        }
        impl->events.count = 0;
        impl->events.truncated = false;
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

        // The walk is the app thread's job and stays outside the snapshot
        // mutex: the cache is built from the same snapshot in the same pass, so
        // GetItems never walks and a client reply never waits for a tree walk.
        buildA11ySnapshot(root, impl->next, impl->scratch);
        buildAtspiCache(impl->next, stl::StringView(impl->appName), impl->nextCache);
        impl->cacheBuilds.fetch_add(1u);

        A11yEventList events;
        AtspiCacheChanges changes;
        bool hadSnapshot = false;

        {
            std::lock_guard<std::mutex> lock(impl->mutex);
            hadSnapshot = impl->hasSnapshot;

            if (hadSnapshot) {
                diffA11ySnapshots(impl->previous, impl->next, events);
                diffAtspiCaches(impl->cache, impl->nextCache, changes);
            }

            impl->snapshot = impl->next;
            impl->cache = impl->nextCache;
        }

        // Emit without holding the snapshot mutex: a client method call that
        // dispatches while we flush must not wait on it (and we must not wait
        // for the dispatcher's connection lock while it waits for the mutex).
        // The first publish is a baseline, not "everything appeared" events.
        if (hadSnapshot) {
            // Cache maintenance first: a client that receives a ChildrenChanged
            // or PropertyChange for a new object already has it in bulk.
            impl->emitCacheChanges(changes);
            impl->emitEvents(events, impl->previous, impl->snapshot);
        }

        impl->previous = impl->next;
        impl->hasSnapshot = true;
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

    bool AtspiProvider::takeFocus(View const*& target) noexcept {
        if (impl_ == nullptr) {
            return false;
        }

        View const* pending = impl_->pendingFocus.exchange(nullptr);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    bool AtspiProvider::takeEdit(View const*& target, A11yTextEdit& edit, stl::Buffer& text) noexcept {
        if (impl_ == nullptr) {
            return false;
        }

        std::lock_guard<std::mutex> lock(impl_->editMutex);

        View const* pending = impl_->pendingEdit.exchange(nullptr);

        if (pending == nullptr) {
            return false;
        }

        target = pending;
        edit = impl_->editRequest;
        text.reset();
        text.append(impl_->editText, strlen(impl_->editText));

        return true;
    }

    u64 AtspiProvider::handledMessages() const noexcept {
        return impl_ != nullptr ? impl_->handled.load() : 0u;
    }

    u64 AtspiProvider::cacheBuilds() const noexcept {
        return impl_ != nullptr ? impl_->cacheBuilds.load() : 0u;
    }

    u64 AtspiProvider::cacheGets() const noexcept {
        return impl_ != nullptr ? impl_->cacheGets.load() : 0u;
    }

    stl::StringView AtspiProvider::busAddress() const noexcept {
        return impl_ != nullptr ? stl::StringView(impl_->busAddress) : stl::StringView();
    }
}
#endif
