// External UI Automation client for the cross-process gate (dev/uia.sh).
//
// The provider is `todo.exe --uia-provider`, a *different process*; this binary
// is deliberately dependency-free (Windows SDK only: no stdwin, no libmol, no
// cxmol code), so the gate cannot accidentally degrade into an in-process call
// like the test.exe assertions do. It finds the provider window by pid
// (EnumWindows + GetWindowThreadProcessId — the HWND is never handed over on the
// command line), walks the UIA tree, subscribes to the focus, property
// (Name/Value/IsEnabled/HasKeyboardFocus), structure and text-changed events,
// writes the edit's value through IValueProvider and reports every channel on
// one line:
//
//   uia-xproc: provider_pid=.. client_pid=.. nodes=.. focus=.. name=.. value=..
//              enabled=.. structure=.. text=..
//
// Exit status: 0 only when the tree walk saw nodes, all six event channels
// fired, the write crossed the process boundary (the provider applied it and
// the readback equals the written text) and the two pids differ.
//
//   uia_client --provider-pid=<pid> [--timeout-ms=12000]
//
// The provider and this client coordinate through two named kernel events
// derived from the provider pid (Local\cxmol-uia-xproc-{go,done}-<pid>): "go"
// tells the provider that the handlers are registered (so no scripted change
// can be missed), "done" lets it exit before its own deadline. This carries no
// data, so a failure to open one of them only costs time, never correctness —
// the gate fails on the counters.

#include <windows.h>

#include <uiautomation.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

namespace {
    // Event callbacks run on UI Automation's threads, so every counter below is
    // touched with interlocked ops only.
    //
    // The focus handler is desktop-wide (AddFocusChangedEventHandler has no
    // element), so in a real session it also sees other applications' focus
    // changes. Only events whose sender belongs to the provider pid count: the
    // gate must not pass because a human moved the mouse, and it must not fail
    // because another window took focus.
    DWORD expectedProviderPid = 0;
    volatile LONG foreignEvents = 0;

    bool tracing();

    int senderPid(IUnknown* unknown) {
        if (unknown == nullptr) {
            return -1;
        }

        IUIAutomationElement* element = nullptr;

        if (unknown->QueryInterface(IID_IUIAutomationElement, reinterpret_cast<void**>(&element)) != S_OK || element == nullptr) {
            return -2;
        }

        int pid = 0;

        element->get_CurrentProcessId(&pid);
        element->Release();

        return pid;
    }

    bool fromProvider(IUnknown* unknown) {
        if (unknown == nullptr) {
            return false;
        }

        IUIAutomationElement* element = nullptr;

        if (unknown->QueryInterface(IID_IUIAutomationElement, reinterpret_cast<void**>(&element)) != S_OK || element == nullptr) {
            return false;
        }

        int pid = 0;
        const bool ok = element->get_CurrentProcessId(&pid) == S_OK && static_cast<DWORD>(pid) == expectedProviderPid;

        element->Release();

        return ok;
    }

    bool tracing() {
        return getenv("CX_UIA_TRACE") != nullptr;
    }

    volatile LONG focusEvents = 0;
    volatile LONG propertyEvents = 0;
    volatile LONG nameEvents = 0;
    volatile LONG valueEvents = 0;
    volatile LONG enabledEvents = 0;
    volatile LONG focusPropertyEvents = 0;
    volatile LONG structureEvents = 0;
    volatile LONG lastStructureType = -1;
    volatile LONG textEvents = 0;

    // One COM object for the four handler interfaces this client subscribes with
    // (focus, property, the dedicated structure handler and the generic
    // automation-event handler). QueryInterface must hand out the matching
    // interface: UIA asks for IID_IUnknown first.
    struct EventRecorder final: public IUIAutomationFocusChangedEventHandler
        , public IUIAutomationPropertyChangedEventHandler
        , public IUIAutomationStructureChangedEventHandler
        , public IUIAutomationEventHandler {
        volatile LONG refs = 1;

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IUIAutomationFocusChangedEventHandler)) {
                *out = static_cast<IUIAutomationFocusChangedEventHandler*>(this);
            } else if (IsEqualIID(iid, IID_IUIAutomationPropertyChangedEventHandler)) {
                *out = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            } else if (IsEqualIID(iid, IID_IUIAutomationStructureChangedEventHandler)) {
                *out = static_cast<IUIAutomationStructureChangedEventHandler*>(this);
            } else if (IsEqualIID(iid, IID_IUIAutomationEventHandler)) {
                *out = static_cast<IUIAutomationEventHandler*>(this);
            } else {
                return E_NOINTERFACE;
            }

            AddRef();

            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return static_cast<ULONG>(InterlockedIncrement(&refs));
        }

        ULONG STDMETHODCALLTYPE Release() override {
            const LONG remaining = InterlockedDecrement(&refs);

            if (remaining == 0) {
                delete this;
            }

            return static_cast<ULONG>(remaining);
        }

        HRESULT STDMETHODCALLTYPE HandleFocusChangedEvent(IUIAutomationElement* sender) override {
            if (!fromProvider(sender)) {
                InterlockedIncrement(&foreignEvents);

                return S_OK;
            }

            InterlockedIncrement(&focusEvents);

            if (tracing()) {
                fprintf(stderr, "uia-client trace: focus sender_pid=%d\n", senderPid(sender));
            }

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement* sender, PROPERTYID propertyId, VARIANT newValue) override {
            (void)newValue;

            if (tracing()) {
                fprintf(stderr, "uia-client trace: property id=%d sender_pid=%d\n", static_cast<int>(propertyId), senderPid(sender));
            }

            if (!fromProvider(sender)) {
                InterlockedIncrement(&foreignEvents);

                return S_OK;
            }

            InterlockedIncrement(&propertyEvents);

            if (propertyId == UIA_NamePropertyId) {
                InterlockedIncrement(&nameEvents);
            } else if (propertyId == UIA_ValueValuePropertyId) {
                InterlockedIncrement(&valueEvents);
            } else if (propertyId == UIA_IsEnabledPropertyId) {
                InterlockedIncrement(&enabledEvents);
            } else if (propertyId == UIA_HasKeyboardFocusPropertyId) {
                InterlockedIncrement(&focusPropertyEvents);
            }

            return S_OK;
        }

        // Generic automation events. Two subscriptions share this handler:
        // UIA_StructureChangedEventId (the route an out-of-process client sees,
        // see docs/ARCH.md §15) and UIA_Text_TextChangedEventId (B22), which has
        // no dedicated handler interface at all.
        HRESULT STDMETHODCALLTYPE HandleAutomationEvent(IUIAutomationElement* sender, EVENTID eventId) override {
            if ((eventId != UIA_StructureChangedEventId && eventId != UIA_Text_TextChangedEventId) || !fromProvider(sender)) {
                return S_OK;
            }

            if (eventId == UIA_Text_TextChangedEventId) {
                if (tracing()) {
                    fprintf(stderr, "uia-client trace: text id=%d sender_pid=%d\n", static_cast<int>(eventId), senderPid(sender));
                }

                InterlockedIncrement(&textEvents);

                return S_OK;
            }

            if (tracing()) {
                fprintf(stderr, "uia-client trace: structure id=%d sender_pid=%d route=automation\n", static_cast<int>(eventId), senderPid(sender));
            }

            InterlockedIncrement(&structureEvents);
            InterlockedExchange(&lastStructureType, static_cast<LONG>(StructureChangeType_ChildAdded));

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement* sender, StructureChangeType changeType, SAFEARRAY* runtimeId) override {
            (void)runtimeId;

            if (tracing()) {
                fprintf(stderr, "uia-client trace: structure type=%d sender_pid=%d route=structure-handler\n", static_cast<int>(changeType), senderPid(sender));
            }

            if (!fromProvider(sender)) {
                InterlockedIncrement(&foreignEvents);

                return S_OK;
            }

            InterlockedIncrement(&structureEvents);
            InterlockedExchange(&lastStructureType, static_cast<LONG>(changeType));

            return S_OK;
        }
    };

    void pumpMessages() {
        MSG message;

        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    struct WindowSearch {
        DWORD pid = 0;
        HWND windows[16] = {};
        int count = 0;
    };

    BOOL CALLBACK collectWindows(HWND window, LPARAM param) {
        auto* search = reinterpret_cast<WindowSearch*>(param);
        DWORD pid = 0;

        GetWindowThreadProcessId(window, &pid);

        if (pid == search->pid && search->count < 16) {
            search->windows[search->count++] = window;
        }

        return TRUE;
    }

    wchar_t const providerTitle[] = L"cxmol uia-xproc";

    // The provider's top-level window, found by pid. A process owns more than
    // one top-level window potential (IME, message-only helpers are not
    // top-level, but a future host could add one), so the title decides first
    // and "has UIA children" is the tie-breaker.
    HWND findProviderWindow(IUIAutomation* automation, DWORD pid) {
        WindowSearch search;

        search.pid = pid;
        EnumWindows(collectWindows, reinterpret_cast<LPARAM>(&search));

        if (search.count == 0) {
            return nullptr;
        }

        HWND fallback = nullptr;

        for (int index = 0; index < search.count; ++index) {
            IUIAutomationElement* element = nullptr;

            if (automation->ElementFromHandle(search.windows[index], &element) != S_OK || element == nullptr) {
                continue;
            }

            BSTR name = nullptr;

            element->get_CurrentName(&name);

            const bool titled = name != nullptr && wcscmp(name, providerTitle) == 0;

            if (name != nullptr) {
                SysFreeString(name);
            }

            if (titled) {
                element->Release();

                return search.windows[index];
            }

            if (fallback == nullptr) {
                fallback = search.windows[index];
            }

            element->Release();
        }

        return fallback;
    }

    // Depth-first walk: counts every element the automation tree exposes and
    // keeps the first edit element (the write target) alive.
    struct TreeWalk {
        IUIAutomationCondition* all = nullptr;
        int nodes = 0;
        int depthLimit = 16;
        IUIAutomationElement* edit = nullptr;

        ~TreeWalk() {
            if (edit != nullptr) {
                edit->Release();
            }
        }

        void visit(IUIAutomationElement* element, int depth) {
            ++nodes;

            int controlType = 0;

            element->get_CurrentControlType(&controlType);

            if (edit == nullptr && controlType == UIA_EditControlTypeId) {
                element->AddRef();
                edit = element;
            }

            if (depth >= depthLimit) {
                return;
            }

            IUIAutomationElementArray* children = nullptr;

            if (element->FindAll(TreeScope_Children, all, &children) != S_OK || children == nullptr) {
                return;
            }

            int count = 0;

            children->get_Length(&count);

            for (int index = 0; index < count; ++index) {
                IUIAutomationElement* child = nullptr;

                if (children->GetElement(index, &child) == S_OK && child != nullptr) {
                    visit(child, depth + 1);
                    child->Release();
                }
            }

            children->Release();
        }
    };

    // ---- B18: the edit's TextPattern, read and driven from this process -----
    //
    // UIA has no SetCaretOffset and no InsertText: a client positions the caret
    // by building a range and calling Select(), which the provider queues for
    // its app thread. These helpers read the document text, the current
    // selection, and compare the provider's selection with a range this client
    // built from the same document.

    IUIAutomationTextPattern* getTextPattern(IUIAutomationElement* element) {
        if (element == nullptr) {
            return nullptr;
        }

        IUnknown* unknown = nullptr;

        if (element->GetCurrentPattern(UIA_TextPatternId, &unknown) != S_OK || unknown == nullptr) {
            return nullptr;
        }

        IUIAutomationTextPattern* pattern = nullptr;

        if (unknown->QueryInterface(IID_IUIAutomationTextPattern, reinterpret_cast<void**>(&pattern)) != S_OK) {
            pattern = nullptr;
        }

        unknown->Release();

        return pattern;
    }

    int documentLength(IUIAutomationTextPattern* pattern) {
        IUIAutomationTextRange* document = nullptr;

        if (pattern == nullptr || pattern->get_DocumentRange(&document) != S_OK || document == nullptr) {
            return -1;
        }

        BSTR text = nullptr;
        int length = -1;

        if (document->GetText(-1, &text) == S_OK && text != nullptr) {
            length = static_cast<int>(wcslen(text));
            SysFreeString(text);
        }

        document->Release();

        return length;
    }

    bool documentTextOf(IUIAutomationTextPattern* pattern, wchar_t* out, size_t capacity) {
        out[0] = L'\0';

        IUIAutomationTextRange* document = nullptr;

        if (pattern == nullptr || pattern->get_DocumentRange(&document) != S_OK || document == nullptr) {
            return false;
        }

        BSTR text = nullptr;
        bool ok = false;

        if (document->GetText(-1, &text) == S_OK && text != nullptr) {
            wcsncpy(out, text, capacity - 1u);
            out[capacity - 1u] = L'\0';
            SysFreeString(text);
            ok = true;
        }

        document->Release();

        return ok;
    }

    // Text of the first (only) selection range. Our provider reports the caret
    // as an empty range, so this is L"" with a collapsed selection.
    bool selectionTextOf(IUIAutomationTextPattern* pattern, wchar_t* out, size_t capacity) {
        out[0] = L'\0';

        IUIAutomationTextRangeArray* selection = nullptr;

        if (pattern == nullptr || pattern->GetSelection(&selection) != S_OK || selection == nullptr) {
            return false;
        }

        bool ok = false;
        int count = 0;
        selection->get_Length(&count);

        if (count >= 1) {
            IUIAutomationTextRange* range = nullptr;

            if (selection->GetElement(0, &range) == S_OK && range != nullptr) {
                BSTR text = nullptr;

                if (range->GetText(-1, &text) == S_OK && text != nullptr) {
                    wcsncpy(out, text, capacity - 1u);
                    out[capacity - 1u] = L'\0';
                    SysFreeString(text);
                    ok = true;
                }

                range->Release();
            }
        }

        selection->Release();

        return ok;
    }

    // A range [start, end) built from the document range, the way a client makes
    // a caret or a selection before calling Select().
    bool makeRange(IUIAutomationTextPattern* pattern, int start, int end, IUIAutomationTextRange** out) {
        *out = nullptr;

        const int length = documentLength(pattern);

        if (length < 0 || start < 0 || end < start || end > length) {
            return false;
        }

        IUIAutomationTextRange* document = nullptr;

        if (pattern->get_DocumentRange(&document) != S_OK || document == nullptr) {
            return false;
        }

        IUIAutomationTextRange* range = nullptr;
        int moved = 0;
        const bool cloned = document->Clone(&range) == S_OK && range != nullptr;

        document->Release();

        if (!cloned) {
            return false;
        }

        range->MoveEndpointByUnit(TextPatternRangeEndpoint_Start, TextUnit_Character, start, &moved);
        range->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Character, end - length, &moved);

        *out = range;

        return true;
    }

    // True when the provider's current selection has exactly [start, end).
    bool selectionEqualsRange(IUIAutomationTextPattern* pattern, int start, int end) {
        IUIAutomationTextRange* expected = nullptr;

        if (!makeRange(pattern, start, end, &expected)) {
            return false;
        }

        IUIAutomationTextRangeArray* selection = nullptr;
        bool same = false;

        if (pattern->GetSelection(&selection) == S_OK && selection != nullptr) {
            int count = 0;
            selection->get_Length(&count);

            if (count >= 1) {
                IUIAutomationTextRange* range = nullptr;

                if (selection->GetElement(0, &range) == S_OK && range != nullptr) {
                    int startCompare = -1;
                    int endCompare = -1;

                    if (range->CompareEndpoints(TextPatternRangeEndpoint_Start, expected, TextPatternRangeEndpoint_Start, &startCompare) == S_OK
                        && range->CompareEndpoints(TextPatternRangeEndpoint_End, expected, TextPatternRangeEndpoint_End, &endCompare) == S_OK) {
                        same = startCompare == 0 && endCompare == 0;
                    }

                    range->Release();
                }
            }

            selection->Release();
        }

        expected->Release();

        return same;
    }

    // Writes stdout once and flushes: the gate parses this line while the
    // provider process is still alive.
    void say(char const* format, ...) {
        va_list args;

        va_start(args, format);
        vprintf(format, args);
        va_end(args);
        fflush(stdout);
    }
}

int main(int argc, char** argv) {
    DWORD providerPid = 0;
    DWORD timeoutMs = 12000;

    for (int index = 1; index < argc; ++index) {
        char const* arg = argv[index];

        if (strncmp(arg, "--provider-pid=", 15) == 0) {
            providerPid = static_cast<DWORD>(strtoul(arg + 15, nullptr, 10));
        } else if (strncmp(arg, "--timeout-ms=", 13) == 0) {
            timeoutMs = static_cast<DWORD>(strtoul(arg + 13, nullptr, 10));
        } else {
            fprintf(stderr, "uia_client: unknown argument '%s' (supported: --provider-pid=<pid>, --timeout-ms=<ms>)\n", arg);

            return 2;
        }
    }

    if (providerPid == 0) {
        fprintf(stderr, "uia_client: --provider-pid=<pid> is required\n");

        return 2;
    }

    const DWORD clientPid = GetCurrentProcessId();

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInitialized = SUCCEEDED(hr);

    if (!comInitialized && hr != RPC_E_CHANGED_MODE) {
        fprintf(stderr, "uia_client: CoInitializeEx failed 0x%08lx\n", static_cast<unsigned long>(hr));

        return 2;
    }

    IUIAutomation* automation = nullptr;

    hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, reinterpret_cast<void**>(&automation));

    if (FAILED(hr) || automation == nullptr) {
        fprintf(stderr, "uia_client: CoCreateInstance(CLSID_CUIAutomation) failed 0x%08lx\n", static_cast<unsigned long>(hr));

        return 2;
    }

    HWND window = findProviderWindow(automation, providerPid);
    IUIAutomationElement* root = nullptr;

    if (window == nullptr || automation->ElementFromHandle(window, &root) != S_OK || root == nullptr) {
        fprintf(stderr, "uia_client: no UIA window for pid %lu (EnumWindows/ElementFromHandle failed)\n", static_cast<unsigned long>(providerPid));
        automation->Release();

        return 2;
    }

    BSTR rootName = nullptr;

    root->get_CurrentName(&rootName);
    say("uia-client: attached provider_pid=%lu client_pid=%lu hwnd=%p name=\"%ls\"\n", static_cast<unsigned long>(providerPid), static_cast<unsigned long>(clientPid), static_cast<void*>(window), rootName != nullptr ? rootName : L"");

    if (rootName != nullptr) {
        SysFreeString(rootName);
    }

    fflush(stdout);

    // The tree: everything the provider publishes, reached through UIA only.
    IUIAutomationCondition* all = nullptr;

    if (automation->CreateTrueCondition(&all) != S_OK || all == nullptr) {
        fprintf(stderr, "uia_client: CreateTrueCondition failed\n");
        root->Release();
        automation->Release();

        return 2;
    }

    TreeWalk walk;

    walk.all = all;
    walk.visit(root, 0);

    say("uia-client: tree nodes=%d edit=%s\n", walk.nodes, walk.edit != nullptr ? "found" : "missing");

    // Handlers before the provider is allowed to change anything.
    expectedProviderPid = providerPid;

    auto* recorder = new EventRecorder();
    bool registered = automation->AddFocusChangedEventHandler(nullptr, recorder) == S_OK;

    SAFEARRAY* watched = SafeArrayCreateVector(VT_I4, 0, 4);
    PROPERTYID watchedProperties[4] = {
        UIA_NamePropertyId,
        UIA_ValueValuePropertyId,
        UIA_IsEnabledPropertyId,
        UIA_HasKeyboardFocusPropertyId,
    };

    if (watched != nullptr) {
        for (LONG index = 0; index < 4; ++index) {
            SafeArrayPutElement(watched, &index, &watchedProperties[index]);
        }

        registered = registered && automation->AddPropertyChangedEventHandler(root, TreeScope_Subtree, nullptr, recorder, watched) == S_OK;
        SafeArrayDestroy(watched);
    } else {
        registered = false;
    }

    // Both structure subscriptions: the dedicated handler (in-process clients
    // see it) and the generic automation-event id, which is the one an
    // out-of-process client receives (docs/ARCH.md §15). Text changes have no
    // dedicated handler at all (B22), so they arrive on the same generic route;
    // the provider raises UIA_Text_TextChangedEventId after the client's write.
    registered = registered && automation->AddStructureChangedEventHandler(root, TreeScope_Subtree, nullptr, recorder) == S_OK;
    registered = registered && automation->AddAutomationEventHandler(UIA_StructureChangedEventId, root, TreeScope_Subtree, nullptr, recorder) == S_OK;
    registered = registered && automation->AddAutomationEventHandler(UIA_Text_TextChangedEventId, root, TreeScope_Subtree, nullptr, recorder) == S_OK;

    if (!registered) {
        fprintf(stderr, "uia_client: could not register the event handlers\n");
        static_cast<IUIAutomationFocusChangedEventHandler*>(recorder)->Release();
        all->Release();
        root->Release();
        automation->Release();

        return 2;
    }

    // Named events derived from the provider pid; both sides create the same
    // two objects, so either order of startup works.
    wchar_t goName[64] = {};
    wchar_t doneName[64] = {};

    swprintf(goName, 64, L"Local\\cxmol-uia-xproc-go-%lu", static_cast<unsigned long>(providerPid));
    swprintf(doneName, 64, L"Local\\cxmol-uia-xproc-done-%lu", static_cast<unsigned long>(providerPid));

    HANDLE goEvent = CreateEventW(nullptr, TRUE, FALSE, goName);
    HANDLE doneEvent = CreateEventW(nullptr, TRUE, FALSE, doneName);

    if (goEvent != nullptr) {
        SetEvent(goEvent);
    }

    // The client's own write: IValueProvider::SetValue across the process
    // boundary. The provider queues it, applies it on its app thread and
    // republishes; the resulting ValueValue property event is the assertion.
    wchar_t const written[] = L"hello from client";

    bool wrote = false;
    bool readBackOk = false;
    wchar_t readBack[64] = {};

    // B18: TextPattern readback plus a client-driven selection and caret. The
    // provider has no other write for either (UIA has no SetCaretOffset).
    bool textDocumentOk = false;
    bool textSelectRequested = false;
    bool textSelectionOk = false;
    bool textCaretRequested = false;
    bool textCaretOk = false;
    wchar_t documentText[128] = {};
    wchar_t selectionReadback[64] = {};
    wchar_t caretReadback[64] = {};

    const DWORD started = GetTickCount();
    DWORD lastWriteAttempt = 0;

    for (;;) {
        pumpMessages();

        if (!wrote && walk.edit != nullptr && GetTickCount() - lastWriteAttempt >= 100) {
            lastWriteAttempt = GetTickCount();

            IUnknown* patternUnknown = nullptr;

            if (walk.edit->GetCurrentPattern(UIA_ValuePatternId, &patternUnknown) == S_OK && patternUnknown != nullptr) {
                IUIAutomationValuePattern* valuePattern = nullptr;

                if (patternUnknown->QueryInterface(IID_IUIAutomationValuePattern, reinterpret_cast<void**>(&valuePattern)) == S_OK && valuePattern != nullptr) {
                    wrote = valuePattern->SetValue(const_cast<BSTR>(written)) == S_OK;
                    valuePattern->Release();
                }

                patternUnknown->Release();
            }
        }

        if (wrote && !readBackOk && InterlockedCompareExchange(&valueEvents, 0, 0) > 0) {
            IUnknown* patternUnknown = nullptr;

            if (walk.edit->GetCurrentPattern(UIA_ValuePatternId, &patternUnknown) == S_OK && patternUnknown != nullptr) {
                IUIAutomationValuePattern* valuePattern = nullptr;

                if (patternUnknown->QueryInterface(IID_IUIAutomationValuePattern, reinterpret_cast<void**>(&valuePattern)) == S_OK && valuePattern != nullptr) {
                    BSTR current = nullptr;

                    if (valuePattern->get_CurrentValue(&current) == S_OK && current != nullptr) {
                        wcsncpy(readBack, current, 63);
                        readBackOk = wcscmp(readBack, written) == 0;
                        SysFreeString(current);
                    }

                    valuePattern->Release();
                }

                patternUnknown->Release();
            }
        }

        // The value write landed: read the document through the TextPattern and
        // then position a selection and a caret from this process. Each Select()
        // is queued by the provider and applied on its app thread.
        if (readBackOk && !textDocumentOk) {
            IUIAutomationTextPattern* pattern = getTextPattern(walk.edit);

            if (pattern != nullptr) {
                textDocumentOk = documentTextOf(pattern, documentText, 128) && wcscmp(documentText, written) == 0;
                pattern->Release();
            }
        }

        if (textDocumentOk && !textSelectRequested) {
            IUIAutomationTextPattern* pattern = getTextPattern(walk.edit);

            if (pattern != nullptr) {
                IUIAutomationTextRange* range = nullptr;

                if (makeRange(pattern, 0, 5, &range)) {
                    range->Select();
                    range->Release();
                    textSelectRequested = true;
                }

                pattern->Release();
            }
        }

        if (textSelectRequested && !textSelectionOk) {
            IUIAutomationTextPattern* pattern = getTextPattern(walk.edit);

            if (pattern != nullptr) {
                textSelectionOk = selectionTextOf(pattern, selectionReadback, 64)
                    && wcscmp(selectionReadback, L"hello") == 0;
                pattern->Release();
            }
        }

        if (textSelectionOk && !textCaretRequested) {
            IUIAutomationTextPattern* pattern = getTextPattern(walk.edit);

            if (pattern != nullptr) {
                IUIAutomationTextRange* caret = nullptr;

                if (makeRange(pattern, 4, 4, &caret)) {
                    caret->Select();
                    caret->Release();
                    textCaretRequested = true;
                }

                pattern->Release();
            }
        }

        if (textCaretRequested && !textCaretOk) {
            IUIAutomationTextPattern* pattern = getTextPattern(walk.edit);

            if (pattern != nullptr) {
                textCaretOk = selectionTextOf(pattern, caretReadback, 64)
                    && caretReadback[0] == L'\0'
                    && selectionEqualsRange(pattern, 4, 4);
                pattern->Release();
            }
        }

        const bool complete = wrote && readBackOk
            && InterlockedCompareExchange(&focusEvents, 0, 0) > 0
            && InterlockedCompareExchange(&nameEvents, 0, 0) > 0
            && InterlockedCompareExchange(&valueEvents, 0, 0) > 0
            && InterlockedCompareExchange(&enabledEvents, 0, 0) > 0
            && InterlockedCompareExchange(&structureEvents, 0, 0) > 0
            && InterlockedCompareExchange(&textEvents, 0, 0) > 0
            && textDocumentOk && textSelectionOk && textCaretOk;

        if (complete) {
            break;
        }

        if (GetTickCount() - started >= timeoutMs) {
            break;
        }

        Sleep(5);
    }

    const LONG focus = InterlockedCompareExchange(&focusEvents, 0, 0);
    const LONG name = InterlockedCompareExchange(&nameEvents, 0, 0);
    const LONG value = InterlockedCompareExchange(&valueEvents, 0, 0);
    const LONG enabled = InterlockedCompareExchange(&enabledEvents, 0, 0);
    const LONG structure = InterlockedCompareExchange(&structureEvents, 0, 0);
    const LONG text = InterlockedCompareExchange(&textEvents, 0, 0);

    if (doneEvent != nullptr) {
        SetEvent(doneEvent);
    }

    say(
        "uia-xproc: provider_pid=%lu client_pid=%lu nodes=%d focus=%ld name=%ld value=%ld enabled=%ld structure=%ld "
        "text=%ld document=%d selection=%d caret=%d selection_text=\"%ls\" document_text=\"%ls\"\n",
        static_cast<unsigned long>(providerPid),
        static_cast<unsigned long>(clientPid),
        walk.nodes,
        long(focus),
        long(name),
        long(value),
        long(enabled),
        long(structure),
        long(text),
        textDocumentOk ? 1 : 0,
        textSelectionOk ? 1 : 0,
        textCaretOk ? 1 : 0,
        selectionReadback,
        documentText
    );

    const bool ok = providerPid != clientPid
        && walk.nodes > 1
        && focus > 0
        && name > 0
        && value > 0
        && enabled > 0
        && structure > 0
        && text > 0
        && wrote
        && readBackOk
        && textDocumentOk
        && textSelectionOk
        && textCaretOk;

    if (!ok) {
        fprintf(
            stderr,
            "uia_client: incomplete (wrote=%d readback=\"%ls\" readback_ok=%d structure_type=%ld text_events=%ld property_events=%ld focus_property=%ld foreign_events=%ld document=%d selection=%d caret=%d caret_readback=\"%ls\")\n",
            wrote ? 1 : 0,
            readBack,
            readBackOk ? 1 : 0,
            long(InterlockedCompareExchange(&lastStructureType, 0, 0)),
            long(InterlockedCompareExchange(&textEvents, 0, 0)),
            long(InterlockedCompareExchange(&propertyEvents, 0, 0)),
            long(InterlockedCompareExchange(&focusPropertyEvents, 0, 0)),
            long(InterlockedCompareExchange(&foreignEvents, 0, 0)),
            textDocumentOk ? 1 : 0,
            textSelectionOk ? 1 : 0,
            textCaretOk ? 1 : 0,
            caretReadback
        );
    }

    if (goEvent != nullptr) {
        CloseHandle(goEvent);
    }

    if (doneEvent != nullptr) {
        CloseHandle(doneEvent);
    }

    automation->RemoveAllEventHandlers();
    static_cast<IUIAutomationFocusChangedEventHandler*>(recorder)->Release();
    all->Release();
    root->Release();
    automation->Release();

    if (comInitialized) {
        CoUninitialize();
    }

    return ok ? 0 : 1;
}
