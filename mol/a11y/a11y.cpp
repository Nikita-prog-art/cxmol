#include <mol/a11y/a11y.h>

#include <std/str/view.h>

namespace cx {
    namespace {
        void appendU64(stl::Buffer& out, u64 value) noexcept {
            u8 digits[20];
            u32 count = 0;

            do {
                digits[count++] = static_cast<u8>('0' + value % 10u);
                value /= 10u;
            } while (value != 0u);

            while (count > 0u) {
                out.append(&digits[--count], 1);
            }
        }


        void indent(stl::Buffer& out, u32 depth) noexcept {
            for (u32 i = 0; i < depth; ++i) {
                out.append("  ", 2);
            }
        }

        void dumpTree(View const& view, stl::Buffer& out, u32 depth, stl::Buffer& scratch) noexcept {
            // Same rule as the snapshot: an ignored subtree is not in the
            // accessible mirror at all.
            if (view.a11yIgnored()) {
                return;
            }

            indent(out, depth);
            const char* role = a11yRoleName(a11yRoleOf(view));
            size_t roleLength = 0;

            while (role[roleLength] != '\0') {
                ++roleLength;
            }

            out.append(role, roleLength);
            out.append(" ", 1);

            scratch.reset();
            view.a11yName(scratch);
            dumpQuotedText(out, stl::StringView(static_cast<const u8*>(scratch.data()), scratch.length()));

            out.append(" value=", 7);
            scratch.reset();
            view.a11yValue(scratch);
            dumpQuotedText(out, stl::StringView(static_cast<const u8*>(scratch.data()), scratch.length()));

            out.append(" bounds=", 8);
            dumpFixed2(out, view.bounds().x);
            out.append(",", 1);
            dumpFixed2(out, view.bounds().y);
            out.append(",", 1);
            dumpFixed2(out, view.bounds().w);
            out.append(",", 1);
            dumpFixed2(out, view.bounds().h);
            out.append(" focused=", 9);
            out.append(view.focused() ? "1" : "0", 1);
            out.append(" disabled=", 10);
            out.append(view.a11yEnabled() ? "0" : "1", 1);
            out.append(" children=", 10);
            appendU64(out, static_cast<u64>(view.childCount()));
            out.append("\n", 1);

            for (size_t i = 0; i < view.childCount(); ++i) {
                dumpTree(*view.child(i), out, depth + 1u, scratch);
            }
        }
    }

    char const* a11yRoleName(A11yRole role) noexcept {
        switch (role) {
            case A11yRole::Page:
                return "page";
            case A11yRole::Button:
                return "button";
            case A11yRole::Text:
                return "text";
            case A11yRole::TextField:
                return "textfield";
            case A11yRole::List:
                return "list";
            case A11yRole::ListItem:
                return "listitem";
            case A11yRole::Scroll:
                return "scroll";
            case A11yRole::Row:
                return "row";
            default:
                return "unknown";
        }
    }

    A11yRole a11yRoleOf(View const& view) noexcept {
        const char* kind = view.viewKind();

        if (stl::StringView(kind) == u8"page") {
            return A11yRole::Page;
        }
        if (stl::StringView(kind) == u8"button") {
            return A11yRole::Button;
        }
        if (stl::StringView(kind) == u8"label") {
            return A11yRole::Text;
        }
        if (stl::StringView(kind) == u8"string") {
            return A11yRole::TextField;
        }
        if (stl::StringView(kind) == u8"list") {
            return A11yRole::List;
        }
        if (stl::StringView(kind) == u8"list-row") {
            return A11yRole::ListItem;
        }
        if (stl::StringView(kind) == u8"scroll") {
            return A11yRole::Scroll;
        }
        if (stl::StringView(kind) == u8"row") {
            return A11yRole::Row;
        }

        return A11yRole::Unknown;
    }

    void dumpA11yTree(View const& root, stl::Buffer& out) {
        stl::Buffer scratch;

        dumpTree(root, out, 0u, scratch);
    }
}
