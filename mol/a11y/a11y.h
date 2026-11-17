#pragma once

#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

namespace cx {
    // Typed accessibility roles. The runtime mirror is what UIA/AT-SPI adapters
    // will read; it is produced from the arranged tree, not from a platform API.
    enum class A11yRole : u8 {
        Page,
        Button,
        Text,
        TextField,
        List,
        ListItem,
        Scroll,
        Row,
        Unknown,
    };

    char const* a11yRoleName(A11yRole role) noexcept;

    // Maps View::viewKind() ("page", "button", "string", ...) to a role.
    A11yRole a11yRoleOf(View const& view) noexcept;

    // Deterministic pre-order dump, one line per view:
    //   role "name" value="value" bounds=x,y,w,h focused=0|1 disabled=0|1 children=n
    // Names come from View::a11yName() (button label, page title, label text,
    // entry hint), values from View::a11yValue() (entry text); containers have
    // both empty. No addresses, no platform text.
    void dumpA11yTree(View const& root, stl::Buffer& out);
}
