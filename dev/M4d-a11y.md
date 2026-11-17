# M4d contract — platform accessibility adapters (AT-SPI2, UI Automation)

Status: AT-SPI2 provider is implemented and verified end to end with a real
libatspi client; the Windows UI Automation provider is implemented and its
in-process UIA client assertions run in `test.exe` through WSL interop. This
document records the protocol, what the live tests actually prove, what is not
exercised, and the traps that cost time.

Track owner: accessibility adapters. Ownership: `mol/a11y/**`,
`mol/host/win32*` (UIA part), `dev/atspi.sh`, the AT-SPI line in
`dev/accept.sh`, and the `dbus-1`/`atspi-2`/`uiautomationcore` entries in
`build.py`.

## 1. Layers

```
View tree (arranged)
   └── dumpA11yTree                 mol/a11y      deterministic text mirror
   └── buildA11ySnapshot            mol/a11y/snapshot.h
          ├── AtspiProvider         mol/a11y/atspi.{h,cpp}      Linux, libdbus
          └── Win32UiaProvider      mol/host/win32_uia.{h,cpp}   Windows, UIA COM
```

`mol/a11y/snapshot.h` is the platform-free copy every adapter serves: fixed
capacities (`512` nodes, `511` child links, `16 KiB` of names), pre-order node
array with parent/child links, names from `View::a11yText()`, `bounds` already
translated into window coordinates (every ancestor's `scrollOffset()` subtracted,
the same translation `paintTree()` applies) and `focused`/`enabled` flags.
`buildA11ySnapshot()` never allocates after the first call (one reused name
scratch buffer), so adapters never touch the live tree from a provider thread.

`mol/a11y` remains the single mirror: `dumpA11yTree` still prints exactly the
format from `dev/M3c.md`, so the existing `todo --a11y` gate is untouched.

## 2. AT-SPI2 provider (Linux)

### 2.1 Objects and interfaces

One D-Bus connection per application, private to the accessibility bus:

| path | object |
| --- | --- |
| `/org/a11y/atspi/accessible/root` | synthetic application root (`ATSPI_ROLE_APPLICATION`) |
| `/org/a11y/atspi/accessible/<n>` | snapshot node `n` (pre-order index; `0` is the page) |
| `/org/a11y/atspi/cache` | app-side cache object, `GetItems` returns an empty array |
| `/org/a11y/atspi/null` | the AT-SPI "no such accessible" reference |

Interfaces per node:

* `org.a11y.atspi.Accessible` on every node: `GetChildAtIndex`, `GetChildren`,
  `GetIndexInParent`, `GetRelationSet` (empty), `GetRole`, `GetRoleName`,
  `GetLocalizedRoleName`, `GetState`, `GetAttributes` (empty), `GetApplication`,
  `GetInterfaces`, plus the properties `Name`, `Description`, `Parent`,
  `ChildCount`, `Locale`, `AccessibleId`, `HelpText`. The legacy `GetName` /
  `GetDescription` methods exist too (older ATK clients call them).
* `org.a11y.atspi.Component` on every node: `GetExtents`, `GetPosition`,
  `GetSize`, `Contains`, `GetAccessibleAtPoint`, `GetLayer`, `GetMDIZOrder`,
  `GetAlpha`, `GrabFocus` (false), `SetExtents`/`SetPosition`/`SetSize`/
  `ScrollTo`/`ScrollToPoint` (false).
* `org.a11y.atspi.Action` on buttons: `NActions` = 1, `GetActions`
  (`("click", "Clicks the button", "")`), `GetName`, `GetLocalizedName`,
  `GetDescription`, `GetKeyBinding`, `DoAction`.
* `org.a11y.atspi.Text` on text fields: `CharacterCount`, `CaretOffset`,
  `GetText` (character offsets, UTF-8 safe), `GetStringAtOffset`,
  `GetTextAtOffset`/`Before`/`After`, `GetCharacterAtOffset`,
  `GetCharacterExtents`, `GetRangeExtents`, `GetAttributeValue`,
  `GetAttributes`, `GetAttributeRun`, `GetDefaultAttributes`,
  `GetDefaultAttributeSet`, `GetNSelections`, `GetSelection`,
  `AddSelection`/`RemoveSelection`/`SetSelection`/`SetCaretOffset` (false),
  `GetOffsetAtPoint`, `GetBoundedRanges`.
* `org.a11y.atspi.Application` on the application root: `ToolkitName`,
  `Version`, `ToolkitVersion`, `AtspiVersion` (`"2.1"`), `InterfaceVersion`,
  `Id` (0; the registry writes it with `Properties.Set`, which we accept),
  `GetLocale`, `GetApplicationBusAddress`.
* `org.a11y.atspi.Socket` on the root as a no-op (`Embedded`, `Unembed`) plus
  `org.freedesktop.DBus.Properties` (`Get`, `GetAll`, `Set`), and a small
  `org.freedesktop.DBus.Introspectable.Introspect` for `gdbus introspect`.

Role mapping (`mol/a11y/atspi.h`, cross-checked against `atspi-constants.h` by
`static_assert` in `app/todo/main.cpp`):

| mirror role | AT-SPI role | role name |
| --- | --- | --- |
| Page | FRAME (23) | `frame` |
| Button | PUSH_BUTTON (43) | `push button` |
| Text | LABEL (29) | `label` |
| TextField | ENTRY (79) | `entry` |
| List | LIST (31) | `list` |
| ListItem | LIST_ITEM (32) | `list item` |
| Scroll | SCROLL_PANE (49) | `scroll pane` |
| Row | PANEL (39) | `panel` |
| Unknown | UNKNOWN (67) | `unknown` |
| (application root) | APPLICATION (75) | `application` |

`GetState` sends two `u32` words (bit `n` of the concatenated 64-bit mask is
state `n`): `ENABLED`, `SENSITIVE`, `SHOWING`, `VISIBLE` always;
`FOCUSABLE` on buttons/entries; `EDITABLE`, `SINGLE_LINE` on entries; `FOCUSED`
for the snapshot's focused node.

### 2.2 Registration path

1. `org.a11y.Bus.GetAddress` on the **session** bus (D-Bus activation starts
   `at-spi-bus-launcher`, which starts a private `dbus-daemon` on the
   accessibility bus plus `at-spi2-registryd` on it).
2. `dbus_connection_open_private(address)`, `dbus_bus_register()` for a unique
   name.
3. `org.a11y.atspi.Socket.Embed((unique_name, "/org/a11y/atspi/accessible/root"))`
   on the registry root `/org/a11y/atspi/accessible/root`, destination
   `org.a11y.atspi.Registry`. The reply is the registry's own socket reference
   and becomes the application root's `Parent` property. registryd immediately
   calls `Properties.Set` on `org.a11y.atspi.Application.Id` (accepted) and
   `GetApplicationBusAddress`.
4. The registry lists the application root in its `GetChildren`/`ChildCount`,
   which is what `atspi_get_desktop()` walks.

`start()` sends `Embed` asynchronously and dispatches incoming traffic while it
waits for the reply, because registryd calls back into the new object before the
reply arrives.

### 2.3 Threading and the frame path

* `publish(root)` (app thread) copies the snapshot under a mutex; the app calls
  it after a tree change (see `todo --atspi`), never from `paint()`.
* `pump(maxMessages, waitMs)` is the host-loop idle step: it reads/writes the
  connection and dispatches at most `maxMessages` messages. It is not called
  from paint.
* `runThread()` starts a dispatcher for apps that also host the client in the
  same process (the `todo --atspi` mode); otherwise the host loop pumps.
* `DoAction` never executes app code on the D-Bus thread: it stores the target
  `View*` in an atomic slot (coalescing further activations) and the app drains
  it with `takeAction()` on its own loop, validates the pointer against the live
  tree and performs the click.
* Reply construction is allocation-free: no heap in `dispatch`, no `stl::Buffer`
  growth after the first publish.

### 2.4 What the live test proves (`dev/atspi.sh`, `todo --atspi`)

`dev/atspi.sh` runs `todo --atspi` inside `dbus-run-session`, i.e. a private
session bus, with `XDG_RUNTIME_DIR` pointed at `.tmp/atspi-runtime`, so the real
accessibility bus and registry are started exactly as on a desktop. The mode
builds the real todo scene, starts the provider on a dispatcher thread and then
acts as a libatspi client:

1. `atspi_init()` + `atspi_get_desktop(0)`; polls the registry until the
   application root named `cxmol todo` appears (proves `Socket.Embed`
   registration and the registry listing).
2. Application root: role `ATSPI_ROLE_APPLICATION` and role name equal to
   `atspi_role_get_name(ATSPI_ROLE_APPLICATION)` (proves `GetRole`,
   `GetRoleName` and the wire enum numbers).
3. Its first child: name `Todos`, role `ATSPI_ROLE_FRAME` (proves the page
   node and `Accessible.Name`/`GetChildAtIndex`).
4. A real app click focuses the input, then the *entry* node reports
   `ATSPI_STATE_FOCUSED` through `GetState` (proves `GetState` and that the
   published snapshot tracks focus).
5. Typing through `Key` events makes the entry's `org.a11y.atspi.Text`
   report `CharacterCount == 8` and `GetText(0, 8) == "buy milk"` (proves the
   Text interface and UTF-8 offsets).
6. The `Add` button: role `ATSPI_ROLE_BUTTON`, `Component.GetExtents(SCREEN)`
   equals the view's arranged rectangle (rounded), `Component.Contains(centre)`
   is true (proves Component).
7. `atspi_action_get_n_actions() >= 1` and `atspi_action_do_action(button, 0)`
   return success; the app loop drains the queued view, performs the click, the
   todo model gains exactly one row, and a fresh walk shows the list with one
   child carrying the `buy milk` label (proves `org.a11y.atspi.Action` and the
   whole provider→app action path).
8. Prints one deterministic line:
   `todo atspi ok app="cxmol todo" nodes=8 role=application frame="Todos"
   button="Add" extents=16,86,968,35 focused=entry text="buy milk" chars=8
   rows=1 action=click`

A full run takes well under a second (bus activation included), so the gate is
part of `accept.sh` rather than a separate opt-in.

### 2.5 What is *not* exercised (honest limitations)

* No real screen reader (Orca) and no AT-SPI **event** subscription: the
  provider does not emit `org.a11y.atspi.Event.Object` signals
  (`StateChanged`, `NameChanged`, `ChildrenChanged`,
  `org.a11y.atspi.Cache.AddAccessible`/`RemoveAccessible`). Clients that poll
  properties see current state; clients that wait for events see nothing.
* No peer-to-peer application bus: `GetApplicationBusAddress` returns `""`,
  which makes libatspi keep using the accessibility bus. See the gotcha in
  §5.2 for why returning a bus address there breaks clients.
* No app-side cache: `Cache.GetItems` returns an empty array, so libatspi falls
  back to direct per-property calls. A provider with a real cache would emit
  `AddAccessible`/`RemoveAccessible`; we do not.
* `GrabFocus`, `SetExtents`/`SetPosition`/`SetSize`, `ScrollTo*`,
  `SetCaretOffset`, selections and editable text are not implemented (they
  return `false`); focus and value changes stay app-driven.
* One text channel per node (the M3c deviation): an entry's `Name` and its
  `Text` content are the same string, so a hint/label is not exposed separately
  and a text field's name changes as the user types.
* Screen and window coordinates are identical: the provider is given window
  coordinates and there is no decorated top-level window above the page, so
  `GetExtents(SCREEN)` equals `GetExtents(WINDOW)`.
* `enabled` is always true: the mirror has no disabled source yet
  (`dumpA11yTree` prints `disabled=0` unconditionally).
* Only verified against `at-spi2-core` 2.56 (libatspi and registryd from the
  distribution) on one machine.

## 3. UI Automation provider (Windows)

### 3.1 Architecture

`mol/host/win32_uia.{h,cpp}` compiles when `_WIN32` and `<uiautomation.h>` /
`<uiautomationcore.h>` exist (mingw-w64 headers do; the native build compiles an
inert stub, so Linux/`test` are unaffected).

* `Win32Host::enableUia(View const&)` creates the provider for the host window,
  publishes the first snapshot and makes `Win32Host::publishUia()` available;
  `uiaEnabled()`, `takeUiaAction()` and `uiaProvider()` (opaque, for tests) are
  the rest of the API.
* `WM_GETOBJECT` with `UiaRootObjectId` (-25) is answered with
  `UiaReturnRawElementProvider(hwnd, wParam, lParam, root)`. Every other object
  id falls through to `DefWindowProcW`.
* The root fragment's `get_HostRawElementProvider` returns
  `UiaHostProviderFromHwnd(hwnd)` (required, see §5.3).
* Every snapshot node gets one COM object implementing
  `IRawElementProviderSimple`, `IRawElementProviderFragment` (and
  `IRawElementProviderFragmentRoot` on the root), plus `IInvokeProvider`
  (buttons) and `IValueProvider` (text fields). Objects are cached by index,
  reference-counted, and read the published snapshot in place, so a republish
  keeps element identity stable.
* Properties: `Name`, `ControlType` (pane/button/edit/text/list/listitem),
  `BoundingRectangle` (logical snapshot rect × `Win32Host::dpiScale()` + client
  origin in screen coordinates), `IsKeyboardFocusable`, `IsEnabled`,
  `HasKeyboardFocus`, `IsControlElement`/`IsContentElement`, `IsOffscreen`,
  `ProcessId`, `FrameworkId` (`"cxmol"`), `ClassName` (`cxmol.button` …),
  `AutomationId` (`cxmol.node.<n>`), `HelpText`/`ItemStatus` (empty).
* `IInvokeProvider::Invoke` only queues the node's `View*`
  (`Win32Host::takeUiaAction`); the app performs its own click on its loop.
  `IValueProvider` is read-only (`SetValue` returns `UIA_E_NOTSUPPORTED`).
  `SetFocus` returns `UIA_E_NOTSUPPORTED` (focus stays app state).

### 3.2 What the tests prove (`mol/host/win32_ut.cpp`, `HostWin32Uia`)

`JOBS=4 ./dev/win.sh` runs `test.exe` natively; the suite creates a hidden
`Win32Host`, enables UIA and then:

* `UiaClientWalksAndInvokes` — a real UI Automation client in the same process:
  `CoInitializeEx(MTA)`, `CoCreateInstance(CLSID_CUIAutomation)`,
  `ElementFromHandle(hwnd)`, `get_CurrentName == L"Todos"`, control type
  `UIA_PaneControlTypeId`, `FrameworkId == L"cxmol"`;
  `FindAll(TreeScope_Children)` finds the `Add` button
  (`UIA_ButtonControlTypeId`, `IsEnabled`, `IsKeyboardFocusable`,
  `IsContentElement`), its `BoundingRectangle` equals the arranged rectangle in
  screen coordinates at the host DPI scale, the `buy milk` edit exposes
  `IUIAutomationValuePattern` with `CurrentValue == L"buy milk"`, focusing the
  view and republishing makes `CurrentHasKeyboardFocus` true, and
  `IUIAutomationInvokePattern::Invoke()` ends up in
  `Win32Host::takeUiaAction()` as the button's view and changes the scene's
  click counter exactly once.
* `ProviderInterfacesDirectly` — the same provider interfaces without the UIA
  client: root name/control type through `GetPropertyValue`, the first child
  through `Navigate(FirstChild)`, `GetPatternProvider(UIA_InvokePatternId)` +
  `IInvokeProvider::Invoke`, and in-place refresh after `publishUia` (an element
  the client already holds reads the new snapshot).
* `ProviderAttachesToTheHostWindow` — inert before `enableUia`, attached after,
  idempotent.

The live-client test prints `win32uia: …` to stdout and falls back to the
direct-provider assertions if `CoInitializeEx`, `CoCreateInstance` or
`ElementFromHandle` fails, printing the failing HRESULT. In this environment the
live client attaches, so the fallback is exercised only by
`ProviderInterfacesDirectly`.

### 3.3 UIA limitations

* No UIA **events** (`UiaRaiseStructureChangedEvent`,
  `UiaRaiseAutomationEvent(UIA_AutomationFocusChangedEventId)`,
  `UIA_PropertyChangedEventId`), so clients that wait for events do not refresh;
  polling properties works.
* `SetValue` is not implemented (read-only `ValuePattern`); the mirror has no
  write channel back into a brick.
* `SetFocus` does not move focus.
* The window's non-client chrome appears as an extra child of the root fragment
  (UIA merges the HWND host provider); clients must match by name/control type,
  and the tests do.
* Only the Win32 host is adapted; the SDL3 host on Windows has no UIA provider.
* Verified in-process only (client in `test.exe`). Cross-process UIA against
  Inspect.exe/Narrator was not exercised (the hidden test window has no session
  desktop of its own under WSL).

## 4. Gate commands

```
JOBS=4 ./dev/build.sh           # native build + suite (UIA stubs inert)
./dev/accept.sh                 # M0/M1 gates + the AT-SPI live gate
./dev/atspi.sh                  # the AT-SPI live gate alone
JOBS=4 ./dev/win.sh             # cross build + test.exe (incl. HostWin32Uia)
```

`dev/atspi.sh` needs `dbus-run-session`, `pkg-config dbus-1` and
`pkg-config atspi-2`; it fails loudly (not silently skips) when any is missing.
It uses a worktree-local `XDG_RUNTIME_DIR` (`.tmp/atspi-runtime`), because
`at-spi-bus-launcher` creates its socket in `$XDG_RUNTIME_DIR/at-spi/`.

## 5. Gotchas (all cost real time)

### 5.1 libdbus

* `dbus_message_iter_open_container()` requires a **NULL** contained signature
  for `STRUCT` and `DICT_ENTRY`; passing `"iiii"`/`"so"` trips an assertion and
  aborts the process (`arguments … were incorrect`).
* `GetState` must return **exactly two** `u32` words; with one word libatspi
  logs "expected 2 values in states array" and reports an **empty** state set.
* `Component.GetExtents` is a struct `(iiii)`, not four out arguments; dbind
  rejects `iiii` with a signature warning.
* `DBUS_SESSION_BUS_ADDRESS` may be unset in a bare shell: `start()` must fail
  cleanly, and the gate must run under `dbus-run-session`.

### 5.2 libatspi / registryd

* `GetApplicationBusAddress` must return `""` unless the app really speaks
  peer-to-peer D-Bus. Returning the accessibility bus address makes libatspi
  open it as a **P2P** connection (no `Hello`), and the daemon then drops every
  call from it (`sender=:not.active.yet`); the client silently sees an empty,
  unnamed tree.
* libatspi asks for `org.a11y.atspi.Cache.GetItems` at `/org/a11y/atspi/cache`
  on the application. Answering with an empty array is the correct way to say
  "no cache, use direct calls"; an error reply is tolerated but logs a warning
  (unknown method is silently ignored).
* Before the client can read the application root it needs the registry to list
  it: an `Embed` reply alone is not enough for `atspi_get_desktop()`; the test
  polls `GetChildCount` on the desktop.
* registryd calls `Properties.Set` (`org.a11y.atspi.Application.Id`) and
  `GetApplicationBusAddress` on the new root *before* the `Embed` reply is
  delivered; the embed wait loop must keep dispatching.
* `at-spi-bus-launcher` prints `dconf-CRITICAL` noise when no user runtime dir
  exists; the gate filters it, and a writable `XDG_RUNTIME_DIR` avoids it.
* The bus address is per session: every `dbus-run-session` gets fresh
  `at-spi-bus-launcher`/`dbus-daemon`/`registryd` processes, which is exactly
  what makes the gate hermetic.

### 5.3 UI Automation

* `UiaReturnRawElementProvider` returns `E_FAIL` (0x80004005) and UIA silently
  serves the **default HWND provider** (window title as `Name`, control type
  `Window`) when the root's `get_HostRawElementProvider` returns `nullptr`.
  Returning `UiaHostProviderFromHwnd(hwnd)` makes the same call return `0x10000`
  and UIA uses the custom fragment tree.
* QueryInterface must answer `IID_IRawElementProviderFragmentRoot` on the root
  node; without it the fragment tree is not traversed at all.
* With the host provider attached, the HWND's non-client area (title bar,
  `UIA_TitleBarControlTypeId` = 50037) appears as a child of the root fragment.
  Walk by name/control type, not by index.
* The snapshot is in logical pixels and UIA wants physical screen pixels: use
  the *host's* `dpiScale()` (WSLg here reports 120 DPI = 1.25), not
  `GetDpiForWindow()` (the host's scale is what `present()` uses).
* `IValueProvider`/`IInvokeProvider` are separate COM interfaces on the same
  object; expose them through `GetPatternProvider` **and** `QueryInterface`
  (`IID_IInvokeProvider`, `IID_IValueProvider`), otherwise
  `GetCurrentPattern` succeeds but returns a null pattern.
* In-process UIA works under WSL interop (`CoInitializeEx(MTA)` +
  `CoCreateInstance(CLSID_CUIAutomation)` + `ElementFromHandle`), so the tests
  are a real client, not a simulation. Keep the test window hidden: `ElementFromHandle`
  works on hidden windows and nothing steals focus.
* Cross-built `.exe`s must link `-static` (missing `libc++.dll` otherwise) and
  need `-luiautomationcore -lole32 -loleaut32 -luuid`; `libuuid.a` provides the
  `IID_*` GUIDs the provider compares against.

## 6. Deviations from the wave contract

* `dev/M3c.md` §7 deferred a second text channel (`value=`) "with the adapters".
  Both adapters still have one text channel, because exposing `value` needs a new
  `View` virtual and brick overrides outside this track's ownership. The
  providers use the mirror text for `Name` and, on text fields, also for `Text`/
  `ValuePattern`; `dumpA11yTree` stays byte-compatible with the accept gate.
* `UIA IsEnabled` and AT-SPI `ENABLED` are always true, mirroring
  `dumpA11yTree`'s fixed `disabled=0`.
* The AT-SPI provider is a D-Bus service on the accessibility bus, not a
  `libatspi`/ATK bridge; it needs no GLib main loop (raw libdbus), and the host
  loop owns the pump.
