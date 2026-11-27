# M5b contract — accessibility v2: value/state channels, writable actions, live events

Status: the M3/M4d limitations that mattered to a screen reader are closed on
both providers. Name and value are separate channels, enabled comes from the
real tree, writes go through the view model in one frame, and both platforms
emit live events to real clients (libatspi on Linux, an in-process UI Automation
client on Windows). This document records the new API, the event flow, what the
gates prove live, and the traps that cost time.

Track owner: accessibility v2. Ownership: `mol/a11y/**`,
`mol/host/win32_uia.*`, the UIA hooks in `mol/host/win32.*`, the `View`/brick
a11y virtuals, the a11y modes in `app/todo/main.cpp`, and `dev/atspi.sh` /
`dev/win.sh` (append-only).

## 1. New API

### 1.1 View virtuals (`mol/view/view.h`)

| virtual | default | meaning |
| --- | --- | --- |
| `a11yName(stl::Buffer&) const` | empty | stable accessible name (button label, page title, label text, entry hint). Replaces M3's single-channel `a11yText`; all in-repo users were renamed. |
| `a11yValue(stl::Buffer&) const` | empty | mutable value channel (an entry's text). Never called "name". |
| `a11yEnabled() const noexcept` | `true` | interaction state; `Button` returns `!Disabled()`. |
| `a11ySetValue(stl::StringView)` | `false` | writable value hook; `String` calls its own `setValue()`, so the write is an ordinary one-frame property change. Returns true when it changed something. |

Brick mapping: `Button` label → name, `Label` text → name, `Page` title → name,
`String` hint → name and value → value, `ListRow` → name from its first label
child (name from contents). Containers keep both channels empty.

### 1.2 Mirror and snapshot

`dumpA11yTree` now prints the M3c shape with both channels and a real flag:

```
role "name" value="value" bounds=x,y,w,h focused=0|1 disabled=0|1 children=n
```

The `todo --a11y` gate still only compares runs to each other, so the format
change is safe; `mol/a11y/a11y_ut.cpp` pins the new shape.

`A11ySnapshot` carries `nameOffset/nameLength`, `valueOffset/valueLength` (both
slices of one 16 KiB arena) and `enabled` per node, plus `valueOf(index)`. The
walk reads `a11yName`/`a11yValue`/`a11yEnabled`, still allocation-free after the
first call.

### 1.3 Platform-free event diff (`mol/a11y/events.h`)

`diffA11ySnapshots(before, after, A11yEventList&)` turns two snapshots into a
deterministic event list, matched by `View const*` identity (indices shift on
tree edits): `FocusLost/Gained`, `NameChanged`, `ValueChanged`,
`TextInserted/Deleted` (character offset and length; the text is a suffix of the
after/before value), `EnabledChanged/DisabledChanged`, `ChildAdded/Removed`
(parent + slot + added child index). Capacity 256; overflow is flagged, never
silent. Both adapters translate this list, so the diff is unit-tested once
(`events_ut.cpp`) without a bus or a window.

## 2. AT-SPI2 provider (`mol/a11y/atspi.{h,cpp}`)

### 2.1 Writable interfaces

* `org.a11y.atspi.EditableText` on text fields: `SetTextContents(s) -> b` is
  implemented; `GetTextContents` returns the value; `InsertText`/`DeleteText`/
  `CopyText`/`CutText`/`PasteText` return `false` (no caret/selection model to
  apply them through). `Text` now serves the value channel, so typing no longer
  changes `Accessible.Name`.
* `Component.GrabFocus -> b`: queues the view and answers true only when the
  node is focusable and enabled; the app performs `View::focus()`.
* `GetState` drops `ENABLED`/`SENSITIVE` (and `FOCUSABLE` for disabled
  controls) from the real `enabled` flag; `SHOWING`/`VISIBLE` stay so a reader
  can announce a disabled control.

Threading stays the M4d shape: the D-Bus thread only queues
`pendingAction`/`pendingFocus`/`pendingEdit` (`takeAction`, `takeFocus`,
`takeEdit`); the app validates the `View*` against its live tree and applies the
change on its own loop. Writes are coalescing, latest-wins, with a 1 KiB
UTF-8 text slot truncated on a code point boundary.

### 2.2 Event emission

The provider broadcasts `org.a11y.atspi.Event.Object` signals from its own
connection on each node path, using the classic signature `(siiv(so))`:
detail string, int32, int32, variant payload, source accessible reference.
libatspi accepts `siiv(so)` and the newer `siiva{sv}`; we send the former.

| signal (D-Bus member) | detail (arg0) | args | payload |
| --- | --- | --- | --- |
| `StateChanged` | `focused` / `enabled` | 1/0, 0 | empty string |
| `PropertyChange` | `accessible-name` / `accessible-value` | 0, 0 | new string |
| `TextChanged` | `insert` / `delete` | char offset, char length | inserted/deleted text |
| `ChildrenChanged` | `add` / `remove` | child slot, 0 | `(so)` child ref / null ref |

`publish(root)` builds the next snapshot, diffs it against the previous one,
swaps the served snapshot and only then emits the events, so a client that
resolves an event path immediately sees the new tree. The first publish is a
baseline and emits nothing. Signal sends are **queue-only** (no
`dbus_connection_flush` on the app thread); the dispatcher's next
`dbus_connection_read_write()` writes them.

No registry call is needed to emit: the client's
`atspi_event_listener_register*` adds its own `dbus_bus_add_match` rules
(`interface`, `member`, `arg0`/`arg0path`) and tells registryd it is listening;
registryd does not forward application events. Registering with the application
root (`atspi_event_listener_register_with_app`) adds `sender='<app unique
name>'`, which also filters out registryd's own `ChildrenChanged` signals.

### 2.3 What the live gate proves (`dev/atspi.sh`, `todo --atspi`)

`todo --atspi` still builds the real todo scene, registers a real libatspi
event listener with the application root, and then:

1. `Component.GrabFocus` on the entry queues focus; the app focuses it; the
   client receives `StateChanged/focused` (detail 1) and a fresh `GetState`
   reports `ATSPI_STATE_FOCUSED`.
2. Typing goes through the model and produces `TextChanged/insert`.
3. `EditableText.SetTextContents("buy milk")` writes through
   `View::a11ySetValue` -> `String::setValue` in **one frame**
   (`write_frames=1`); the app value, the `Text` interface and a fresh read all
   show it, and `PropertyChange/accessible-value` plus `TextChanged` arrive.
4. `Action.DoAction` on `Add` adds the row; the virtualized list grows its pool
   from zero children to one, so the client receives `ChildrenChanged/add`, and
   the walked tree has the list item and label named `buy milk`.
5. Disabling/`re-enabling` the button in the app emits `StateChanged/enabled`
   0/1 and a fresh `GetState` drops/restores `ATSPI_STATE_ENABLED`.
6. Changing the page title emits `PropertyChange/accessible-name` with the new
   string (the added row was a new subtree, so its label cannot prove the
   name-change path for an existing node).

The gate summary is one deterministic line:

```
todo atspi ok app="cxmol todo" nodes=8 role=application frame="Todos" button="Add" extents=16,86,968,35 focused=entry name="What needs doing?" text="buy milk" chars=8 rows=1 action=click write_frames=1 events=focus,name,value,text,children,enabled
```

`dev/atspi.sh` requires `write_frames=1` and every `events=` token, runs under a
private `dbus-run-session` with a worktree-local `XDG_RUNTIME_DIR`, and has a
10 s hang detector (a real run is 0.3–1.0 s).

## 3. UI Automation provider (`mol/host/win32_uia.{h,cpp}`)

### 3.1 Writable paths

* `IValueProvider::SetValue(LPCWSTR)` queues a UTF-8 copy of the write and
  returns `S_OK`; `get_Value`/`UIA_ValueValuePropertyId` serve `a11yValue`, and
  `get_IsReadOnly`/`UIA_ValueIsReadOnlyPropertyId` report false for text fields.
* `IRawElementProviderFragment::SetFocus` queues the node (focusable, enabled)
  and returns `S_OK`; the app calls `View::focus()`.
* `Invoke`/`SetValue` refuse disabled nodes. `IsKeyboardFocusable` follows the
  enabled flag.
* `Win32Host::takeUiaFocus(View const*&)` and
  `takeUiaEdit(View const*&, stl::Buffer&)` are the app-side drains; both keep
  the "provider queues, app validates and applies" rule and never touch the
  live tree from a UIA thread.

### 3.2 Events

`publishUia` builds the next snapshot, diffs it (same `mol/a11y/events`
records), swaps it under the provider mutex, then raises **outside** the lock:

| diff event | UIA call |
| --- | --- |
| focus gained | `UiaRaiseAutomationEvent(provider, UIA_AutomationFocusChangedEventId)` + `HasKeyboardFocus` property |
| focus lost | `HasKeyboardFocus` property |
| name/value changed | `UiaRaiseAutomationPropertyChangedEvent(provider, UIA_NamePropertyId/UIA_ValueValuePropertyId, old, new)` |
| enabled/disabled | `UiaRaiseAutomationPropertyChangedEvent(..., UIA_IsEnabledPropertyId, ...)` |
| text edit | `UiaRaiseAutomationEvent(provider, UIA_Text_TextChangedEventId)` |
| child added/removed | `UiaRaiseStructureChangedEvent(parent, StructureChangeType_ChildAdded/ChildRemoved, nullptr, 0)` |

The structure event deliberately passes a null runtime id: passing the added
child's `{UiaAppendRuntimeId, index+1}` was accepted (`HRESULT 0`) but the
client handler never fired in this environment; a null id fired reliably. The
client can re-walk the tree from the sender; `GetRuntimeId` still gives stable
ids per node.

### 3.3 What the in-process client test proves (`win32_ut.cpp`)

`UiaClientReceivesEventsAndWrites` is a real UIA client in `test.exe`:
`CoCreateInstance(CLSID_CUIAutomation)`, `ElementFromHandle`, then
`AddFocusChangedEventHandler`, `AddPropertyChangedEventHandler`
(Name/ValueValue/IsEnabled/HasKeyboardFocus) and
`AddStructureChangedEventHandler` on the root with `TreeScope_Subtree`. One COM
object implements all three handler interfaces and counts callbacks. Scripted
changes then assert:

1. app focus + republish → focus callback and `HasKeyboardFocus` property;
2. `setLabel` on an existing button → `UIA_NamePropertyId` property callback;
3. `IUIAutomationValuePattern::SetValue(L"hello")` → queued edit, app applies it
   through `a11ySetValue`, a fresh element reads `CurrentValue == L"hello"`, and
   `UIA_ValueValuePropertyId` fires; `CurrentIsReadOnly` is false;
4. adding a view child → `StructureChangeType_ChildAdded` callback;
5. `IUIAutomationElement::SetFocus()` → queued focus (the call is marshalled
   asynchronously: the test polls `takeUiaFocus`), `scene.add.focused()` and a
   focus callback;
6. disabling the button → `UIA_IsEnabledPropertyId` callback and a fresh
   element reads `CurrentIsEnabled == FALSE`.

The provider also raises `UIA_Text_TextChangedEventId` on value edits, but the
client test does not yet subscribe to that event id; the value write is asserted
through the property event and a fresh `ValuePattern` read.

It prints one line and `dev/win.sh` requires `live=1`:

```
win32uia: events live=1 focus=5 name=1 value=1 enabled=1 structure=1
```

If the live client cannot attach the test prints `live=0 reason=...` and the
gate fails; there is no silent fallback for the event path (the property/pattern
fallback tests from M4d still exist for the non-event surface).

## 4. What a client can observe now

| observable | AT-SPI2 | UIA |
| --- | --- | --- |
| name | `Accessible.Name` (+ `PropertyChange/accessible-name`) | `Name` (+ property event) |
| value | `Text`/`EditableText` content, `PropertyChange/accessible-value` | `ValuePattern`/`ValueValue` (+ property event) |
| focus | `GetState` `FOCUSED`, `StateChanged/focused` | `HasKeyboardFocus`, focus event |
| enabled | `GetState` `ENABLED`/`SENSITIVE`, `StateChanged/enabled` | `IsEnabled` (+ property event) |
| edit | `EditableText.SetTextContents`, `TextChanged` | `IValueProvider::SetValue`, `Text_TextChanged` |
| focus action | `Component.GrabFocus` | `IRawElementProviderFragment::SetFocus` |
| structure | `ChildrenChanged` when a view child list changes | `StructureChanged` when a view child list changes |

## 5. Limitations (honest)

* AT-SPI `Cache.GetItems` is still empty: no `Cache.AddAccessible`/
  `RemoveAccessible`, so libatspi falls back to direct calls. Events carry no
  property dictionary (`siiva{sv}` form); clients read properties directly.
* `EditableText.InsertText`/`DeleteText`/selection/caret and `SetCaretOffset`
  still return false: the mirror has no caret or selection model. Only a whole
  value can be written. Text edits are reported as insert/delete spans derived
  from the common prefix, and a replacement emits a delete then an insert.
* AT-SPI structure events only follow the **view** child list. The virtualized
  `List` keeps a pooled row per visible slot, so scrolling/rebinding a row is a
  property change, not a structure change; the first item grows the pool from
  zero children (live-proven) and a resize can grow it further.
* UIA structure events carry a null runtime id (see §3.2); the sender is the
  parent, so clients must re-walk.
* UIA events and the `SetFocus`/`SetValue` provider calls are delivered on UIA
  threads and may be asynchronous; an app must drain its queues and pump
  messages. The focus/property/structure event path is verified in-process only
  (no Inspect.exe/Narrator cross-process run), like M4d; the text-changed event
  id is raised but not asserted by the client test.
* `enabled` still has one source: `Button::Disabled()`. Other bricks have no
  disabled property, so they report enabled.
* Screen and window coordinates are still identical, `GetApplicationBusAddress`
  still returns `""`, and only at-spi2-core 2.56 was tested.
* `a11yText` was renamed to `a11yName` (the M3c contract name); this is a
  source-breaking rename inside the tree, and every in-repo user was updated.

## 6. Gotchas (all cost real time)

### 6.1 libdbus / signals

* `dbus_connection_flush()` on the **app thread** is a trap with a same-process
  client: one signal flush blocked for **3.1 s** (measured; other flushes
  0.1–4.6 s) while the accessibility bus delivered previous events. Queue with
  `dbus_connection_send()` only and let the dispatcher's
  `dbus_connection_read_write()` write; publish went from seconds to
  microseconds and the gate from ~10 s (timeout) to ~0.4 s.
* Never emit while holding the snapshot mutex: the dispatcher may be inside a
  method call that needs it. Build/diff/swap under the lock, emit after it.
* The event member names are `StateChanged`, `PropertyChange`, `TextChanged`,
  `ChildrenChanged` (not `PropertyChanged`), and the detail is the **lowercase**
  first argument (`focused`, `accessible-name`, `insert`, `add`). libatspi's
  match rules use `arg0` exactly, so casing matters.
* libatspi 2.56 accepts `siiv(so)` and `siiva{sv}`; anything else logs "Got
  invalid signature" and drops the event. `GetState` still needs exactly two
  u32 words (M4d gotcha, unchanged).
* libatspi's event delivery runs on its dbus-glib **default GMainContext**. A
  test without a main loop must iterate `g_main_context_iteration(nullptr,
  FALSE)` until the callback fires (the gate polls with a bounded wait).
* Register listeners before changing anything; `atspi_event_listener_register_
  with_app` both adds the match rules and tells registryd, and registryd does
  not forward events by itself.
* Keep `XDG_RUNTIME_DIR` writable and per-session: `at-spi-bus-launcher` puts the
  a11y socket under it. `dbus-run-session` per gate keeps the state hermetic.

### 6.2 UI Automation

* Event registration argument order is `(element, scope, cacheRequest, handler,
  propertyArray)` for property/structure and `(cacheRequest, handler)` for
  focus. The VS/learn docs and headers disagree in places; the mingw header is
  authoritative here.
* UIA may call provider methods (`SetFocus`, `SetValue`) on a UIA thread and
  deliver events on a worker thread: counters must be atomic and the app must
  poll its queues and pump messages. `SetFocus` in particular first re-focuses
  the current element, so the focus slot must be **latest-wins**, not
  first-wins, or the real target is dropped.
* `UiaRaiseStructureChangedEvent` returns `S_OK` even when no client handler
  fires; a null runtime id fired reliably where the added child's id did not.
* Property handlers only receive the property ids registered in the SAFEARRAY
  (`HasKeyboardFocus` is a separate id, easy to forget).
* Raise events **outside** the snapshot mutex; in-process UIA may re-enter the
  provider while raising.
* Everything from M4d still applies: `get_HostRawElementProvider`, answering
  `IID_IRawElementProviderFragmentRoot`, screen = client origin + logical rect ×
  host DPI scale, `-static` linking, COM initialized in the test process.
* `SetFocus` only queues app state: the focus event comes from the next snapshot
  diff, so the client test (and an app) must `publishUia()` after applying the
  focus change. A test that calls `focus()` without publishing never sees the
  event; this was the one bug found by re-running the gate after the track
  reported done.

## 7. Gate commands and results

```
JOBS=4 ./dev/build.sh    # native build + suite: OK: 354 (after the wave-5 merge)
./dev/accept.sh          # M0/M1 accepted, 3x deterministic, AT-SPI live gate green
./dev/atspi.sh           # summary above, write_frames=1, all six event channels
JOBS=4 ./dev/win.sh      # Windows gate passed; test.exe OK: 333, win32uia events live=1
```

A full `dev/atspi.sh` run takes 0.3–1.0 s (10 s hang detector); `dev/win.sh`
also runs the M5a GL idle/shot gates and the DirectWrite captures.
