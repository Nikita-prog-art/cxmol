#pragma once

// UI Automation adapter hooks for the Win32 host.
//
// The provider itself lives in win32_uia.cpp and is compiled only when the
// toolchain has <uiautomation.h>/<uiautomationcore.h>; the class is opaque here
// so mol/host/win32.cpp never includes the COM headers. A provider serves one
// host window and one published snapshot (mol/a11y/snapshot.h); the app thread
// republishes it after a tree change and drains queued accessible actions
// (IInvokeProvider::Invoke) on its own loop, exactly like the AT-SPI adapter.

#include <mol/paint/geom.h>

namespace stl {
    class ObjPool;
}

#include <std/lib/buffer.h>
#include <std/sys/types.h>

namespace cx {
    class View;

#if defined(_WIN32)
    class Win32UiaProvider;

    // True when the build has the UI Automation headers, i.e. when the provider
    // is compiled in. False keeps enableUia() a no-op instead of failing.
    bool win32UiaAvailable() noexcept;

    // Creates the provider for `hwnd` and publishes `root`. The returned object
    // is owned by the caller (release it with win32UiaDestroy).
    // `pool` owns the provider and every UIA object it hands out: the window can
    // drop it with win32UiaDestroy (which shuts it down) and the arena frees it.
    Win32UiaProvider* win32UiaCreate(stl::ObjPool* pool, View const& root, void* hwnd, f32 dpiScale) noexcept;

    // Drops the caller's reference; the provider (and its node objects) stay
    // alive while a UI Automation client still holds a reference. Safe to call
    // with nullptr.
    void win32UiaDestroy(Win32UiaProvider* provider) noexcept;

    // App thread: rebuilds the published snapshot from `root`. Node objects are
    // index-bound and read the new snapshot in place, so UIA elements a client
    // already holds keep working; elements for nodes that disappeared answer
    // UIA_E_ELEMENTNOTAVAILABLE.
    void win32UiaPublish(Win32UiaProvider* provider, View const& root, f32 dpiScale) noexcept;

    // App thread: one queued IInvokeProvider::Invoke target, or null. The caller
    // validates the view against its live tree before acting.
    View const* win32UiaTakeAction(Win32UiaProvider* provider) noexcept;

    // App thread: one queued IRawElementProviderFragment::SetFocus target, or
    // null. The caller validates the view then calls View::focus().
    View const* win32UiaTakeFocus(Win32UiaProvider* provider) noexcept;

    // App thread: one queued IValueProvider::SetValue write, or null. `text`
    // receives the requested UTF-8 value; the caller validates the view then
    // applies it through View::a11ySetValue().
    View const* win32UiaTakeEdit(Win32UiaProvider* provider, stl::Buffer& text) noexcept;

    // App thread: one queued ITextRangeProvider::Select()/AddToSelection()/
    // RemoveFromSelection() write, or null. `start`/`end` are UTF-8 byte
    // offsets into the value (the provider converted the range's UTF-16 units);
    // the caller validates the view then applies View::a11ySetSelection().
    View const* win32UiaTakeSelection(Win32UiaProvider* provider, u32& start, u32& end) noexcept;

    // Borrowed IRawElementProviderSimple* for the root node, as void* so this
    // header stays free of the COM headers. Null without a snapshot. Test and
    // diagnostic hook for the direct-provider path.
    void* win32UiaRootProvider(Win32UiaProvider* provider) noexcept;

    // WM_GETOBJECT: handles UiaRootObjectId and returns true with `result` set to
    // the LRESULT for the window procedure (UiaReturnRawElementProvider). Returns
    // false for every other object id, so win32.cpp can fall through to
    // DefWindowProc.
    bool win32UiaHandleGetObject(Win32UiaProvider* provider, void* hwnd, u64 wParam, i64 lParam, i64& result) noexcept;
#endif
}
