#include <mol/a11y/atspi_cache.h>

#include <string.h>

namespace cx {
    namespace {
        // Copies `name` into the cache's own arena, truncating on a code point
        // boundary when it is full (never silently: `complete` says so).
        void appendName(AtspiCache& out, AtspiCacheItem& item, stl::StringView name) noexcept {
            const u32 available = atspiCacheMaxText - out.textUsed;
            u32 length = static_cast<u32>(name.length() < available ? name.length() : available);
            const u8* bytes = name.data();
            const bool fit = length == name.length();

            if (!fit) {
                while (length > 0u && length < name.length() && isContinuationByte(bytes[length])) {
                    --length;
                }
            }

            item.nameOffset = out.textUsed;
            item.nameLength = length;

            if (length != 0u) {
                memcpy(out.text + out.textUsed, bytes, length);
            }

            out.textUsed += length;

            if (!fit) {
                out.complete = false;
            }
        }

        void addChange(AtspiCacheChanges& out, bool added, u32 item) noexcept {
            if (out.count >= atspiCacheMaxChanges) {
                out.truncated = true;

                return;
            }

            AtspiCacheChange& change = out.items[out.count++];
            change.added = added;
            change.item = item;
        }
    }

    stl::StringView AtspiCache::nameOfItem(u32 item) const noexcept {
        if (item >= count) {
            return stl::StringView();
        }

        const AtspiCacheItem& entry = items[item];

        return stl::StringView(static_cast<const u8*>(static_cast<const void*>(text + entry.nameOffset)), entry.nameLength);
    }

    void buildAtspiCache(A11ySnapshot const& snapshot, stl::StringView appName, AtspiCache& out) noexcept {
        out.count = 0;
        out.textUsed = 0;
        out.complete = true;

        // The synthetic application root every AT-SPI client sees above the
        // arranged tree. Its role/interfaces/states mirror dispatchAccessible's
        // application-root branch exactly, so a cached read agrees with a
        // per-property GetRole/GetState.
        AtspiCacheItem& root = out.items[out.count++];
        root = AtspiCacheItem{};
        root.node = a11yNoNode;
        root.parent = a11yNoNode;
        root.indexInParent = -1;
        root.childCount = snapshot.nodeCount > 0u ? 1 : 0;
        root.role = AtspiRole::Application;
        root.interfaces = atspiInterfacesOf(A11yRole::Unknown, true);
        root.states = AtspiState::Enabled | AtspiState::Sensitive | AtspiState::Showing | AtspiState::Visible;
        appendName(out, root, appName);

        for (u32 i = 0; i < snapshot.nodeCount; ++i) {
            const A11ySnapshotNode& node = snapshot.nodes[i];

            AtspiCacheItem& item = out.items[out.count++];
            item = AtspiCacheItem{};
            item.view = node.view;
            item.node = i;
            item.parent = node.parent;
            // Snapshot node 0 is the only child of the synthetic application
            // root, so its index in parent is 0 even though the snapshot has no
            // node above it.
            item.indexInParent = node.parent == a11yNoNode ? 0 : static_cast<i32>(snapshot.indexInParent(i));
            item.childCount = static_cast<i32>(node.childCount);
            item.role = atspiRoleOf(node.role);
            item.interfaces = atspiInterfacesOf(node.role);
            item.states = atspiStateOf(node.role, node.focused, node.enabled);
            appendName(out, item, snapshot.nameOf(i));
        }
    }

    void diffAtspiCaches(AtspiCache const& before, AtspiCache const& after, AtspiCacheChanges& out) noexcept {
        out.count = 0;
        out.truncated = false;

        const u32 limit = before.count > after.count ? before.count : after.count;

        for (u32 i = 0; i < limit; ++i) {
            const bool hasBefore = i < before.count;
            const bool hasAfter = i < after.count;
            bool same = hasBefore && hasAfter;

            // Item 0 (the synthetic root) is always the same object; everything
            // else is identified by its view, because a path's occupant can
            // change when a structural change shifts the pre-order.
            if (same && i != 0u) {
                same = before.items[i].view != nullptr && before.items[i].view == after.items[i].view;
            }

            if (same) {
                continue;
            }

            if (hasBefore) {
                addChange(out, false, i);
            }

            if (hasAfter) {
                addChange(out, true, i);
            }
        }
    }
}
