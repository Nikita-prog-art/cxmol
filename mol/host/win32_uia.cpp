// UI Automation provider for the Win32 host window.
//
// The provider serves one published snapshot (mol/a11y/snapshot.h) of the
// arranged view tree: an IRawElementProviderSimple/Fragment/FragmentRoot tree
// mirroring the View tree, IInvokeProvider on buttons and IValueProvider on text
// fields. WM_GETOBJECT/UiaRootObjectId is answered with
// UiaReturnRawElementProvider (see win32.cpp).
//
// Facts this file encodes, all learned against Windows 10 through WSL interop
// (docs/ARCH.md section 15 records them):
//
//   * the root provider MUST return UiaHostProviderFromHwnd() from
//     get_HostRawElementProvider; with a null host provider
//     UiaReturnRawElementProvider fails with E_FAIL and UIA falls back to the
//     default HWND provider (the window title and Window control type leak in);
//   * with the host provider attached, the non-client chrome (the title bar)
//     appears as one extra child of the root fragment. Clients therefore walk by
//     name/control type, not by child index;
//   * QueryInterface must answer IID_IRawElementProviderFragmentRoot on the root
//     node, otherwise the fragment tree is not traversed at all;
//   * the snapshot is copied, so UIA calls (which arrive on a UIA thread) never
//     read the live View tree. Invoke only queues a view pointer; the app thread
//     drains it through Win32Host::takeUiaAction().

#include <mol/host/win32_uia.h>

#if defined(_WIN32) && __has_include(<uiautomation.h>) && __has_include(<uiautomationcore.h>)

    #include <windows.h>

    #include <ole2.h>
    #include <oleauto.h>
    #include <uiautomation.h>

    #include <mol/a11y/events.h>
    #include <mol/a11y/snapshot.h>

    #include <std/lib/buffer.h>

    #include <atomic>
    #include <mutex>
    #include <new>

    #include <stdio.h>
    #include <string.h>

namespace cx {
    namespace {
        // Wide-string helpers: the mirror stores UTF-8, UI Automation wants BSTR.
        BSTR bstrFromUtf8(stl::StringView text) noexcept {
            if (text.length() == 0u) {
                return SysAllocString(L"");
            }

            wchar_t wide[1024];
            const int length = MultiByteToWideChar(
                CP_UTF8,
                0,
                reinterpret_cast<const char*>(text.data()),
                static_cast<int>(text.length()),
                wide,
                static_cast<int>(sizeof(wide) / sizeof(wide[0]))
            );

            if (length <= 0) {
                return SysAllocString(L"");
            }

            return SysAllocStringLen(wide, static_cast<UINT>(length));
        }

        BSTR bstrFromAscii(char const* text) noexcept {
            wchar_t wide[128];
            size_t length = 0;

            while (text[length] != '\0' && length + 1u < sizeof(wide) / sizeof(wide[0])) {
                wide[length] = static_cast<wchar_t>(static_cast<unsigned char>(text[length]));
                ++length;
            }

            return SysAllocStringLen(wide, static_cast<UINT>(length));
        }

        // ---- UTF-16 offsets over the snapshot's UTF-8 value -----------------
        //
        // UI Automation's TextPattern addresses text in UTF-16 code units, while
        // the snapshot stores the UTF-8 bytes String edits in. These helpers are
        // the only conversion point; a surrogate pair counts as two units and
        // an offset inside it clamps to the code point start.

        u32 codePointAt(stl::StringView text, u32 index) noexcept {
            const u32 length = static_cast<u32>(text.length());
            const u32 want = sequenceLength(text.data(), length, index);

            if (want == 0u) {
                return 0u;
            }

            const u8 lead = text.data()[index];

            if (want == 1u) {
                return lead;
            }

            u32 value = lead & (0xFFu >> (want + 1u));

            for (u32 i = 1u; i < want; ++i) {
                value = (value << 6u) | (text.data()[index + i] & 0x3Fu);
            }

            return value;
        }

        u32 utf16UnitsOfCodePoint(u32 codePoint) noexcept {
            return codePoint > 0xFFFFu ? 2u : 1u;
        }

        u32 utf16LengthOf(stl::StringView text) noexcept {
            const u32 length = static_cast<u32>(text.length());
            u32 units = 0;

            for (u32 index = 0; index < length;) {
                units += utf16UnitsOfCodePoint(codePointAt(text, index));
                index += sequenceLength(text.data(), length, index);
            }

            return units;
        }

        u32 utf16OffsetOfByte(stl::StringView text, u32 byte) noexcept {
            const u32 limit = byte > text.length() ? static_cast<u32>(text.length()) : byte;
            u32 units = 0;

            for (u32 index = 0; index < limit;) {
                units += utf16UnitsOfCodePoint(codePointAt(text, index));
                index += sequenceLength(text.data(), static_cast<u32>(text.length()), index);
            }

            return units;
        }

        u32 byteOffsetOfUtf16(stl::StringView text, u32 unit) noexcept {
            const u32 length = static_cast<u32>(text.length());
            u32 units = 0;
            u32 index = 0;

            while (index < length) {
                const u32 unitsOfChar = utf16UnitsOfCodePoint(codePointAt(text, index));

                if (units + unitsOfChar > unit) {
                    return index;
                }

                units += unitsOfChar;
                index += sequenceLength(text.data(), length, index);
            }

            return length;
        }

        // AT-SPI and UIA agree on the role vocabulary; this is the UIA mapping.
        long controlTypeOf(A11yRole role) noexcept {
            switch (role) {
                case A11yRole::Page:
                case A11yRole::Scroll:
                case A11yRole::Row:
                case A11yRole::Unknown:
                    return UIA_PaneControlTypeId;
                case A11yRole::Button:
                    return UIA_ButtonControlTypeId;
                case A11yRole::TextField:
                    return UIA_EditControlTypeId;
                case A11yRole::Text:
                    return UIA_TextControlTypeId;
                case A11yRole::List:
                    return UIA_ListControlTypeId;
                case A11yRole::ListItem:
                    return UIA_ListItemControlTypeId;
                default:
                    return UIA_CustomControlTypeId;
            }
        }

        char const* classNameOf(A11yRole role) noexcept {
            switch (role) {
                case A11yRole::Page:
                    return "cxmol.page";
                case A11yRole::Button:
                    return "cxmol.button";
                case A11yRole::TextField:
                    return "cxmol.textfield";
                case A11yRole::Text:
                    return "cxmol.label";
                case A11yRole::List:
                    return "cxmol.list";
                case A11yRole::ListItem:
                    return "cxmol.listitem";
                case A11yRole::Scroll:
                    return "cxmol.scroll";
                case A11yRole::Row:
                    return "cxmol.row";
                default:
                    return "cxmol.view";
            }
        }
    }

    class UiaNode;
    class UiaTextRange;

    // The provider: one published snapshot, one cached COM object per node, the
    // window handle and the queued action. Reference-counted so a client holding
    // a node keeps the provider alive after the host drops it.
    class Win32UiaProvider final {
    public:
        Win32UiaProvider(stl::ObjPool* pool, void* hwnd, View const& root, f32 dpiScale) noexcept;
        ~Win32UiaProvider();

        Win32UiaProvider(Win32UiaProvider const&) = delete;
        Win32UiaProvider& operator=(Win32UiaProvider const&) = delete;

        void addRef() noexcept;
        void release() noexcept;

        // Takes a text range from the recycle list or the arena. Ranges are made
        // per UIA query, so they are recycled: the arena would grow with every
        // screen-reader call otherwise.
        UiaTextRange* takeRange(u32 index, u32 startUnits, u32 endUnits) noexcept;
        void recycleRange(UiaTextRange* range) noexcept;

        void shutdown() noexcept;
        void publish(View const& root, f32 dpiScale) noexcept;
        View const* takeAction() noexcept;
        View const* takeFocus() noexcept;
        bool takeEdit(View const*& target, stl::Buffer& text) noexcept;
        // App thread: one queued ITextRangeProvider::Select()/AddToSelection()/
        // RemoveFromSelection() write, as UTF-8 byte offsets into the value.
        bool takeSelection(View const*& target, u32& start, u32& end) noexcept;
        bool handleGetObject(u64 wParam, i64 lParam, i64& result) noexcept;

        // Borrowed root node for WM_GETOBJECT; null before the first publish.
        IRawElementProviderSimple* root() noexcept;

        // Node object for `index` with one reference for the caller, or null.
        UiaNode* nodeObject(u32 index) noexcept;

        void* hostWindow() const noexcept {
            return hwnd_;
        }

        BSTR nameBstr(u32 index) noexcept;
        BSTR valueBstr(u32 index) noexcept;
        u32 childCountOf(u32 index) noexcept;

        // ---- snapshot queries used by UiaNode ---------------------------
        HRESULT propertyValue(u32 index, PROPERTYID id, VARIANT* value) noexcept;
        bool isCurrent(u32 index) const noexcept;
        u32 parentOf(u32 index) noexcept;
        u32 childAt(u32 index, u32 slot) noexcept;
        u32 indexInParent(u32 index) noexcept;
        u32 nodeAtPoint(double screenX, double screenY) noexcept;
        u32 focusedNode() noexcept;
        void boundsOf(u32 index, UiaRect& rect) noexcept;
        View const* viewOf(u32 index) noexcept;
        bool enabledOf(u32 index) noexcept;
        void queueAction(u32 index) noexcept;
        void queueFocus(u32 index) noexcept;
        void queueEdit(u32 index, LPCWSTR value) noexcept;
        void queueSelection(u32 index, u32 startByte, u32 endByte) noexcept;
        bool nodeRole(u32 index, A11yRole& role) noexcept;

        // ---- text pattern queries used by UiaTextRange ------------------
        //
        // Offsets on this boundary are UTF-16 code units, the unit UI
        // Automation's TextPattern speaks; the snapshot keeps UTF-8 bytes.
        struct TextCopy {
            u8 bytes[1024]{};
            u32 length = 0;
        };

        bool textValue(u32 index, TextCopy& out) noexcept;
        bool selectionUnits(u32 index, u32& startUnits, u32& endUnits) noexcept;
        u32 documentUnits(u32 index) noexcept;
        BSTR textRangeBstr(u32 index, u32 startUnits, u32 endUnits) noexcept;
        bool rangeBounds(u32 index, double& x, double& y, double& width, double& height) noexcept;
        IRawElementProviderSimple* nodeProvider(u32 index) noexcept;

        mutable std::mutex mutex;

    private:
        void clearNodes() noexcept;
        UiaNode* nodeObjectLocked(u32 index) noexcept;
        void raiseEvents(A11yEventList const& events, A11ySnapshot const& before, A11ySnapshot const& after) noexcept;
        void raiseAutomationEvent(u32 index, EVENTID id) noexcept;
        void raisePropertyChanged(u32 index, PROPERTYID id, VARIANT oldValue, VARIANT newValue) noexcept;
        void raiseStructureChanged(u32 parent, StructureChangeType type, u32 child) noexcept;

        void* hwnd_ = nullptr;
        std::atomic<i32> refs_{1};
        A11ySnapshot snapshot_;
        A11ySnapshot previous_;
        A11ySnapshot next_;
        A11yEventList events_;
        bool hasSnapshot_ = false;
        stl::Buffer scratch_;
        // Host logical -> physical scale (Win32Host::dpiScale()); the snapshot is
        // in logical pixels and UIA wants physical screen coordinates.
        stl::ObjPool* pool_ = nullptr;
        UiaTextRange* freeRanges_ = nullptr;
        f32 scale_ = 1.0f;
        UiaNode* nodes_[a11ySnapshotMaxNodes]{};
        std::atomic<bool> live_{true};
        std::atomic<View const*> pending_{nullptr};
        std::atomic<View const*> pendingFocus_{nullptr};
        std::atomic<View const*> pendingEdit_{nullptr};
        std::atomic<View const*> pendingSelect_{nullptr};
        std::mutex editMutex_;
        char editText_[1024]{};
        u32 selectStart_ = 0;
        u32 selectEnd_ = 0;
    };

    // One ITextRangeProvider over a node's value. The range stores UTF-16 code
    // unit endpoints, the UIA TextPattern unit; every call re-reads the current
    // snapshot value through the provider (the value can change between calls).
    // Element identity is the node index, so a range a client holds keeps
    // pointing at the same accessible node across a republish.
    class UiaTextRange final: public ITextRangeProvider {
    public:
        UiaTextRange* nextFree_ = nullptr;

        UiaTextRange(Win32UiaProvider* owner, u32 index, u32 startUnits, u32 endUnits) noexcept
            : owner_(owner)
            , index_(index)
            , start_(startUnits)
            , end_(endUnits) {
            owner_->addRef();
        }

        ~UiaTextRange() {
        }

        // Reused from the provider's recycle list: fields are re-pointed and the
        // owner reference taken again, so the object never gets destroyed.
        void reset(u32 index, u32 startUnits, u32 endUnits) noexcept {
            index_ = index;
            start_ = startUnits;
            end_ = endUnits;
            refs_ = 1;
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_ITextRangeProvider)) {
                *out = static_cast<ITextRangeProvider*>(this);
                addRef();

                return S_OK;
            }

            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return static_cast<ULONG>(addRef());
        }

        ULONG STDMETHODCALLTYPE Release() override {
            const LONG refs = InterlockedDecrement(&refs_);

            if (refs == 0) {
                owner_->recycleRange(this);
            }

            return static_cast<ULONG>(refs);
        }

        HRESULT STDMETHODCALLTYPE Clone(ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            UiaTextRange* clone = owner_->takeRange(index_, start_, end_);

            *out = static_cast<ITextRangeProvider*>(clone);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE Compare(ITextRangeProvider* range, WINBOOL* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            auto* other = dynamic_cast<UiaTextRange*>(range);

            if (other == nullptr) {
                return E_INVALIDARG;
            }

            *out = other->index_ == index_ && other->start_ == start_ && other->end_ == end_ ? TRUE : FALSE;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE CompareEndpoints(
            TextPatternRangeEndpoint endpoint,
            ITextRangeProvider* targetRange,
            TextPatternRangeEndpoint targetEndpoint,
            int* out
        ) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            auto* other = dynamic_cast<UiaTextRange*>(targetRange);

            if (other == nullptr || other->index_ != index_) {
                return E_INVALIDARG;
            }

            const u32 mine = endpoint == TextPatternRangeEndpoint_Start ? start_ : end_;
            const u32 theirs = targetEndpoint == TextPatternRangeEndpoint_Start ? other->start_ : other->end_;

            *out = mine < theirs ? -1 : (mine > theirs ? 1 : 0);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE ExpandToEnclosingUnit(TextUnit unit) override {
            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            if (unit == TextUnit_Document) {
                start_ = 0;
                end_ = utf16LengthOf(text);

                return S_OK;
            }

            if (unit != TextUnit_Character) {
                // A single-line field only distinguishes characters from the
                // document; word/line/paragraph expansion is a no-op.
                return S_OK;
            }

            // Expand each endpoint outward to whole code points (a surrogate
            // pair is one character, two units, and must not be split).
            const u32 startByte = byteOffsetOfUtf16(text, start_);
            const u32 endByte = byteOffsetOfUtf16(text, end_);

            start_ = utf16OffsetOfByte(text, startByte);
            end_ = utf16OffsetOfByte(text, endByte);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE FindAttribute(TEXTATTRIBUTEID, VARIANT, WINBOOL, ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE FindText(BSTR, WINBOOL, WINBOOL, ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetAttributeValue(TEXTATTRIBUTEID, VARIANT* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            VariantInit(out);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetBoundingRectangles(SAFEARRAY** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            SAFEARRAY* array = SafeArrayCreateVector(VT_R8, 0, start_ == end_ ? 0 : 4);

            if (array == nullptr) {
                return E_OUTOFMEMORY;
            }

            if (start_ != end_) {
                double x = 0.0;
                double y = 0.0;
                double width = 0.0;
                double height = 0.0;

                if (owner_->rangeBounds(index_, x, y, width, height)) {
                    double values[4] = {x, y, width, height};

                    for (LONG i = 0; i < 4; ++i) {
                        SafeArrayPutElement(array, &i, &values[i]);
                    }
                }
            }

            *out = array;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetEnclosingElement(IRawElementProviderSimple** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = owner_->nodeProvider(index_);

            return *out != nullptr ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
        }

        HRESULT STDMETHODCALLTYPE GetText(int maxLength, BSTR* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            const u32 length = utf16LengthOf(text);
            const u32 start = start_ > length ? length : start_;
            u32 end = end_ > length ? length : end_;

            if (end < start) {
                end = start;
            }

            if (maxLength >= 0 && static_cast<u32>(maxLength) < end - start) {
                end = start + static_cast<u32>(maxLength);
            }

            *out = owner_->textRangeBstr(index_, start, end);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE Move(TextUnit unit, int count, int* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = 0;

            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            const u32 length = utf16LengthOf(text);

            if (count == 0) {
                return S_OK;
            }

            if (unit == TextUnit_Document) {
                const u32 target = count < 0 ? 0u : length;

                if (target != start_ || target != end_) {
                    start_ = target;
                    end_ = target;
                    *out = 1;
                }

                return S_OK;
            }

            if (unit != TextUnit_Character) {
                return S_OK;
            }

            const u32 oldStart = start_;

            start_ = shiftUtf16(text, start_, count);
            end_ = shiftUtf16(text, end_, count);

            if (start_ > length) {
                start_ = length;
            }

            if (end_ > length) {
                end_ = length;
            }

            if (end_ < start_) {
                end_ = start_;
            }

            *out = static_cast<int>(start_) - static_cast<int>(oldStart);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE MoveEndpointByUnit(
            TextPatternRangeEndpoint endpoint,
            TextUnit unit,
            int count,
            int* out
        ) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = 0;

            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            const u32 length = utf16LengthOf(text);

            if (count == 0) {
                return S_OK;
            }

            const u32 before = endpoint == TextPatternRangeEndpoint_Start ? start_ : end_;
            u32 target = before;

            if (unit == TextUnit_Document) {
                target = count < 0 ? 0u : length;
            } else if (unit == TextUnit_Character) {
                target = shiftUtf16(text, target, count);

                if (target > length) {
                    target = length;
                }
            } else {
                return S_OK;
            }

            *out = static_cast<int>(target) - static_cast<int>(before);

            // Endpoints may not cross: a moved start stops at the end and a
            // moved end stops at the start.
            if (endpoint == TextPatternRangeEndpoint_Start) {
                start_ = target > end_ ? end_ : target;
            } else {
                end_ = target < start_ ? start_ : target;
            }

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE MoveEndpointByRange(
            TextPatternRangeEndpoint endpoint,
            ITextRangeProvider* targetRange,
            TextPatternRangeEndpoint targetEndpoint
        ) override {
            auto* other = dynamic_cast<UiaTextRange*>(targetRange);

            if (other == nullptr || other->index_ != index_) {
                return E_INVALIDARG;
            }

            const u32 target = targetEndpoint == TextPatternRangeEndpoint_Start ? other->start_ : other->end_;

            if (endpoint == TextPatternRangeEndpoint_Start) {
                start_ = target > end_ ? end_ : target;
            } else {
                end_ = target < start_ ? start_ : target;
            }

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE Select() override {
            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            const u32 length = utf16LengthOf(text);
            const u32 start = start_ > length ? length : start_;
            const u32 end = end_ > length ? length : end_;

            owner_->queueSelection(
                index_,
                byteOffsetOfUtf16(text, start),
                byteOffsetOfUtf16(text, end > start ? end : start)
            );

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE AddToSelection() override {
            // A single-line field has one selection slot; adding is selecting.
            return Select();
        }

        HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
            // Collapse onto the start of this range instead of dropping the
            // caret somewhere unrelated.
            Win32UiaProvider::TextCopy copy;

            if (!owner_->textValue(index_, copy)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            const stl::StringView text(copy.bytes, copy.length);

            const u32 byte = byteOffsetOfUtf16(text, start_);

            owner_->queueSelection(index_, byte, byte);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE ScrollIntoView(WINBOOL) override {
            // The field is one visible line; nothing to scroll.
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetChildren(SAFEARRAY** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            SAFEARRAY* array = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);

            if (array == nullptr) {
                return E_OUTOFMEMORY;
            }

            *out = array;

            return S_OK;
        }

    private:
        LONG addRef() noexcept {
            return InterlockedIncrement(&refs_);
        }

        // Moves a UTF-16 offset by `count` code points, never splitting a
        // surrogate pair or a UTF-8 sequence.
        static u32 shiftUtf16(stl::StringView text, u32 unit, int count) noexcept {
            const u32 length = static_cast<u32>(text.length());
            u32 byte = byteOffsetOfUtf16(text, unit);

            while (count > 0 && byte < length) {
                byte += sequenceLength(text.data(), length, byte);
                --count;
            }

            while (count < 0 && byte > 0u) {
                --byte;

                while (byte > 0u && isContinuationByte(text.data()[byte])) {
                    --byte;
                }

                ++count;
            }

            return utf16OffsetOfByte(text, byte);
        }

        Win32UiaProvider* owner_;
        u32 index_;
        u32 start_;
        u32 end_;
        LONG refs_ = 1;
    };

    // One accessible node. All five interfaces are implemented on every node
    // (QueryInterface exposes the ones that apply), which keeps the object graph
    // simple and stable across Navigate() calls.
    class UiaNode final: public IRawElementProviderSimple
        , public IRawElementProviderFragment
        , public IRawElementProviderFragmentRoot
        , public IRawElementProviderAdviseEvents
        , public IInvokeProvider
        , public IValueProvider
        , public ITextProvider {
    public:
        UiaNode(Win32UiaProvider* owner, u32 index) noexcept
            : owner_(owner)
            , index_(index) {
            owner_->addRef();
        }

        ~UiaNode() {
            owner_->release();
        }

        UiaNode(UiaNode const&) = delete;
        UiaNode& operator=(UiaNode const&) = delete;

        // ---- IUnknown ---------------------------------------------------

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IRawElementProviderSimple)) {
                *out = static_cast<IRawElementProviderSimple*>(this);
            } else if (IsEqualIID(iid, IID_IRawElementProviderFragment)) {
                *out = static_cast<IRawElementProviderFragment*>(this);
            } else if (IsEqualIID(iid, IID_IRawElementProviderFragmentRoot) && index_ == 0u) {
                *out = static_cast<IRawElementProviderFragmentRoot*>(this);
            } else if (IsEqualIID(iid, IID_IRawElementProviderAdviseEvents)) {
                *out = static_cast<IRawElementProviderAdviseEvents*>(this);
            } else if (IsEqualIID(iid, IID_IInvokeProvider) && patternApplies(UIA_InvokePatternId)) {
                *out = static_cast<IInvokeProvider*>(this);
            } else if (IsEqualIID(iid, IID_IValueProvider) && patternApplies(UIA_ValuePatternId)) {
                *out = static_cast<IValueProvider*>(this);
            } else if (IsEqualIID(iid, IID_ITextProvider) && patternApplies(UIA_TextPatternId)) {
                *out = static_cast<ITextProvider*>(this);
            } else {
                return E_NOINTERFACE;
            }

            addRef();

            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return static_cast<ULONG>(addRef());
        }

        ULONG STDMETHODCALLTYPE Release() override {
            // Arena-owned and cached by index in the provider: reaching zero
            // retires the object, the next nodeObject() brings it back.
            return static_cast<ULONG>(InterlockedDecrement(&refs_));
        }

        std::atomic<i32> advised_{0};

        // ---- IRawElementProviderSimple ---------------------------------

        HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* value) override {
            if (value == nullptr) {
                return E_POINTER;
            }

            *value = ProviderOptions_ServerSideProvider;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!patternApplies(patternId)) {
                return S_OK;
            }

            if (patternId == UIA_InvokePatternId) {
                *out = static_cast<IInvokeProvider*>(this);
            } else if (patternId == UIA_TextPatternId) {
                *out = static_cast<ITextProvider*>(this);
            } else {
                *out = static_cast<IValueProvider*>(this);
            }

            addRef();

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* value) override {
            if (value == nullptr) {
                return E_POINTER;
            }

            VariantInit(value);

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            return owner_->propertyValue(index_, propertyId, value);
        }

        HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (index_ != 0u) {
                return S_OK;
            }

            // Required: without it UiaReturnRawElementProvider fails and UIA
            // serves the default HWND provider instead.
            return UiaHostProviderFromHwnd(static_cast<HWND>(owner_->hostWindow()), out);
        }

        // ---- IRawElementProviderAdviseEvents ---------------------------
        //
        // UI Automation tells a server-side provider which events a client has
        // started and stopped listening to. The counts are diagnostics only
        // (CX_UIA_TRACE); the provider raises every event unconditionally and
        // lets UI Automation filter, which keeps the event path identical for
        // in-process and out-of-process clients.
        HRESULT STDMETHODCALLTYPE AdviseEventAdded(EVENTID eventId, SAFEARRAY* propertyIds) override {
            (void)propertyIds;
            advised_.fetch_add(1);

            if (getenv("CX_UIA_TRACE") != nullptr) {
                fprintf(stderr, "uia trace: advise added event=%d\n", static_cast<int>(eventId));
            }

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE AdviseEventRemoved(EVENTID eventId, SAFEARRAY* propertyIds) override {
            (void)propertyIds;
            advised_.fetch_sub(1);

            if (getenv("CX_UIA_TRACE") != nullptr) {
                fprintf(stderr, "uia trace: advise removed event=%d\n", static_cast<int>(eventId));
            }

            return S_OK;
        }

        // ---- IRawElementProviderFragment -------------------------------

        HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            switch (direction) {
                case NavigateDirection_Parent: {
                    const u32 parent = owner_->parentOf(index_);
                    return handOut(parent, out);
                }
                case NavigateDirection_FirstChild: {
                    const u32 child = owner_->childAt(index_, 0u);
                    return handOut(child, out);
                }
                case NavigateDirection_LastChild: {
                    const u32 count = owner_->childCountOf(index_);

                    return handOut(count == 0u ? a11yNoNode : owner_->childAt(index_, count - 1u), out);
                }
                case NavigateDirection_NextSibling: {
                    const u32 sibling = siblingAt(+1);
                    return handOut(sibling, out);
                }
                case NavigateDirection_PreviousSibling: {
                    const u32 sibling = siblingAt(-1);
                    return handOut(sibling, out);
                }
                default:
                    return S_OK;
            }
        }

        HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            SAFEARRAY* array = SafeArrayCreateVector(VT_I4, 0, 2);

            if (array == nullptr) {
                return E_OUTOFMEMORY;
            }

            LONG slot = 0;
            LONG kind = UiaAppendRuntimeId;
            SafeArrayPutElement(array, &slot, &kind);
            slot = 1;
            LONG id = static_cast<LONG>(index_ + 1u);
            SafeArrayPutElement(array, &slot, &id);

            *out = array;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* rect) override {
            if (rect == nullptr) {
                return E_POINTER;
            }

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            owner_->boundsOf(index_, *rect);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE SetFocus() override {
            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            // Focus stays app state: queue the node and let the app thread call
            // View::focus(), exactly like the AT-SPI GrabFocus path.
            A11yRole role = A11yRole::Unknown;

            if (!owner_->nodeRole(index_, role) || (role != A11yRole::Button && role != A11yRole::TextField) || !owner_->enabledOf(index_)) {
                return UIA_E_NOTSUPPORTED;
            }

            if (getenv("CX_UIA_TRACE") != nullptr) {
                fprintf(stderr, "uia trace: SetFocus index=%u\n", static_cast<unsigned>(index_));
            }

            owner_->queueFocus(index_);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            UiaNode* rootNode = owner_->nodeObject(0u);

            if (rootNode == nullptr) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            *out = static_cast<IRawElementProviderFragmentRoot*>(rootNode);
            // nodeObject() already returned one reference for us.

            return S_OK;
        }

        // ---- IRawElementProviderFragmentRoot --------------------------

        HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            return handOut(owner_->nodeAtPoint(x, y), out);
        }

        HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            return handOut(owner_->focusedNode(), out);
        }

        // ---- IInvokeProvider ------------------------------------------

        HRESULT STDMETHODCALLTYPE Invoke() override {
            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            if (!patternApplies(UIA_InvokePatternId)) {
                return UIA_E_NOTSUPPORTED;
            }

            if (!owner_->enabledOf(index_)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            owner_->queueAction(index_);

            return S_OK;
        }

        // ---- IValueProvider -------------------------------------------

        HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            if (!patternApplies(UIA_ValuePatternId) || !owner_->enabledOf(index_)) {
                return UIA_E_NOTSUPPORTED;
            }

            // Queued for the app thread, which applies it through
            // View::a11ySetValue(): one ordinary state change, one frame.
            owner_->queueEdit(index_, value);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current()) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            A11yRole role = A11yRole::Unknown;

            if (!owner_->nodeRole(index_, role)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            *out = owner_->valueBstr(index_);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            // Text fields accept SetValue() now; the pattern only exists on
            // text fields, so it is never read-only.
            *out = FALSE;

            return S_OK;
        }

        // ---- ITextProvider --------------------------------------------
        //
        // Minimal but real: the document range, the caret/selection as one
        // range, and range text/bounds. Select()/AddToSelection()/
        // RemoveFromSelection() queue a selection write for the app thread.
        // Labels and containers have no text pattern (only text fields do).

        HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current() || !patternApplies(UIA_TextPatternId)) {
                return UIA_E_NOTSUPPORTED;
            }

            u32 start = 0;
            u32 end = 0;

            if (!owner_->selectionUnits(index_, start, end)) {
                return UIA_E_ELEMENTNOTAVAILABLE;
            }

            SAFEARRAY* array = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);

            if (array == nullptr) {
                return E_OUTOFMEMORY;
            }

            UiaTextRange* range = owner_->takeRange(index_, start, end);

            LONG slot = 0;
            IUnknown* value = static_cast<ITextRangeProvider*>(range);
            SafeArrayPutElement(array, &slot, value);
            // The array owns its reference now.
            range->Release();

            *out = array;

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetVisibleRanges(SAFEARRAY** out) override {
            return GetSelection(out);
        }

        HRESULT STDMETHODCALLTYPE RangeFromChild(IRawElementProviderSimple*, ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            return UIA_E_NOTSUPPORTED;
        }

        HRESULT STDMETHODCALLTYPE RangeFromPoint(UiaPoint, ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            return UIA_E_NOTSUPPORTED;
        }

        HRESULT STDMETHODCALLTYPE get_DocumentRange(ITextRangeProvider** out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = nullptr;

            if (!current() || !patternApplies(UIA_TextPatternId)) {
                return UIA_E_NOTSUPPORTED;
            }

            UiaTextRange* range = owner_->takeRange(index_, 0, owner_->documentUnits(index_));

            if (range == nullptr) {
                return E_OUTOFMEMORY;
            }

            *out = static_cast<ITextRangeProvider*>(range);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE get_SupportedTextSelection(SupportedTextSelection* out) override {
            if (out == nullptr) {
                return E_POINTER;
            }

            *out = SupportedTextSelection_Single;

            return S_OK;
        }

    private:
        LONG addRef() noexcept {
            return InterlockedIncrement(&refs_);
        }

        bool current() const noexcept {
            return owner_->isCurrent(index_);
        }

        bool patternApplies(PATTERNID patternId) noexcept {
            if (!current()) {
                return false;
            }

            A11yRole role = A11yRole::Unknown;

            if (!owner_->nodeRole(index_, role)) {
                return false;
            }

            if (patternId == UIA_InvokePatternId) {
                return role == A11yRole::Button;
            }

            if (patternId == UIA_ValuePatternId) {
                return role == A11yRole::TextField;
            }

            if (patternId == UIA_TextPatternId) {
                return role == A11yRole::TextField;
            }

            return false;
        }

        u32 siblingAt(int delta) noexcept {
            const u32 parent = owner_->parentOf(index_);

            if (parent == a11yNoNode) {
                return a11yNoNode;
            }

            const u32 slot = owner_->indexInParent(index_);

            if (slot == a11yNoNode) {
                return a11yNoNode;
            }

            if (delta > 0) {
                return owner_->childAt(parent, slot + 1u);
            }

            return slot == 0u ? a11yNoNode : owner_->childAt(parent, slot - 1u);
        }

        HRESULT handOut(u32 index, IRawElementProviderFragment** out) noexcept {
            if (index == a11yNoNode) {
                return S_OK;
            }

            UiaNode* node = owner_->nodeObject(index);

            if (node == nullptr) {
                return S_OK;
            }

            *out = static_cast<IRawElementProviderFragment*>(node);

            return S_OK;
        }

        Win32UiaProvider* owner_;
        u32 index_;
        LONG refs_ = 1;
    };

    Win32UiaProvider::Win32UiaProvider(stl::ObjPool* pool, void* hwnd, View const& root, f32 dpiScale) noexcept
        : pool_(pool)
        , hwnd_(hwnd) {
        publish(root, dpiScale);
    }

    Win32UiaProvider::~Win32UiaProvider() {
        shutdown();
    }

    void Win32UiaProvider::addRef() noexcept {
        refs_.fetch_add(1);
    }

    void Win32UiaProvider::release() noexcept {
        if (refs_.fetch_sub(1) == 1) {
            // The arena owns the object; dropping the last reference stops it
            // talking to the system instead of freeing it.
            shutdown();
        }
    }

    void Win32UiaProvider::shutdown() noexcept {
        if (!live_.exchange(false)) {
            return;
        }

        clearNodes();
    }

    UiaTextRange* Win32UiaProvider::takeRange(u32 index, u32 startUnits, u32 endUnits) noexcept {
        UiaTextRange* range = freeRanges_;

        if (range != nullptr) {
            freeRanges_ = range->nextFree_;
            range->reset(index, startUnits, endUnits);
            addRef();

            return range;
        }

        return pool_->make<UiaTextRange>(this, index, startUnits, endUnits);
    }

    void Win32UiaProvider::recycleRange(UiaTextRange* range) noexcept {
        range->nextFree_ = freeRanges_;
        freeRanges_ = range;
        release();
    }

    void Win32UiaProvider::clearNodes() noexcept {
        for (u32 i = 0; i < a11ySnapshotMaxNodes; ++i) {
            UiaNode* node = nodes_[i];

            nodes_[i] = nullptr;

            if (node != nullptr) {
                node->Release();
            }
        }
    }

    void Win32UiaProvider::publish(View const& root, f32 dpiScale) noexcept {
        A11yEventList events;

        {
            std::lock_guard<std::mutex> lock(mutex);

            // Node objects stay alive: they read the snapshot by index, so a
            // republish refreshes them in place and keeps UIA element identity
            // stable for clients that hold elements across a tree change.
            // Objects whose index no longer exists answer
            // UIA_E_ELEMENTNOTAVAILABLE.
            scale_ = dpiScale > 0.0f ? static_cast<double>(dpiScale) : 1.0;
            buildA11ySnapshot(root, next_, scratch_);

            if (hasSnapshot_) {
                diffA11ySnapshots(previous_, next_, events);
            }

            snapshot_ = next_;
            previous_ = next_;
            hasSnapshot_ = true;
        }

        // Raise outside the snapshot lock: UIA may call back into the provider
        // (property reads) on this same thread while dispatching.
        raiseEvents(events, previous_, snapshot_);
    }

    View const* Win32UiaProvider::takeAction() noexcept {
        return pending_.exchange(nullptr);
    }

    View const* Win32UiaProvider::takeFocus() noexcept {
        return pendingFocus_.exchange(nullptr);
    }

    bool Win32UiaProvider::takeEdit(View const*& target, stl::Buffer& text) noexcept {
        std::lock_guard<std::mutex> lock(editMutex_);

        View const* pending = pendingEdit_.exchange(nullptr);

        if (pending == nullptr) {
            return false;
        }

        target = pending;
        text.reset();
        text.append(editText_, strlen(editText_));

        return true;
    }

    bool Win32UiaProvider::takeSelection(View const*& target, u32& start, u32& end) noexcept {
        std::lock_guard<std::mutex> lock(editMutex_);

        View const* pending = pendingSelect_.exchange(nullptr);

        if (pending == nullptr) {
            return false;
        }

        target = pending;
        start = selectStart_;
        end = selectEnd_;

        return true;
    }

    void Win32UiaProvider::queueSelection(u32 index, u32 startByte, u32 endByte) noexcept {
        View const* view = nullptr;
        u32 length = 0;

        {
            std::lock_guard<std::mutex> lock(mutex);

            if (index >= snapshot_.nodeCount || snapshot_.nodes[index].view == nullptr
                || !snapshot_.nodes[index].enabled || snapshot_.nodes[index].role != A11yRole::TextField) {
                return;
            }

            view = snapshot_.nodes[index].view;
            length = snapshot_.nodes[index].valueLength;
        }

        if (startByte > length) {
            startByte = length;
        }

        if (endByte > length) {
            endByte = length;
        }

        if (endByte < startByte) {
            endByte = startByte;
        }

        std::lock_guard<std::mutex> lock(editMutex_);
        selectStart_ = startByte;
        selectEnd_ = endByte;
        // Latest wins, like focus: a client can move a caret twice in one burst.
        pendingSelect_.store(view);
    }

    bool Win32UiaProvider::textValue(u32 index, TextCopy& out) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return false;
        }

        const stl::StringView text = snapshot_.valueOf(index);
        const u32 length = static_cast<u32>(text.length() < sizeof(out.bytes) ? text.length() : sizeof(out.bytes));

        if (length != 0u) {
            memcpy(out.bytes, text.data(), length);
        }

        out.length = length;

        return true;
    }

    bool Win32UiaProvider::selectionUnits(u32 index, u32& startUnits, u32& endUnits) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return false;
        }

        const A11ySnapshotNode& node = snapshot_.nodes[index];
        const stl::StringView text = snapshot_.valueOf(index);
        const u32 caret = node.caret == a11yNoOffset ? 0u : node.caret;

        if (node.selectionStart != a11yNoOffset && node.selectionEnd != a11yNoOffset
            && node.selectionEnd > node.selectionStart) {
            startUnits = utf16OffsetOfByte(text, node.selectionStart);
            endUnits = utf16OffsetOfByte(text, node.selectionEnd);
        } else {
            startUnits = utf16OffsetOfByte(text, caret);
            endUnits = startUnits;
        }

        return true;
    }

    u32 Win32UiaProvider::documentUnits(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return index < snapshot_.nodeCount ? utf16LengthOf(snapshot_.valueOf(index)) : 0u;
    }

    BSTR Win32UiaProvider::textRangeBstr(u32 index, u32 startUnits, u32 endUnits) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return SysAllocString(L"");
        }

        const stl::StringView text = snapshot_.valueOf(index);
        const u32 start = byteOffsetOfUtf16(text, startUnits);
        const u32 end = byteOffsetOfUtf16(text, endUnits);

        return bstrFromUtf8(stl::StringView(text.data() + start, end > start ? end - start : 0u));
    }

    bool Win32UiaProvider::rangeBounds(u32 index, double& x, double& y, double& width, double& height) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return false;
        }

        POINT origin{0, 0};
        ClientToScreen(static_cast<HWND>(hwnd_), &origin);

        const Rect bounds = snapshot_.nodes[index].bounds;
        const double scale = scale_;

        x = origin.x + static_cast<double>(bounds.x) * scale;
        y = origin.y + static_cast<double>(bounds.y) * scale;
        width = static_cast<double>(bounds.w) * scale;
        height = static_cast<double>(bounds.h) * scale;

        return true;
    }

    IRawElementProviderSimple* Win32UiaProvider::nodeProvider(u32 index) noexcept {
        UiaNode* node = nodeObject(index);

        return node != nullptr ? static_cast<IRawElementProviderSimple*>(node) : nullptr;
    }

    bool Win32UiaProvider::handleGetObject(u64 wParam, i64 lParam, i64& result) noexcept {
        if (static_cast<LONG>(lParam) != UiaRootObjectId) {
            return false;
        }

        IRawElementProviderSimple* provider = root();

        if (provider == nullptr) {
            return false;
        }

        result = static_cast<i64>(UiaReturnRawElementProvider(
            static_cast<HWND>(hwnd_),
            static_cast<WPARAM>(wParam),
            static_cast<LPARAM>(lParam),
            provider
        ));

        return true;
    }

    IRawElementProviderSimple* Win32UiaProvider::root() noexcept {
        return static_cast<IRawElementProviderSimple*>(nodeObject(0u));
    }

    UiaNode* Win32UiaProvider::nodeObject(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return nodeObjectLocked(index);
    }

    UiaNode* Win32UiaProvider::nodeObjectLocked(u32 index) noexcept {
        if (index >= snapshot_.nodeCount) {
            return nullptr;
        }

        if (nodes_[index] != nullptr) {
            nodes_[index]->AddRef();

            return nodes_[index];
        }

        UiaNode* node = pool_->make<UiaNode>(this, index);

        nodes_[index] = node;
        node->AddRef();

        return node;
    }

    bool Win32UiaProvider::isCurrent(u32 index) const noexcept {
        if (!live_.load()) {
            return false;
        }

        std::lock_guard<std::mutex> lock(mutex);

        return index < snapshot_.nodeCount;
    }

    u32 Win32UiaProvider::parentOf(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return a11yNoNode;
        }

        return snapshot_.nodes[index].parent;
    }

    u32 Win32UiaProvider::childAt(u32 index, u32 slot) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return snapshot_.childAt(index, slot);
    }

    u32 Win32UiaProvider::childCountOf(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return index < snapshot_.nodeCount ? snapshot_.nodes[index].childCount : 0u;
    }

    u32 Win32UiaProvider::indexInParent(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return snapshot_.indexInParent(index);
    }

    u32 Win32UiaProvider::nodeAtPoint(double screenX, double screenY) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (snapshot_.nodeCount == 0u || hwnd_ == nullptr) {
            return a11yNoNode;
        }

        const double scale = scale_;
        POINT origin{0, 0};
        ClientToScreen(static_cast<HWND>(hwnd_), &origin);

        const Point local{
            static_cast<f32>((screenX - origin.x) / scale),
            static_cast<f32>((screenY - origin.y) / scale),
        };

        return snapshot_.nodeAt(local);
    }

    u32 Win32UiaProvider::focusedNode() noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        for (u32 i = 0; i < snapshot_.nodeCount; ++i) {
            if (snapshot_.nodes[i].focused) {
                return i;
            }
        }

        return snapshot_.nodeCount == 0u ? a11yNoNode : 0u;
    }

    void Win32UiaProvider::boundsOf(u32 index, UiaRect& rect) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount || hwnd_ == nullptr) {
            rect = UiaRect{0.0, 0.0, 0.0, 0.0};

            return;
        }

        const Rect bounds = snapshot_.nodes[index].bounds;
        const double scale = scale_;
        POINT origin{0, 0};
        ClientToScreen(static_cast<HWND>(hwnd_), &origin);

        rect.left = origin.x + static_cast<double>(bounds.x) * scale;
        rect.top = origin.y + static_cast<double>(bounds.y) * scale;
        rect.width = static_cast<double>(bounds.w) * scale;
        rect.height = static_cast<double>(bounds.h) * scale;
    }

    View const* Win32UiaProvider::viewOf(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return index < snapshot_.nodeCount ? snapshot_.nodes[index].view : nullptr;
    }

    bool Win32UiaProvider::nodeRole(u32 index, A11yRole& role) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return false;
        }

        role = snapshot_.nodes[index].role;

        return true;
    }

    BSTR Win32UiaProvider::nameBstr(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return bstrFromUtf8(snapshot_.nameOf(index));
    }

    BSTR Win32UiaProvider::valueBstr(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return bstrFromUtf8(snapshot_.valueOf(index));
    }

    void Win32UiaProvider::queueAction(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount || snapshot_.nodes[index].view == nullptr || !snapshot_.nodes[index].enabled) {
            return;
        }

        View const* expected = nullptr;
        pending_.compare_exchange_strong(expected, snapshot_.nodes[index].view);
    }

    bool Win32UiaProvider::enabledOf(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        return index < snapshot_.nodeCount && snapshot_.nodes[index].enabled;
    }

    void Win32UiaProvider::queueFocus(u32 index) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (getenv("CX_UIA_TRACE") != nullptr) {
            fprintf(stderr, "uia trace: queueFocus index=%u view=%p enabled=%d\n", static_cast<unsigned>(index), static_cast<const void*>(snapshot_.nodes[index].view), index < snapshot_.nodeCount ? static_cast<int>(snapshot_.nodes[index].enabled) : -1);
        }

        if (index >= snapshot_.nodeCount || snapshot_.nodes[index].view == nullptr || !snapshot_.nodes[index].enabled) {
            return;
        }

        // Latest wins: UIA can ask for the old and the new focus target in one
        // burst (it also re-focuses the current element), and the app should
        // end up on the last request, not the first.
        pendingFocus_.store(snapshot_.nodes[index].view);
    }

    void Win32UiaProvider::queueEdit(u32 index, LPCWSTR value) noexcept {
        if (value == nullptr) {
            return;
        }

        View const* view = viewOf(index);

        if (view == nullptr || !enabledOf(index)) {
            return;
        }

        char utf8[1024];
        const int length = WideCharToMultiByte(CP_UTF8, 0, value, -1, utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);

        if (length <= 0) {
            return;
        }

        size_t stored = static_cast<size_t>(length - 1);

        if (stored >= sizeof(editText_)) {
            stored = sizeof(editText_) - 1u;
        }

        // Truncate on a code point boundary, like every other text channel.
        while (stored > 0u && (static_cast<unsigned char>(utf8[stored]) & 0xC0u) == 0x80u) {
            --stored;
        }

        std::lock_guard<std::mutex> lock(editMutex_);
        memcpy(editText_, utf8, stored);
        editText_[stored] = '\0';

        View const* expected = nullptr;
        pendingEdit_.compare_exchange_strong(expected, view);
    }

    void Win32UiaProvider::raiseAutomationEvent(u32 index, EVENTID id) noexcept {
        UiaNode* node = nodeObject(index);

        if (node == nullptr) {
            return;
        }

        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(node), id);
        node->Release();
    }

    void Win32UiaProvider::raisePropertyChanged(u32 index, PROPERTYID id, VARIANT oldValue, VARIANT newValue) noexcept {
        UiaNode* node = nodeObject(index);

        if (node == nullptr) {
            return;
        }

        const HRESULT hr = UiaRaiseAutomationPropertyChangedEvent(static_cast<IRawElementProviderSimple*>(node), id, oldValue, newValue);

        if (getenv("CX_UIA_TRACE") != nullptr) {
            fprintf(stderr, "uia trace: property index=%u id=%d vt=%d hr=0x%08lx\n", static_cast<unsigned>(index), static_cast<int>(id), static_cast<int>(newValue.vt), static_cast<unsigned long>(hr));
        }

        node->Release();
    }

    void Win32UiaProvider::raiseStructureChanged(u32 parent, StructureChangeType type, u32 child) noexcept {
        UiaNode* node = nodeObject(parent);

        if (node == nullptr) {
            return;
        }

        // Null runtime id: this is the only shape UIA accepts from this
        // provider. Every non-empty form (the child's or the parent's runtime
        // id) drops the event for the dedicated structure-changed handler,
        // in-process and out-of-process alike (measured on Windows 11; see
        // docs/ARCH.md §15).
        const HRESULT hr = UiaRaiseStructureChangedEvent(
            static_cast<IRawElementProviderSimple*>(node),
            type,
            nullptr,
            0
        );
        // The same change on the generic automation-event route. Measured on
        // Windows 11 under WSL interop: the dedicated structure-changed handler
        // of an *out-of-process* client is never called (checked with a null,
        // the child's and the parent's runtime id, and with Subtree/Children/
        // desktop scopes), while UIA_StructureChangedEventId raised with
        // UiaRaiseAutomationEvent is delivered to a subscriber of the same
        // event id. Both are raised, so in-process clients (test.exe, the
        // dedicated handler) and out-of-process clients (app/uia_client, the
        // automation-event handler) see the structure change.
        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(node), UIA_StructureChangedEventId);

        if (getenv("CX_UIA_TRACE") != nullptr) {
            fprintf(stderr, "uia trace: structure parent=%u type=%d child=%u hr=0x%08lx\n", static_cast<unsigned>(parent), static_cast<int>(type), static_cast<unsigned>(child), static_cast<unsigned long>(hr));
        }

        node->Release();
    }

    void Win32UiaProvider::raiseEvents(A11yEventList const& events, A11ySnapshot const& before, A11ySnapshot const& after) noexcept {
        (void)before;

        for (u32 i = 0; i < events.count; ++i) {
            const A11yEvent& event = events.items[i];

            if (getenv("CX_UIA_TRACE") != nullptr) {
                fprintf(stderr, "uia trace: event kind=%d node=%u child=%u\n", static_cast<int>(event.kind), static_cast<unsigned>(event.node), static_cast<unsigned>(event.child));
            }

            switch (event.kind) {
                case A11yEventKind::FocusLost:
                case A11yEventKind::FocusGained: {
                    VARIANT oldValue;
                    VARIANT newValue;
                    VariantInit(&oldValue);
                    VariantInit(&newValue);
                    oldValue.vt = VT_BOOL;
                    oldValue.boolVal = event.kind == A11yEventKind::FocusLost ? VARIANT_TRUE : VARIANT_FALSE;
                    newValue.vt = VT_BOOL;
                    newValue.boolVal = event.kind == A11yEventKind::FocusGained ? VARIANT_TRUE : VARIANT_FALSE;
                    raisePropertyChanged(event.node, UIA_HasKeyboardFocusPropertyId, oldValue, newValue);

                    if (event.kind == A11yEventKind::FocusGained) {
                        raiseAutomationEvent(event.node, UIA_AutomationFocusChangedEventId);
                    }

                    break;
                }
                case A11yEventKind::NameChanged:
                case A11yEventKind::ValueChanged: {
                    VARIANT oldValue;
                    VARIANT newValue;
                    VariantInit(&oldValue);
                    VariantInit(&newValue);
                    newValue.vt = VT_BSTR;
                    newValue.bstrVal = bstrFromUtf8(event.kind == A11yEventKind::NameChanged ? after.nameOf(event.node) : after.valueOf(event.node));
                    raisePropertyChanged(
                        event.node,
                        event.kind == A11yEventKind::NameChanged ? UIA_NamePropertyId : UIA_ValueValuePropertyId,
                        oldValue,
                        newValue
                    );
                    VariantClear(&newValue);
                    break;
                }
                case A11yEventKind::EnabledChanged:
                case A11yEventKind::DisabledChanged: {
                    VARIANT oldValue;
                    VARIANT newValue;
                    VariantInit(&oldValue);
                    VariantInit(&newValue);
                    oldValue.vt = VT_BOOL;
                    oldValue.boolVal = event.kind == A11yEventKind::DisabledChanged ? VARIANT_TRUE : VARIANT_FALSE;
                    newValue.vt = VT_BOOL;
                    newValue.boolVal = event.kind == A11yEventKind::EnabledChanged ? VARIANT_TRUE : VARIANT_FALSE;
                    raisePropertyChanged(event.node, UIA_IsEnabledPropertyId, oldValue, newValue);
                    break;
                }
                case A11yEventKind::TextInserted:
                case A11yEventKind::TextDeleted:
                    raiseAutomationEvent(event.node, UIA_Text_TextChangedEventId);
                    break;
                case A11yEventKind::TextCaretMoved:
                case A11yEventKind::TextSelectionChanged:
                    // UIA has one text-selection event and no dedicated caret
                    // event; a caret move is an empty selection to a client.
                    raiseAutomationEvent(event.node, UIA_Text_TextSelectionChangedEventId);
                    break;
                case A11yEventKind::ChildAdded:
                    raiseStructureChanged(event.node, StructureChangeType_ChildAdded, event.child);
                    break;
                case A11yEventKind::ChildRemoved:
                    raiseStructureChanged(event.node, StructureChangeType_ChildRemoved, a11yNoNode);
                    break;
            }
        }
    }

    HRESULT Win32UiaProvider::propertyValue(u32 index, PROPERTYID id, VARIANT* value) noexcept {
        std::lock_guard<std::mutex> lock(mutex);

        if (index >= snapshot_.nodeCount) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }

        const A11ySnapshotNode& node = snapshot_.nodes[index];

        switch (id) {
            case UIA_NamePropertyId:
                value->vt = VT_BSTR;
                value->bstrVal = bstrFromUtf8(snapshot_.nameOf(index));
                return S_OK;
            case UIA_ControlTypePropertyId:
                value->vt = VT_I4;
                value->lVal = controlTypeOf(node.role);
                return S_OK;
            case UIA_IsKeyboardFocusablePropertyId:
                value->vt = VT_BOOL;
                value->boolVal = node.enabled && (node.role == A11yRole::Button || node.role == A11yRole::TextField) ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case UIA_IsEnabledPropertyId:
                value->vt = VT_BOOL;
                value->boolVal = node.enabled ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case UIA_IsValuePatternAvailablePropertyId:
            case UIA_IsTextPatternAvailablePropertyId:
                value->vt = VT_BOOL;
                value->boolVal = node.role == A11yRole::TextField ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case UIA_HasKeyboardFocusPropertyId:
                value->vt = VT_BOOL;
                value->boolVal = node.focused ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId:
                value->vt = VT_BOOL;
                value->boolVal = VARIANT_TRUE;
                return S_OK;
            case UIA_IsOffscreenPropertyId:
                value->vt = VT_BOOL;
                value->boolVal = VARIANT_FALSE;
                return S_OK;
            case UIA_ProcessIdPropertyId:
                value->vt = VT_I4;
                value->lVal = static_cast<LONG>(GetCurrentProcessId());
                return S_OK;
            case UIA_FrameworkIdPropertyId:
                value->vt = VT_BSTR;
                value->bstrVal = SysAllocString(L"cxmol");
                return S_OK;
            case UIA_ClassNamePropertyId:
                value->vt = VT_BSTR;
                value->bstrVal = bstrFromAscii(classNameOf(node.role));
                return S_OK;
            case UIA_AutomationIdPropertyId: {
                char identifier[64];
                snprintf(identifier, sizeof(identifier), "cxmol.node.%u", static_cast<unsigned>(index));
                value->vt = VT_BSTR;
                value->bstrVal = bstrFromAscii(identifier);
                return S_OK;
            }
            case UIA_HelpTextPropertyId:
            case UIA_ItemStatusPropertyId:
                value->vt = VT_BSTR;
                value->bstrVal = SysAllocString(L"");
                return S_OK;
            case UIA_ValueValuePropertyId:
                value->vt = VT_BSTR;
                value->bstrVal = bstrFromUtf8(snapshot_.valueOf(index));
                return S_OK;
            case UIA_ValueIsReadOnlyPropertyId:
                value->vt = VT_BOOL;
                value->boolVal = node.role == A11yRole::TextField ? VARIANT_FALSE : VARIANT_TRUE;
                return S_OK;
            case UIA_BoundingRectanglePropertyId: {
                // UIA clients read BoundingRectangle as a double[4] SAFEARRAY.
                SAFEARRAY* array = SafeArrayCreateVector(VT_R8, 0, 4);

                if (array == nullptr) {
                    return E_OUTOFMEMORY;
                }

                const Rect bounds = node.bounds;
                const double scale = scale_;
                POINT origin{0, 0};
                ClientToScreen(static_cast<HWND>(hwnd_), &origin);

                double values[4] = {
                    origin.x + static_cast<double>(bounds.x) * scale,
                    origin.y + static_cast<double>(bounds.y) * scale,
                    static_cast<double>(bounds.w) * scale,
                    static_cast<double>(bounds.h) * scale,
                };

                for (LONG i = 0; i < 4; ++i) {
                    SafeArrayPutElement(array, &i, &values[i]);
                }

                value->vt = VT_ARRAY | VT_R8;
                value->parray = array;

                return S_OK;
            }
            default:
                // Unsupported property: an empty VARIANT is the documented reply.
                return S_OK;
        }
    }


    // ---- public C API ----------------------------------------------------

    bool win32UiaAvailable() noexcept {
        return true;
    }

    Win32UiaProvider* win32UiaCreate(stl::ObjPool* pool, View const& root, void* hwnd, f32 dpiScale) noexcept {
        if (hwnd == nullptr) {
            return nullptr;
        }

        return pool->make<Win32UiaProvider>(pool, hwnd, root, dpiScale);
    }

    void win32UiaDestroy(Win32UiaProvider* provider) noexcept {
        if (provider != nullptr) {
            provider->release();
        }
    }

    void win32UiaPublish(Win32UiaProvider* provider, View const& root, f32 dpiScale) noexcept {
        if (provider != nullptr) {
            provider->publish(root, dpiScale);
        }
    }

    View const* win32UiaTakeAction(Win32UiaProvider* provider) noexcept {
        return provider != nullptr ? provider->takeAction() : nullptr;
    }

    View const* win32UiaTakeFocus(Win32UiaProvider* provider) noexcept {
        return provider != nullptr ? provider->takeFocus() : nullptr;
    }

    View const* win32UiaTakeEdit(Win32UiaProvider* provider, stl::Buffer& text) noexcept {
        View const* target = nullptr;

        return provider != nullptr && provider->takeEdit(target, text) ? target : nullptr;
    }

    View const* win32UiaTakeSelection(Win32UiaProvider* provider, u32& start, u32& end) noexcept {
        View const* target = nullptr;

        return provider != nullptr && provider->takeSelection(target, start, end) ? target : nullptr;
    }

    void* win32UiaRootProvider(Win32UiaProvider* provider) noexcept {
        return provider != nullptr ? static_cast<void*>(provider->root()) : nullptr;
    }

    bool win32UiaHandleGetObject(Win32UiaProvider* provider, void* hwnd, u64 wParam, i64 lParam, i64& result) noexcept {
        (void)hwnd;

        return provider != nullptr && provider->handleGetObject(wParam, lParam, result);
    }
}

#else

namespace cx {
    // No uiautomation headers: the adapter is inert and the host keeps working.
    class Win32UiaProvider;

    bool win32UiaAvailable() noexcept {
        return false;
    }

    Win32UiaProvider* win32UiaCreate(stl::ObjPool*, View const&, void*, f32) noexcept {
        return nullptr;
    }

    void win32UiaDestroy(Win32UiaProvider*) noexcept {
    }

    void win32UiaPublish(Win32UiaProvider*, View const&, f32) noexcept {
    }

    View const* win32UiaTakeAction(Win32UiaProvider*) noexcept {
        return nullptr;
    }

    View const* win32UiaTakeFocus(Win32UiaProvider*) noexcept {
        return nullptr;
    }

    View const* win32UiaTakeEdit(Win32UiaProvider*, stl::Buffer&) noexcept {
        return nullptr;
    }

    View const* win32UiaTakeSelection(Win32UiaProvider*, u32&, u32&) noexcept {
        return nullptr;
    }

    void* win32UiaRootProvider(Win32UiaProvider*) noexcept {
        return nullptr;
    }

    bool win32UiaHandleGetObject(Win32UiaProvider*, void*, u64, i64, i64&) noexcept {
        return false;
    }
}

#endif
