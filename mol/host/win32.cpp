#include <mol/host/win32.h>
#include <mol/host/clipboard.h>
#include <mol/host/win32_gl.h>
#include <mol/host/win32_uia.h>

#include <mol/gl/gl_api.h>
#include <mol/paint/damage.h>
#include <mol/time/clock.h>

#include <new>

#include <std/alg/destruct.h>
#include <std/mem/obj_pool.h>
#include <std/sys/atomic.h>

#if defined(_WIN32)

    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#include <imm.h>

namespace cx {
    Key Win32Host::keyFromVirtualKey(u32 vk) noexcept {
        // Special keys first: the Windows virtual-key range overlaps ASCII
        // (VK_DELETE is 0x2E, which is '.'), so a printable fallback must never
        // see them. Letters and digits are their ASCII codes and fall through.
        if (vk >= VK_F1 && vk <= VK_F12) {
            return static_cast<Key>(static_cast<u16>(Key::F1) + static_cast<u16>(vk - VK_F1));
        }

        switch (vk) {
            case VK_ESCAPE:
                return Key::Escape;
            case VK_RETURN:
                return Key::Enter;
            case VK_TAB:
                return Key::Tab;
            case VK_BACK:
                return Key::Backspace;
            case VK_SPACE:
                return Key::Space;
            case VK_DELETE:
                return Key::Delete;
            case VK_INSERT:
                return Key::Insert;
            case VK_LEFT:
                return Key::Left;
            case VK_RIGHT:
                return Key::Right;
            case VK_UP:
                return Key::Up;
            case VK_DOWN:
                return Key::Down;
            case VK_HOME:
                return Key::Home;
            case VK_END:
                return Key::End;
            case VK_PRIOR:
                return Key::PageUp;
            case VK_NEXT:
                return Key::PageDown;
            case VK_LSHIFT:
                return Key::ShiftLeft;
            case VK_RSHIFT:
                return Key::ShiftRight;
            case VK_LCONTROL:
                return Key::CtrlLeft;
            case VK_RCONTROL:
                return Key::CtrlRight;
            case VK_LMENU:
                return Key::AltLeft;
            case VK_RMENU:
                return Key::AltRight;
            // The Windows key and the context-menu key are not text. Their VK
            // values overlap ASCII ('[' is VK_LWIN, '\\' is VK_RWIN), so they
            // must not reach the printable fallback.
            case VK_LWIN:
            case VK_RWIN:
            case VK_APPS:
                return Key::Unknown;
            // Printable punctuation of a US layout (the OEM keys). The shifted
            // symbol of each comes from cx::keyAscii(), so a Win32 key event
            // types ';' and ':' from the same VK.
            case VK_OEM_1:
                return Key::Semicolon;
            case VK_OEM_PLUS:
                return Key::Equal;
            case VK_OEM_COMMA:
                return Key::Comma;
            case VK_OEM_MINUS:
                return Key::Minus;
            case VK_OEM_PERIOD:
                return Key::Period;
            case VK_OEM_2:
                return Key::Slash;
            case VK_OEM_3:
                return Key::Grave;
            case VK_OEM_4:
                return Key::LeftBracket;
            case VK_OEM_5:
                return Key::Backslash;
            case VK_OEM_6:
                return Key::RightBracket;
            case VK_OEM_7:
                return Key::Apostrophe;
            default:
                // Only the letter and digit VK ranges are ASCII. Other virtual
                // keys (numpad, browser/media keys, sleep, ...) also overlap
                // printable ASCII codes and must not type symbols.
                if ((vk >= u32(u8'A') && vk <= u32(u8'Z')) ||
                    (vk >= u32(u8'0') && vk <= u32(u8'9'))) {
                    return keyFromAscii(vk);
                }
                return Key::Unknown;
        }
    }

    namespace {
        // Picks a dark DWM border/shadow for a frameless custom-chrome window.
        // Loaded dynamically so the DWM attribute stays optional and older
        // Windows versions simply keep their default frame decoration.
        void applyCustomFrameAttributes(HWND hwnd) noexcept {
            HMODULE dwm = LoadLibraryW(L"dwmapi.dll");

            if (dwm == nullptr) {
                return;
            }

            using SetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            auto setAttribute = reinterpret_cast<SetAttributeFn>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));

            if (setAttribute != nullptr) {
                BOOL dark = TRUE;
                setAttribute(hwnd, 20u, &dark, sizeof(dark));
                DWORD corners = 2u; // DWMWCP_ROUND on Windows 11; older builds ignore it.
                setAttribute(hwnd, 33u, &corners, sizeof(corners));
            }

            FreeLibrary(dwm);
        }

        // Clipboard backend over CF_UNICODETEXT: the seam holds UTF-8, the OS
        // copy is UTF-16, so Hebrew/Arabic values round-trip through another
        // application. `user` is the host's HWND. A failure (no clipboard owner
        // in the session, an allocation error) returns false and the seam keeps
        // its in-process copy.
        bool clipboardWrite(void* user, stl::StringView text) noexcept {
            HWND hwnd = static_cast<HWND>(user);

            if (!OpenClipboard(hwnd)) {
                return false;
            }
            if (!EmptyClipboard()) {
                CloseClipboard();
                return false;
            }

            const auto source = reinterpret_cast<const char*>(text.data());
            const int wideLength = MultiByteToWideChar(CP_UTF8, 0, source, static_cast<int>(text.length()), nullptr, 0);
            HGLOBAL handle = wideLength > 0 ? GlobalAlloc(GMEM_MOVEABLE, (static_cast<size_t>(wideLength) + 1u) * sizeof(wchar_t)) : nullptr;
            bool written = false;

            if (handle != nullptr) {
                auto* wide = static_cast<wchar_t*>(GlobalLock(handle));

                if (wide != nullptr) {
                    const int converted = MultiByteToWideChar(CP_UTF8, 0, source, static_cast<int>(text.length()), wide, wideLength);

                    wide[wideLength] = L'\0';
                    GlobalUnlock(handle);

                    if (converted == wideLength) {
                        // Ownership transfers to the clipboard only on success.
                        written = SetClipboardData(CF_UNICODETEXT, handle) != nullptr;
                    }
                }

                if (!written) {
                    GlobalFree(handle);
                }
            }

            CloseClipboard();

            return written;
        }

        bool clipboardRead(void* user, stl::Buffer& out) noexcept {
            HWND hwnd = static_cast<HWND>(user);

            if (!OpenClipboard(hwnd)) {
                return false;
            }

            HANDLE handle = GetClipboardData(CF_UNICODETEXT);
            bool read = false;

            if (handle != nullptr) {
                const auto* wide = static_cast<const wchar_t*>(GlobalLock(handle));

                if (wide != nullptr) {
                    size_t wideLength = 0;

                    while (wide[wideLength] != L'\0') {
                        ++wideLength;
                    }

                    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(wideLength), nullptr, 0, nullptr, nullptr);

                    if (bytes > 0) {
                        stl::Buffer utf8(static_cast<size_t>(bytes));
                        const int converted = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(wideLength), static_cast<char*>(utf8.mutData()), bytes, nullptr, nullptr);

                        if (converted == bytes) {
                            out.append(utf8.data(), static_cast<size_t>(bytes));
                            read = true;
                        }
                    }

                    GlobalUnlock(handle);
                }
            }

            CloseClipboard();

            return read;
        }

    u32 utf8Encode(u32 codepoint, u8* out) noexcept {
        if (codepoint < 0x80u) {
            out[0] = static_cast<u8>(codepoint);
            return 1;
        }
        if (codepoint < 0x800u) {
            out[0] = static_cast<u8>(0xC0u | (codepoint >> 6));
            out[1] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
            return 2;
        }
        if (codepoint < 0x10000u) {
            out[0] = static_cast<u8>(0xE0u | (codepoint >> 12));
            out[1] = static_cast<u8>(0x80u | ((codepoint >> 6) & 0x3Fu));
            out[2] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
            return 3;
        }
        out[0] = static_cast<u8>(0xF0u | (codepoint >> 18));
        out[1] = static_cast<u8>(0x80u | ((codepoint >> 12) & 0x3Fu));
        out[2] = static_cast<u8>(0x80u | ((codepoint >> 6) & 0x3Fu));
        out[3] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
        return 4;
    }

        // The native target only sees GL 1.1 headers (or none at all), so the
        // host carries the handful of GL declarations it needs instead of
        // including <GL/gl.h>. Entry points are resolved at run time through
        // wglGetProcAddress/opengl32; there is no link-time GL symbol.
        using GlEnum = unsigned int;
        using GlUchar = unsigned char;

        constexpr GlEnum glVersionEnum = 0x1F02;

        // WGL_ARB_create_context attributes. Named locally because the mingw
        // headers do not ship wglext.h either.
        constexpr int wglContextMajorVersion = 0x2091;
        constexpr int wglContextMinorVersion = 0x2092;
        constexpr int wglContextFlags = 0x2094;
        constexpr int wglContextProfileMask = 0x9126;
        constexpr int wglContextCoreProfileBit = 0x00000001;
        constexpr int wglContextForwardCompatibleBit = 0x00000002;

        using GlGetStringFn = GlUchar const*(WINAPI*)(GlEnum);

        // user32 entry points that need a Windows 10 SDK newer than the target
        // baseline are resolved dynamically, so the .exe still starts when a
        // symbol is absent and the host can fall back.
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        using GetDpiForSystemFn = UINT(WINAPI*)();
        using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
        using SetProcessDpiAwareFn = BOOL(WINAPI*)();
        using AdjustWindowRectExForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);

        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, spelled out to keep the
        // header dependency at _WIN32_WINNT=0x0A00. A cast from an integer to
        // HANDLE is not a constant expression, so this is a runtime constant.
        HANDLE const dpiAwarenessPerMonitorV2 = (HANDLE)(LONG_PTR)-4;

        constexpr wchar_t windowClassName[] = L"cxmol.win32.host";

        // How often this process registered the class: 0 before the first host,
        // then exactly 1. Deliberately never unregistered, so a later host can
        // always reuse the class (unregistering races with windows still alive).
        u32 g_classRegistrations = 0;

        // Hosts may be created from several threads (the test runner does
        // exactly that), so both one-time initialisations below go through
        // InitOnceExecuteOnce and the registration count is read atomically.
        INIT_ONCE g_classOnce = INIT_ONCE_STATIC_INIT;

        template <typename Fn>
        Fn user32Proc(char const* name) noexcept {
            HMODULE module = GetModuleHandleW(L"user32.dll");

            if (!module) {
                return nullptr;
            }

            return reinterpret_cast<Fn>(GetProcAddress(module, name));
        }

        BOOL CALLBACK dpiAwarenessOnce(PINIT_ONCE, PVOID, PVOID*) noexcept {
            auto setContext = user32Proc<SetProcessDpiAwarenessContextFn>("SetProcessDpiAwarenessContext");

            if (setContext && setContext(dpiAwarenessPerMonitorV2)) {
                return TRUE;
            }

            // Older Windows and a host whose manifest already set awareness:
            // the system-wide call is the documented fallback.
            auto setAware = user32Proc<SetProcessDpiAwareFn>("SetProcessDPIAware");

            if (setAware) {
                setAware();
            }

            return TRUE;
        }

        void enableDpiAwareness() noexcept {
            static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

            InitOnceExecuteOnce(&once, &dpiAwarenessOnce, nullptr, nullptr);
        }

        UINT dpiFromDeviceCaps(HDC dc) noexcept {
            int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 0;

            return dpi > 0 ? (UINT)dpi : 96u;
        }

        UINT systemDpi() noexcept {
            auto getDpi = user32Proc<GetDpiForSystemFn>("GetDpiForSystem");

            if (getDpi) {
                UINT dpi = getDpi();

                if (dpi) {
                    return dpi;
                }
            }

            HDC screen = GetDC(nullptr);
            UINT dpi = dpiFromDeviceCaps(screen);

            if (screen) {
                ReleaseDC(nullptr, screen);
            }

            return dpi;
        }

        UINT windowDpi(HWND hwnd, HDC dc) noexcept {
            auto getDpi = user32Proc<GetDpiForWindowFn>("GetDpiForWindow");

            if (getDpi) {
                UINT dpi = getDpi(hwnd);

                if (dpi) {
                    return dpi;
                }
            }

            return dpiFromDeviceCaps(dc);
        }

        BOOL adjustWindowRect(RECT& rect, DWORD style, DWORD exStyle, UINT dpi) noexcept {
            auto adjust = user32Proc<AdjustWindowRectExForDpiFn>("AdjustWindowRectExForDpi");

            if (adjust) {
                return adjust(&rect, style, FALSE, exStyle, dpi);
            }

            return AdjustWindowRectEx(&rect, style, FALSE, exStyle);
        }

        int logicalToPixels(f32 value, UINT dpi) noexcept {
            f32 pixels = value * (f32)dpi / 96.0f + 0.5f;

            if (!(pixels > 1.0f)) {
                return 1;
            }
            if (pixels > 32767.0f) {
                return 32767;
            }

            return (int)pixels;
        }

        Mods modsNow() noexcept {
            Mods res = Mods::None;

            if (GetKeyState(VK_SHIFT) & 0x8000) {
                res = res | Mods::Shift;
            }
            if (GetKeyState(VK_CONTROL) & 0x8000) {
                res = res | Mods::Ctrl;
            }
            if (GetKeyState(VK_MENU) & 0x8000) {
                res = res | Mods::Alt;
            }
            if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) {
                res = res | Mods::Super;
            }

            return res;
        }


        MouseButton buttonFromMessage(UINT msg, WPARAM wParam) noexcept {
            switch (msg) {
                case WM_LBUTTONDOWN:
                case WM_LBUTTONUP:
                    return MouseButton::Left;
                case WM_MBUTTONDOWN:
                case WM_MBUTTONUP:
                    return MouseButton::Middle;
                case WM_RBUTTONDOWN:
                case WM_RBUTTONUP:
                    return MouseButton::Right;
                case WM_XBUTTONDOWN:
                case WM_XBUTTONUP:
                    return HIWORD(wParam) == XBUTTON1 ? MouseButton::X1 : MouseButton::X2;
                default:
                    return MouseButton::None;
            }
        }

        Point mousePoint(LPARAM lParam, f32 scale) noexcept {
            auto x = (f32)(i32)(short)LOWORD(lParam);
            auto y = (f32)(i32)(short)HIWORD(lParam);

            return Point{x / scale, y / scale};
        }

        void wideTitle(stl::StringView title, wchar_t (&out)[256]) noexcept {
            out[0] = 0;

            if (title.empty()) {
                return;
            }

            int len = MultiByteToWideChar(CP_UTF8, 0, (char const*)title.data(), (int)title.length(), out, 255);

            if (len > 0) {
                out[len] = 0;
            }
        }

        // BMP headers are little-endian regardless of the host; the Windows
        // target is little-endian too, but writing bytes keeps the file
        // independent of struct packing.
        void putLittleU16(u8* out, u16 value) noexcept {
            out[0] = (u8)(value & 0xffu);
            out[1] = (u8)((value >> 8) & 0xffu);
        }

        void putLittleU32(u8* out, u32 value) noexcept {
            out[0] = (u8)(value & 0xffu);
            out[1] = (u8)((value >> 8) & 0xffu);
            out[2] = (u8)((value >> 16) & 0xffu);
            out[3] = (u8)((value >> 24) & 0xffu);
        }
    }

    namespace {
        HICON createWindowIcon(u32 width, u32 height, u8 const* rgba) noexcept {
            if (rgba == nullptr || width == 0u || height == 0u) {
                return nullptr;
            }

            BITMAPV5HEADER header{};
            header.bV5Size = sizeof(header);
            header.bV5Width = static_cast<LONG>(width);
            header.bV5Height = -static_cast<LONG>(height);
            header.bV5Planes = 1;
            header.bV5BitCount = 32;
            header.bV5Compression = BI_BITFIELDS;
            header.bV5RedMask = 0x00FF0000u;
            header.bV5GreenMask = 0x0000FF00u;
            header.bV5BlueMask = 0x000000FFu;
            header.bV5AlphaMask = 0xFF000000u;

            HDC dc = CreateCompatibleDC(nullptr);
            if (dc == nullptr) {
                return nullptr;
            }

            void* bits = nullptr;
            HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
            DeleteDC(dc);
            if (color == nullptr || bits == nullptr) {
                if (color != nullptr) {
                    DeleteObject(color);
                }
                return nullptr;
            }

            const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
            auto* dst = static_cast<u8*>(bits);

            for (size_t i = 0u; i < pixels; ++i) {
                const u8 r = rgba[i * 4u];
                const u8 g = rgba[i * 4u + 1u];
                const u8 b = rgba[i * 4u + 2u];
                const u8 a = rgba[i * 4u + 3u];
                dst[i * 4u] = b;
                dst[i * 4u + 1u] = g;
                dst[i * 4u + 2u] = r;
                dst[i * 4u + 3u] = a;
            }

            HBITMAP mask = CreateBitmap(static_cast<int>(width), static_cast<int>(height), 1, 1, nullptr);
            ICONINFO info{};
            info.fIcon = TRUE;
            info.hbmColor = color;
            info.hbmMask = mask;
            HICON icon = CreateIconIndirect(&info);
            DeleteObject(color);
            if (mask != nullptr) {
                DeleteObject(mask);
            }
            return icon;
        }
    }

    struct Win32Host::Impl {
        // Window state.
        HWND hwnd = nullptr;
        HICON windowIcon = nullptr;
        Clipboard* clipboardSeam = nullptr;
        // Cursor the view tree asked for, the shape last pushed to the window,
        // and how many SetCursor calls the two paths made.
        Cursor requestedCursor = Cursor::Arrow;
        Cursor appliedCursor = Cursor::Arrow;
        u64 cursorApplies = 0;
        HDC windowDc = nullptr;
        UINT dpi = 96;
        Size logical{1024.0f, 768.0f};
        Size pixels{1024.0f, 768.0f};
        bool frameNeeded = true;
        bool quit = false;
        bool destroyed = false;
        bool customChrome = false;
        ChromeRegions chromeRegions{};

        // One translated event per dispatched message; poll() hands it out and
        // resumes PeekMessage, so no event queue has to grow here.
        Event pending{};
        u8 textBuffer[128] = {};
        u32 textLength = 0;
        bool hasPending = false;
        // The character ToUnicode resolved for the last KeyDown. A printable key
        // delivers its text with the key event, so the WM_CHAR Windows generates
        // for the same keystroke must not type it a second time.
        u8 lastKeyText[16] = {};
        u32 lastKeyTextLength = 0;
        // A WM_CHAR for an astral code point arrives as a high surrogate and then
        // a low one; 0 when no half pair is pending.
        u32 pendingHighSurrogate = 0;

        // Retained frame: a top-down 32bpp DIB, so WM_PAINT can repaint the
        // window without the app handing the canvas over again.
        HDC memDc = nullptr;
        HBITMAP dib = nullptr;
        HGDIOBJ oldBitmap = nullptr;
        u8* dibBits = nullptr;
        i32 dibWidth = 0;
        i32 dibHeight = 0;
        u64 checksum = 0;
        bool checksumDirty = false;
        u64 presents = 0;

        // UI Automation provider (mol/host/win32_uia.cpp); null until
        // enableUia() and on builds without the uiautomation headers.
        Win32UiaProvider* uia = nullptr;

        // WGL state. Entry points are loaded from opengl32 so no GL symbol is
        // imported at link time.
        HMODULE glLib = nullptr;
        void*(WINAPI* wglGetProcAddress)(char const*) = nullptr;
        BOOL(WINAPI* wglMakeCurrent)(HDC, HGLRC) = nullptr;
        BOOL(WINAPI* wglDeleteContext)(HGLRC) = nullptr;
        HGLRC legacyGl = nullptr;
        HGLRC coreGl = nullptr;
        bool glTried = false;
        bool glOk = false;
        bool glCore = false;
        u64 glSwaps = 0;
        // Windowed surface for Host::enableGl(); owned here, borrowed by the
        // renderer for the whole session.
        Win32WindowGlSurface* glSurface = nullptr;
        char glVersion[256] = {};

        f32 scale() const noexcept;
        Size logicalFromPixels() const noexcept;
        void refreshClient();
        bool resizeToLogical(Size size);

        void emit(Event const& event) noexcept;
        void emitResize();
        void blit(HDC dc);
        bool blitTo(HDC dc, i32 width, i32 height);
        void paint();
        bool ensureDib(i32 width, i32 height);
        void deleteDib();
        void copyCanvas(Canvas const& canvas);
        // Decodes one UTF-16 unit of typed text (surrogate pairs included) and
        // commits it, unless the last KeyDown already delivered the same bytes.
        void emitChar(u32 codepoint);
        // Resolves the text a key produces in the current keyboard layout, as
        // UTF-8; returns 0 for a control character (Enter, Tab, Escape) or a dead
        // key, which stay key events.
        u32 keyText(UINT vk, UINT scan, u8* out, u32 capacity) const;
        void copyCanvasDamage(Canvas const& canvas, Rect const* rects, u32 count);
        void blitDamage(HDC dc, Rect const* rects, u32 count);
        u64 hashDib() const;

        bool createGl();
        bool makeGlCurrent();
        void destroyGl();
        void* proc(char const* name);

        LRESULT handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

        static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        static bool ensureClass() noexcept;

        // Pushes requestedCursor to the window. Both the direct path
        // (Host::setCursor) and WM_SETCURSOR use it; Windows resets the cursor
        // on a mouse move, so the message handler must re-apply it.
        void applyCursor() noexcept {
            // IDC_* are MAKEINTRESOURCE values, not strings: the wide API needs
            // the same cast the window class registration uses.
            HCURSOR shape = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);

            switch (requestedCursor) {
                case Cursor::Text:
                    shape = LoadCursorW(nullptr, (LPCWSTR)IDC_IBEAM);
                    break;
                case Cursor::Hand:
                    shape = LoadCursorW(nullptr, (LPCWSTR)IDC_HAND);
                    break;
                case Cursor::ResizeHorizontal:
                    shape = LoadCursorW(nullptr, (LPCWSTR)IDC_SIZEWE);
                    break;
                case Cursor::ResizeVertical:
                    shape = LoadCursorW(nullptr, (LPCWSTR)IDC_SIZENS);
                    break;
                default:
                    break;
            }

            ++cursorApplies;
            SetCursor(shape);
            appliedCursor = requestedCursor;
        }
        static BOOL CALLBACK registerClassOnce(PINIT_ONCE, PVOID, PVOID*) noexcept;
    };

    f32 Win32Host::Impl::scale() const noexcept {
        return (f32)dpi / 96.0f;
    }

    Size Win32Host::Impl::logicalFromPixels() const noexcept {
        f32 value = scale();

        return Size{pixels.w / value, pixels.h / value};
    }

    void Win32Host::Impl::refreshClient() {
        if (!hwnd) {
            return;
        }

        RECT rect;

        if (!GetClientRect(hwnd, &rect)) {
            return;
        }

        pixels = Size{(f32)(rect.right - rect.left), (f32)(rect.bottom - rect.top)};
        logical = logicalFromPixels();
    }

    bool Win32Host::Impl::resizeToLogical(Size size) {
        if (!hwnd || !(size.w > 0.0f) || !(size.h > 0.0f)) {
            return false;
        }

        auto style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
        auto exStyle = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        int clientWidth = logicalToPixels(size.w, dpi);
        int clientHeight = logicalToPixels(size.h, dpi);
        RECT rect{0, 0, clientWidth, clientHeight};

        if (!customChrome && !adjustWindowRect(rect, style, exStyle, dpi)) {
            return false;
        }

        RECT current;

        if (GetClientRect(hwnd, &current) && current.right == clientWidth && current.bottom == clientHeight) {
            refreshClient();
            return true;
        }

        SetWindowPos(hwnd, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        refreshClient();

        return true;
    }

    void Win32Host::Impl::emit(Event const& event) noexcept {
        pending = event;
        hasPending = true;
    }

    void Win32Host::Impl::emitResize() {
        Event event;

        event.type = EventType::Resize;
        event.size = logical;
        emit(event);
    }

    bool Win32Host::Impl::blitTo(HDC dc, i32 width, i32 height) {
        if (!dc || !memDc || !dib || width <= 0 || height <= 0) {
            return false;
        }

        if (dibWidth == width && dibHeight == height) {
            return BitBlt(dc, 0, 0, width, height, memDc, 0, 0, SRCCOPY) != FALSE;
        }

        // The canvas is size() logical pixels; the window is dpiScale() times
        // larger. Scale only in that case, so the 100% path stays a pure
        // BitBlt and wave 2 can add partial copies without touching the scale
        // branch.
        SetStretchBltMode(dc, COLORONCOLOR);
        SetBrushOrgEx(dc, 0, 0, nullptr);

        return StretchBlt(dc, 0, 0, width, height, memDc, 0, 0, dibWidth, dibHeight, SRCCOPY) != FALSE;
    }

    void Win32Host::Impl::blit(HDC dc) {
        if (!dc || !memDc || !dib) {
            return;
        }

        RECT rect;

        if (!GetClientRect(hwnd, &rect)) {
            return;
        }

        blitTo(dc, rect.right - rect.left, rect.bottom - rect.top);
    }

    void Win32Host::Impl::paint() {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);

        if (dc) {
            if (glSurface != nullptr) {
                // The GL path owns the client area: blitting the retained CPU
                // DIB here would paint a stale frame over the GL window.
            } else if (dib) {
                blit(dc);
            } else {
                RECT rect;

                if (GetClientRect(hwnd, &rect)) {
                    FillRect(dc, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH));
                }
            }
        }

        EndPaint(hwnd, &ps);
    }

    bool Win32Host::Impl::ensureDib(i32 width, i32 height) {
        if (width <= 0 || height <= 0) {
            return false;
        }

        if (dib && dibWidth == width && dibHeight == height) {
            return true;
        }

        deleteDib();

        if (!windowDc) {
            return false;
        }

        BITMAPINFO info{};

        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // top-down: row 0 is the top
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;

        dib = CreateDIBSection(windowDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);

        if (!dib || !bits) {
            deleteDib();
            return false;
        }

        memDc = CreateCompatibleDC(windowDc);

        if (!memDc) {
            deleteDib();
            return false;
        }

        oldBitmap = SelectObject(memDc, dib);
        dibBits = (u8*)bits;
        dibWidth = width;
        dibHeight = height;

        return true;
    }

    void Win32Host::Impl::deleteDib() {
        if (memDc) {
            if (oldBitmap) {
                SelectObject(memDc, oldBitmap);
                oldBitmap = nullptr;
            }

            DeleteDC(memDc);
            memDc = nullptr;
        }

        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
        }

        dibBits = nullptr;
        dibWidth = 0;
        dibHeight = 0;
        checksum = 0;
    }

    void Win32Host::Impl::emitChar(u32 codepoint) {
        if (codepoint >= 0xD800u && codepoint <= 0xDBFFu) {
            pendingHighSurrogate = codepoint;

            return;
        }

        if (codepoint >= 0xDC00u && codepoint <= 0xDFFFu) {
            if (pendingHighSurrogate == 0) {
                return;
            }

            codepoint = 0x10000u + ((pendingHighSurrogate - 0xD800u) << 10) + (codepoint - 0xDC00u);
            pendingHighSurrogate = 0;
        } else if (pendingHighSurrogate != 0) {
            pendingHighSurrogate = 0;
        }

        textLength = utf8Encode(codepoint, textBuffer);

        bool duplicate = textLength == lastKeyTextLength;

        for (u32 i = 0; duplicate && i < textLength; ++i) {
            duplicate = textBuffer[i] == lastKeyText[i];
        }

        if (duplicate) {
            lastKeyTextLength = 0;
            textLength = 0;

            return;
        }

        lastKeyTextLength = 0;

        Event event;

        event.type = EventType::CompositionCommit;
        event.text = stl::StringView(textBuffer, static_cast<size_t>(textLength));
        emit(event);
    }

    u32 Win32Host::Impl::keyText(UINT vk, UINT scan, u8* out, u32 capacity) const {
        BYTE keyState[256];

        if (!GetKeyboardState(keyState)) {
            return 0;
        }

        wchar_t wide[8];
        const int units = ToUnicode(vk, scan, keyState, wide, 8, 0);

        if (units <= 0) {
            // Dead key (-1) or nothing: the key event carries no text.
            return 0;
        }

        u32 length = 0;

        for (int i = 0; i < units; ++i) {
            u32 codepoint = static_cast<u32>(static_cast<u16>(wide[i]));

            if (codepoint < 0x20u || codepoint == 0x7Fu) {
                // Enter, Tab, Backspace, Escape: editing keys, not text.
                return 0;
            }

            if (codepoint >= 0xD800u && codepoint <= 0xDBFFu && i + 1 < units) {
                const u32 low = static_cast<u32>(static_cast<u16>(wide[i + 1]));

                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    codepoint = 0x10000u + ((codepoint - 0xD800u) << 10) + (low - 0xDC00u);
                    ++i;
                }
            }

            if (length + 4u > capacity) {
                break;
            }

            length += utf8Encode(codepoint, out + length);
        }

        return length;
    }

    void Win32Host::Impl::copyCanvas(Canvas const& canvas) {
        // A 32bpp BI_RGB DIB stores B,G,R,A, while a Canvas is R,G,B,A.
        // Swapping here keeps the DIB in the one layout BitBlt understands.
        constexpr u64 fnvOffset = 14695981039346656037ull;
        constexpr u64 fnvPrime = 1099511628211ull;

        u64 hash = fnvOffset;
        i32 width = canvas.width;
        i32 height = canvas.height;

        for (i32 y = 0; y < height; ++y) {
            const u8* src = canvas.row(y);
            u8* dst = dibBits + (size_t)y * (size_t)dibWidth * 4u;

            for (i32 x = 0; x < width; ++x) {
                u8 r = src[0];
                u8 g = src[1];
                u8 b = src[2];
                u8 a = src[3];

                dst[0] = b;
                dst[1] = g;
                dst[2] = r;
                dst[3] = a;
                hash = (hash ^ (u64)b) * fnvPrime;
                hash = (hash ^ (u64)g) * fnvPrime;
                hash = (hash ^ (u64)r) * fnvPrime;
                hash = (hash ^ (u64)a) * fnvPrime;
                src += 4;
                dst += 4;
            }
        }

        checksum = hash;
        checksumDirty = false;
    }

    void Win32Host::Impl::copyCanvasDamage(Canvas const& canvas, Rect const* rects, u32 count) {
        // Same byte swap as copyCanvas, restricted to the damage rectangles: the
        // rest of the DIB still holds the last presented frame.
        for (u32 i = 0; i < count; ++i) {
            const i32 x0 = static_cast<i32>(rects[i].x);
            const i32 y0 = static_cast<i32>(rects[i].y);
            const i32 x1 = static_cast<i32>(rects[i].right());
            const i32 y1 = static_cast<i32>(rects[i].bottom());

            for (i32 y = y0; y < y1; ++y) {
                const u8* src = canvas.row(y) + static_cast<size_t>(x0) * 4u;
                u8* dst = dibBits + static_cast<size_t>(y) * static_cast<size_t>(dibWidth) * 4u + static_cast<size_t>(x0) * 4u;

                for (i32 x = x0; x < x1; ++x) {
                    dst[0] = src[2];
                    dst[1] = src[1];
                    dst[2] = src[0];
                    dst[3] = src[3];
                    src += 4;
                    dst += 4;
                }
            }
        }

        checksumDirty = true;
    }

    void Win32Host::Impl::blitDamage(HDC dc, Rect const* rects, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            const i32 x = static_cast<i32>(rects[i].x);
            const i32 y = static_cast<i32>(rects[i].y);
            const i32 width = static_cast<i32>(rects[i].w);
            const i32 height = static_cast<i32>(rects[i].h);

            if (width > 0 && height > 0) {
                BitBlt(dc, x, y, width, height, memDc, x, y, SRCCOPY);
            }
        }
    }

    u64 Win32Host::Impl::hashDib() const {
        constexpr u64 fnvOffset = 14695981039346656037ull;
        constexpr u64 fnvPrime = 1099511628211ull;
        u64 hash = fnvOffset;
        const size_t bytes = static_cast<size_t>(dibWidth) * static_cast<size_t>(dibHeight) * 4u;

        for (size_t i = 0; i < bytes; ++i) {
            hash = (hash ^ static_cast<u64>(dibBits[i])) * fnvPrime;
        }

        return hash;
    }

    bool Win32Host::Impl::ensureClass() noexcept {
        InitOnceExecuteOnce(&g_classOnce, &Win32Host::Impl::registerClassOnce, nullptr, nullptr);

        return stdAtomicFetch(&g_classRegistrations, stl::MemoryOrder::Acquire) != 0;
    }

    BOOL CALLBACK Win32Host::Impl::registerClassOnce(PINIT_ONCE, PVOID, PVOID*) noexcept {
        WNDCLASSEXW cls{};

        cls.cbSize = sizeof(cls);
        // CS_OWNDC: one stable DC for the whole window, so the pixel format and
        // the DIB blits always hit the same device context.
        cls.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
        cls.lpfnWndProc = &Win32Host::Impl::wndProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        cls.hbrBackground = nullptr; // present() owns every pixel
        cls.lpszClassName = windowClassName;

        if (RegisterClassExW(&cls)) {
            stdAtomicStore(&g_classRegistrations, 1u, stl::MemoryOrder::Release);
        }

        return TRUE;
    }

    LRESULT CALLBACK Win32Host::Impl::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto create = (CREATESTRUCTW const*)lParam;

            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);

            // Let DefWindowProc initialize the native window text/caption.
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        auto self = (Impl*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

        if (!self) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        return self->handleMessage(hwnd, msg, wParam, lParam);
    }

    LRESULT Win32Host::Impl::handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        // A precision touchpad / high-resolution wheel may report through the
        // pointer wheel pair; they carry the delta in HIWORD(wParam) and the
        // screen point in lParam, just like WM_MOUSEWHEEL.
        constexpr UINT pointerWheel = 0x024E;
        constexpr UINT pointerHWheel = 0x024F;

        switch (msg) {
            case WM_NCCALCSIZE:
                if (customChrome) {
                    // Remove the entire non-client area: the app draws its own
                    // title bar, while WS_OVERLAPPEDWINDOW keeps native resize
                    // and Aero Snap available through WM_NCHITTEST. This also
                    // answers the wParam == FALSE form sent during creation,
                    // where DefWindowProc would otherwise reserve the caption.
                    return 0;
                }
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            case WM_GETMINMAXINFO:
                if (customChrome) {
                    auto info = reinterpret_cast<MINMAXINFO*>(lParam);
                    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO monitorInfo{};

                    monitorInfo.cbSize = sizeof(monitorInfo);

                    if (GetMonitorInfoW(monitor, &monitorInfo)) {
                        // With no native caption, maximizing must fill the work
                        // area exactly instead of leaving the frame overhang.
                        info->ptMaxPosition.x = monitorInfo.rcWork.left - monitorInfo.rcMonitor.left;
                        info->ptMaxPosition.y = monitorInfo.rcWork.top - monitorInfo.rcMonitor.top;
                        info->ptMaxSize.x = monitorInfo.rcWork.right - monitorInfo.rcWork.left;
                        info->ptMaxSize.y = monitorInfo.rcWork.bottom - monitorInfo.rcWork.top;
                    }

                    return 0;
                }
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            case WM_NCHITTEST:
                if (customChrome) {
                    POINT screen{(i32)(short)LOWORD(lParam), (i32)(short)HIWORD(lParam)};
                    POINT client = screen;

                    ScreenToClient(hwnd, &client);

                    const Point point{static_cast<f32>(client.x) / scale(), static_cast<f32>(client.y) / scale()};
                    const Size windowSize = logicalFromPixels();
                    constexpr f32 border = 5.0f;

                    if (!IsZoomed(hwnd) && windowSize.w > border * 2.0f && windowSize.h > border * 2.0f) {
                        const bool left = point.x < border;
                        const bool right = point.x >= windowSize.w - border;
                        const bool top = point.y < border;
                        const bool bottom = point.y >= windowSize.h - border;

                        if (top && left) {
                            return HTTOPLEFT;
                        }
                        if (top && right) {
                            return HTTOPRIGHT;
                        }
                        if (bottom && left) {
                            return HTBOTTOMLEFT;
                        }
                        if (bottom && right) {
                            return HTBOTTOMRIGHT;
                        }
                        if (left) {
                            return HTLEFT;
                        }
                        if (right) {
                            return HTRIGHT;
                        }
                        if (top) {
                            return HTTOP;
                        }
                        if (bottom) {
                            return HTBOTTOM;
                        }
                    }

                    if (chromeRegions.captionAt(point)) {
                        return HTCAPTION;
                    }

                    return HTCLIENT;
                }
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            case WM_SIZE: {
                if (wParam == SIZE_MINIMIZED) {
                    return 0;
                }

                i32 width = (i32)LOWORD(lParam);
                i32 height = (i32)HIWORD(lParam);

                if (width > 0 && height > 0) {
                    pixels = Size{(f32)width, (f32)height};
                    logical = logicalFromPixels();
                    frameNeeded = true;
                    emitResize();
                }

                return 0;
            }
            case WM_DPICHANGED: {
                UINT newDpi = HIWORD(wParam) ? (UINT)HIWORD(wParam) : (UINT)LOWORD(wParam);

                if (newDpi) {
                    dpi = newDpi;
                }

                // The suggested rectangle is physical; applying it keeps the
                // window on the new monitor's scale. A synthetic message may
                // pass lParam = 0 to change only the reported scale.
                if (lParam) {
                    auto suggested = (RECT const*)lParam;

                    SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
                }

                refreshClient();
                frameNeeded = true;
                emitResize();

                return 0;
            }
            case WM_GETOBJECT: {
                if (uia != nullptr) {
                    i64 result = 0;

                    if (win32UiaHandleGetObject(uia, hwnd, (u64)wParam, (i64)lParam, result)) {
                        return (LRESULT)result;
                    }
                }

                return DefWindowProcW(hwnd, msg, wParam, lParam);
            }
            case WM_PAINT:
                paint();
                return 0;
            case WM_ERASEBKGND:
                // present()/WM_PAINT cover the whole client area.
                return 1;
            case WM_CLOSE:
                quit = true;
                emit(Event{EventType::Quit});
                return 0;
            case WM_DESTROY:
                // The window handle stays for teardown: a synthetic WM_DESTROY
                // does not destroy the real window, and a real one still needs
                // the subclass data released from the matching DC.
                quit = true;
                destroyed = true;
                emit(Event{EventType::Quit});
                return 0;
            case WM_SETCURSOR:
                // Windows asks the window which cursor to show; answer for the
                // client area with the shape the view tree requested and
                // re-apply it, because it resets the cursor on every mouse
                // move. Custom-chrome resize margins get the matching system
                // cursor; other non-client areas keep the class cursor.
                if (LOWORD(lParam) == HTCLIENT) {
                    applyCursor();
                    return TRUE;
                }
                if (customChrome) {
                    switch (LOWORD(lParam)) {
                        case HTLEFT:
                        case HTRIGHT:
                            SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_SIZEWE));
                            return TRUE;
                        case HTTOP:
                        case HTBOTTOM:
                            SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_SIZENS));
                            return TRUE;
                        case HTTOPLEFT:
                        case HTBOTTOMRIGHT:
                            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32642)));
                            return TRUE;
                        case HTTOPRIGHT:
                        case HTBOTTOMLEFT:
                            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32643)));
                            return TRUE;
                        default:
                            break;
                    }
                }

                return DefWindowProcW(hwnd, msg, wParam, lParam);
            case WM_MOUSEMOVE: {
                Event event;

                event.type = EventType::MouseMove;
                event.pos = mousePoint(lParam, scale());
                event.mods = modsNow();
                emit(event);
                return 0;
            }
            case WM_LBUTTONDOWN:
            case WM_MBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_XBUTTONDOWN: {
                Event event;

                event.type = EventType::MouseDown;
                event.pos = mousePoint(lParam, scale());
                event.button = buttonFromMessage(msg, wParam);
                event.mods = modsNow();
                emit(event);
                return msg == WM_XBUTTONDOWN ? TRUE : 0;
            }
            case WM_LBUTTONUP:
            case WM_MBUTTONUP:
            case WM_RBUTTONUP:
            case WM_XBUTTONUP: {
                Event event;

                event.type = EventType::MouseUp;
                event.pos = mousePoint(lParam, scale());
                event.button = buttonFromMessage(msg, wParam);
                event.mods = modsNow();
                emit(event);
                return msg == WM_XBUTTONUP ? TRUE : 0;
            }
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
            case pointerWheel:
            case pointerHWheel: {
                POINT point{(i32)(short)LOWORD(lParam), (i32)(short)HIWORD(lParam)};

                ScreenToClient(hwnd, &point);

                auto delta = (f32)(i32)(short)HIWORD(wParam) / (f32)WHEEL_DELTA;
                Event event;

                event.type = EventType::Wheel;
                event.pos = Point{(f32)point.x / scale(), (f32)point.y / scale()};
                event.wheel = msg == WM_MOUSEWHEEL || msg == pointerWheel
                                  ? Point{0.0f, delta}
                                  : Point{delta, 0.0f};
                event.mods = modsNow();
                emit(event);
                return 0;
            }
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                Event event;

                event.type = EventType::KeyDown;
                event.key = Win32Host::keyFromVirtualKey(static_cast<u32>(wParam));
                event.mods = modsNow();
                // The keyboard layout decides the character: a Russian layout
                // types Cyrillic here, and Shift produces the uppercase form.
                lastKeyTextLength = keyText(static_cast<UINT>(wParam), static_cast<UINT>((lParam >> 16) & 0xFFu), lastKeyText, sizeof(lastKeyText));
                event.text = stl::StringView(lastKeyText, static_cast<size_t>(lastKeyTextLength));
                emit(event);
                return 0;
            }
            case WM_KEYUP:
            case WM_SYSKEYUP: {
                Event event;

                event.type = EventType::KeyUp;
                event.key = Win32Host::keyFromVirtualKey(static_cast<u32>(wParam));
                event.mods = modsNow();
                emit(event);
                return 0;
            }
            case WM_IME_STARTCOMPOSITION: {
                Event event;

                event.type = EventType::CompositionStart;
                textLength = 0;
                event.text = stl::StringView(textBuffer, static_cast<size_t>(0));
                emit(event);
                return 0;
            }
            case WM_IME_COMPOSITION: {
                if ((lParam & GCS_RESULTSTR) != 0) {
                    HIMC context = ImmGetContext(hwnd);

                    if (context != nullptr) {
                        const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);

                        if (bytes > 0) {
                            wchar_t wide[64];
                            const LONG room = bytes < static_cast<LONG>(sizeof(wide)) ? bytes : static_cast<LONG>(sizeof(wide));
                            const LONG copied = ImmGetCompositionStringW(context, GCS_RESULTSTR, wide, room);

                            textLength = 0;

                            const LONG units = copied / static_cast<LONG>(sizeof(wchar_t));

                            for (LONG i = 0; i < units; ++i) {
                                u32 codepoint = static_cast<u32>(static_cast<u16>(wide[i]));

                                if (codepoint >= 0xD800u && codepoint <= 0xDBFFu && i + 1 < units) {
                                    const u32 low = static_cast<u32>(static_cast<u16>(wide[i + 1]));

                                    if (low >= 0xDC00u && low <= 0xDFFFu) {
                                        codepoint = 0x10000u + ((codepoint - 0xD800u) << 10) + (low - 0xDC00u);
                                        ++i;
                                    }
                                }

                                if (textLength + 4u < sizeof(textBuffer)) {
                                    textLength += utf8Encode(codepoint, textBuffer + textLength);
                                }
                            }

                            Event event;

                            event.type = EventType::CompositionCommit;
                            event.text = stl::StringView(textBuffer, static_cast<size_t>(textLength));
                            emit(event);
                        }

                        ImmReleaseContext(hwnd, context);
                    }
                }
                return 0;
            }
            case WM_IME_ENDCOMPOSITION: {
                Event event;

                event.type = EventType::CompositionCancel;
                textLength = 0;
                event.text = stl::StringView(textBuffer, static_cast<size_t>(0));
                emit(event);
                return 0;
            }
            case WM_IME_CHAR: {
                emitChar(static_cast<u32>(static_cast<u16>(wParam)));
                return 0;
            }
            case WM_CHAR: {
                // Win/Super chords are desktop shortcuts (Win+Space switches
                // keyboard layouts); never feed their character to a field.
                if (hasMod(modsNow(), Mods::Super)) {
                    return 0;
                }

                const u32 codepoint = static_cast<u32>(static_cast<u16>(wParam));

                // Control characters are editing keys (Enter, Tab, Backspace) and
                // already arrived as KeyDown.
                if (codepoint < 0x20u || codepoint == 0x7Fu) {
                    return 0;
                }

                emitChar(codepoint);
                return 0;
            }
            case WM_UNICHAR: {
                if (wParam == 0xFFFFu) {
                    // UNICODE_NOCHAR: answer TRUE to say this window wants text.
                    return TRUE;
                }

                emitChar(static_cast<u32>(wParam));
                return 0;
            }
            case WM_IME_SETCONTEXT:
            case WM_IME_REQUEST:
            case WM_IME_NOTIFY:
            case WM_IME_SELECT:
            case WM_IME_COMPOSITIONFULL:
            case WM_SYSCHAR:
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    bool Win32Host::Impl::createGl() {
        if (!hwnd || !windowDc) {
            return false;
        }

        glLib = LoadLibraryW(L"opengl32.dll");

        if (!glLib) {
            return false;
        }

        auto wglCreateContext = (HGLRC(WINAPI*)(HDC))GetProcAddress(glLib, "wglCreateContext");

        wglMakeCurrent = (BOOL(WINAPI*)(HDC, HGLRC))GetProcAddress(glLib, "wglMakeCurrent");
        wglDeleteContext = (BOOL(WINAPI*)(HGLRC))GetProcAddress(glLib, "wglDeleteContext");
        wglGetProcAddress = (void*(WINAPI*)(char const*))GetProcAddress(glLib, "wglGetProcAddress");

        if (!wglCreateContext || !wglMakeCurrent || !wglDeleteContext) {
            return false;
        }

        PIXELFORMATDESCRIPTOR format{};

        format.nSize = sizeof(format);
        format.nVersion = 1;
        format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        format.iPixelType = PFD_TYPE_RGBA;
        format.cColorBits = 32;
        format.cAlphaBits = 8;
        format.cDepthBits = 24;
        format.cStencilBits = 8;
        format.iLayerType = PFD_MAIN_PLANE;

        int pixelFormat = ChoosePixelFormat(windowDc, &format);

        if (!pixelFormat || !SetPixelFormat(windowDc, pixelFormat, &format)) {
            return false;
        }

        // A legacy context must exist before wglCreateContextAttribsARB can be
        // resolved on drivers that only export it for a current context.
        HGLRC legacy = wglCreateContext(windowDc);

        if (!legacy) {
            return false;
        }

        if (!wglMakeCurrent(windowDc, legacy)) {
            wglDeleteContext(legacy);
            return false;
        }

        legacyGl = legacy;

        if (wglGetProcAddress) {
            using CreateAttribsFn = HGLRC(WINAPI*)(HDC, HGLRC, int const*);
            auto createAttribs = (CreateAttribsFn)wglGetProcAddress("wglCreateContextAttribsARB");

            if (createAttribs) {
                int const forwardCompatible[] = {
                    wglContextMajorVersion,
                    3,
                    wglContextMinorVersion,
                    3,
                    wglContextProfileMask,
                    wglContextCoreProfileBit,
                    wglContextFlags,
                    wglContextForwardCompatibleBit,
                    0,
                };
                int const coreOnly[] = {
                    wglContextMajorVersion,
                    3,
                    wglContextMinorVersion,
                    3,
                    wglContextProfileMask,
                    wglContextCoreProfileBit,
                    0,
                };
                HGLRC core = createAttribs(windowDc, nullptr, forwardCompatible);

                if (!core) {
                    core = createAttribs(windowDc, nullptr, coreOnly);
                }

                if (core && wglMakeCurrent(windowDc, core)) {
                    wglDeleteContext(legacy);
                    legacyGl = nullptr;
                    coreGl = core;
                    glCore = true;
                } else if (core) {
                    wglDeleteContext(core);
                }
            }
        }

        glOk = true;

        auto getString = (GlGetStringFn)proc("glGetString");

        if (getString) {
            auto version = getString(glVersionEnum);

            if (version) {
                size_t i = 0;

                while (i + 1 < sizeof(glVersion) && version[i]) {
                    glVersion[i] = (char)version[i];
                    ++i;
                }

                glVersion[i] = 0;
            }
        }

        return true;
    }

    void* Win32Host::Impl::proc(char const* name) {
        if (!name) {
            return nullptr;
        }

        if (wglGetProcAddress) {
            void* address = wglGetProcAddress(name);

            // wglGetProcAddress reports failure as 0, 1, 2, 3 or -1.
            if (address && address != (void*)1 && address != (void*)2 && address != (void*)3 && address != (void*)-1) {
                return address;
            }
        }

        if (glLib) {
            FARPROC address = GetProcAddress(glLib, name);

            if (address) {
                return (void*)address;
            }
        }

        return nullptr;
    }

    bool Win32Host::Impl::makeGlCurrent() {
        if (!windowDc || !wglMakeCurrent) {
            return false;
        }

        HGLRC context = coreGl ? coreGl : legacyGl;

        if (!context) {
            return false;
        }

        return wglMakeCurrent(windowDc, context) != FALSE;
    }

    void Win32Host::Impl::destroyGl() {
        if (!glLib) {
            return;
        }

        if (wglMakeCurrent) {
            wglMakeCurrent(nullptr, nullptr);
        }

        if (wglDeleteContext) {
            if (coreGl) {
                wglDeleteContext(coreGl);
                coreGl = nullptr;
            }
            if (legacyGl) {
                wglDeleteContext(legacyGl);
                legacyGl = nullptr;
            }
        }

        glOk = false;
        glCore = false;
        wglGetProcAddress = nullptr;
        wglMakeCurrent = nullptr;
        wglDeleteContext = nullptr;
        FreeLibrary(glLib);
        glLib = nullptr;
        glVersion[0] = 0;
    }

    Win32Host::Win32Host(HostConfig const& config)
        : Win32Host(OwnPool{}, config) {
    }

    Win32Host::Win32Host(OwnPool, HostConfig const& config)
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr()) {
        init(config);
    }

    Win32Host::Win32Host(stl::ObjPool* pool, HostConfig const& config)
        // The host holds a reference to the caller's pool: the window cannot
        // outlive the arena it lives in.
        : ownedPool_(pool)
        , pool_(pool) {
        init(config);
    }

    void Win32Host::init(HostConfig const& config) {
        Size requested = config.size;

        // A zero or negative request would make AdjustWindowRect and the DIB
        // arithmetic meaningless; fall back to the HostConfig default.
        if (!(requested.w > 0.0f)) {
            requested.w = 1024.0f;
        }
        if (!(requested.h > 0.0f)) {
            requested.h = 768.0f;
        }

        impl_ = pool_->make<Impl>();
        impl_->logical = requested;
        impl_->pixels = requested;
        impl_->dpi = 96;
        impl_->clipboardSeam = config.clipboard;
        impl_->customChrome = config.chrome == WindowChrome::Custom;

        enableDpiAwareness();

        HINSTANCE instance = GetModuleHandleW(nullptr);

        if (!Impl::ensureClass()) {
            return;
        }

        impl_->dpi = systemDpi();

        int clientWidth = logicalToPixels(requested.w, impl_->dpi);
        int clientHeight = logicalToPixels(requested.h, impl_->dpi);
        // WS_OVERLAPPEDWINDOW carries no WS_VISIBLE: the host never shows its
        // window unless the app asks for it.
        DWORD style = WS_OVERLAPPEDWINDOW;
        RECT rect{0, 0, clientWidth, clientHeight};

        // Custom chrome makes the client rectangle equal the whole window in
        // WM_NCCALCSIZE, so the outer size stays the requested client size.
        if (!impl_->customChrome && !adjustWindowRect(rect, style, 0, impl_->dpi)) {
            return;
        }

        wchar_t title[256];

        wideTitle(config.title, title);

        HWND hwnd = CreateWindowExW(0, windowClassName, title, style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, impl_);

        if (!hwnd) {
            return;
        }

        impl_->hwnd = hwnd;

        if (impl_->customChrome) {
            applyCustomFrameAttributes(hwnd);
        }

        impl_->windowDc = GetDC(hwnd);
        impl_->dpi = windowDpi(hwnd, impl_->windowDc);
        // CreateWindow only knows the requested window rectangle; once the
        // window's real DPI is known, resize so the client area is exactly
        // config.size logical pixels.
        impl_->resizeToLogical(requested);
        impl_->refreshClient();
        impl_->frameNeeded = true;
        // A real system clipboard is available now: Ctrl+C/X/V cross
        // applications instead of staying in-process.
        if (impl_->clipboardSeam != nullptr) {
            impl_->clipboardSeam->install(&clipboardRead, &clipboardWrite, hwnd);
        }
    }

    Win32Host::~Win32Host() {
        if (!impl_) {
            return;
        }

        if (impl_->clipboardSeam != nullptr) {
            impl_->clipboardSeam->uninstall(impl_->hwnd);
        }

        if (impl_->uia != nullptr) {
            win32UiaDestroy(impl_->uia);
            impl_->uia = nullptr;
        }

        // The windowed surface borrows the context and DC, so its destructor has
        // to run before destroyGl() tears them down; the memory stays in the pool.
        if (impl_->glSurface != nullptr) {
            stl::destruct(impl_->glSurface);
            impl_->glSurface = nullptr;
        }

        impl_->destroyGl();

        if (impl_->windowDc) {
            if (impl_->hwnd) {
                ReleaseDC(impl_->hwnd, impl_->windowDc);
            }
            impl_->windowDc = nullptr;
        }

        if (impl_->hwnd && impl_->windowIcon != nullptr && IsWindow(impl_->hwnd)) {
            // The window class is shared for the process lifetime. Do not leave
            // the class pointing at an icon that is destroyed with this host.
            if (GetClassLongPtrW(impl_->hwnd, GCLP_HICON) == reinterpret_cast<ULONG_PTR>(impl_->windowIcon)) {
                SetClassLongPtrW(impl_->hwnd, GCLP_HICON, 0);
            }
            if (GetClassLongPtrW(impl_->hwnd, GCLP_HICONSM) == reinterpret_cast<ULONG_PTR>(impl_->windowIcon)) {
                SetClassLongPtrW(impl_->hwnd, GCLP_HICONSM, 0);
            }
        }

        if (impl_->hwnd) {
            if (IsWindow(impl_->hwnd)) {
                DestroyWindow(impl_->hwnd);
            }
            impl_->hwnd = nullptr;
        }

        if (impl_->windowIcon != nullptr) {
            DestroyIcon(impl_->windowIcon);
            impl_->windowIcon = nullptr;
        }

        impl_->deleteDib();

        // impl_ belongs to the pool; everything the platform handed out is
        // released above.
        impl_ = nullptr;
    }

    void Win32Host::setCursor(Cursor cursor) {
        if (!impl_) {
            return;
        }

        impl_->requestedCursor = cursor;

        // Apply immediately so the change is visible before the next mouse
        // move; a repeated identical request makes no system call.
        if (impl_->hwnd != nullptr && impl_->appliedCursor != cursor) {
            impl_->applyCursor();
        }
    }

    Cursor Win32Host::appliedCursor() const noexcept {
        return impl_ ? impl_->appliedCursor : Cursor::Arrow;
    }

    u64 Win32Host::cursorApplyCount() const noexcept {
        return impl_ ? impl_->cursorApplies : 0;
    }

    bool Win32Host::available() const noexcept {
        return impl_ && impl_->hwnd && !impl_->destroyed;
    }

    void* Win32Host::windowHandle() const noexcept {
        return impl_ ? impl_->hwnd : nullptr;
    }

    void Win32Host::setWindowTitle(stl::StringView title) noexcept {
        if (!impl_ || impl_->hwnd == nullptr || !IsWindow(impl_->hwnd)) {
            return;
        }

        wchar_t wide[256];

        wideTitle(title, wide);
        SetWindowTextW(impl_->hwnd, wide);
    }

    void Win32Host::setWindowIcon(u32 width, u32 height, u8 const* rgba) noexcept {
        if (!impl_ || impl_->hwnd == nullptr || rgba == nullptr || width == 0u || height == 0u) {
            return;
        }

        HICON icon = createWindowIcon(width, height, rgba);
        if (icon == nullptr) {
            return;
        }

        // The Windows 11 shell can ask for the window class icon rather than
        // the per-window WM_SETICON icon, and then falls back to the generic
        // blank-document glyph when the class has none. Publish both the
        // per-window and class icons, keeping the handles alive for the host.
        SetClassLongPtrW(impl_->hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(icon));
        SetClassLongPtrW(impl_->hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(icon));
        SendMessageW(impl_->hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(impl_->hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        if (impl_->windowIcon != nullptr && impl_->windowIcon != icon) {
            DestroyIcon(impl_->windowIcon);
        }
        impl_->windowIcon = icon;
    }

    Size Win32Host::size() const noexcept {
        return impl_ ? impl_->logical : Size{};
    }

    Size Win32Host::pixelSize() const noexcept {
        return impl_ ? impl_->pixels : Size{};
    }

    bool Win32Host::customChrome() const noexcept {
        return impl_ != nullptr && impl_->customChrome && impl_->hwnd != nullptr;
    }

    void Win32Host::setChromeRegions(ChromeRegions const& regions) noexcept {
        if (impl_ == nullptr) {
            return;
        }

        impl_->chromeRegions = regions;

        if (impl_->chromeRegions.interactiveCount > 16u) {
            impl_->chromeRegions.interactiveCount = 16u;
        }
    }

    void Win32Host::minimizeWindow() noexcept {
        if (impl_ != nullptr && impl_->hwnd != nullptr) {
            ShowWindow(impl_->hwnd, SW_MINIMIZE);
        }
    }

    void Win32Host::toggleMaximizeWindow() noexcept {
        if (impl_ != nullptr && impl_->hwnd != nullptr) {
            ShowWindow(impl_->hwnd, IsZoomed(impl_->hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        }
    }

    void Win32Host::closeWindow() noexcept {
        if (impl_ != nullptr && impl_->hwnd != nullptr) {
            PostMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
        }
    }

    bool Win32Host::windowMaximized() const noexcept {
        return impl_ != nullptr && impl_->hwnd != nullptr && IsZoomed(impl_->hwnd) != 0;
    }

    void Win32Host::show() noexcept {
        if (!impl_ || !impl_->hwnd || impl_->destroyed) {
            return;
        }

        ShowWindow(impl_->hwnd, SW_SHOWNORMAL);
        UpdateWindow(impl_->hwnd);
    }

    void Win32Host::showNoActivate() noexcept {
        if (!impl_ || !impl_->hwnd || impl_->destroyed) {
            return;
        }

        ShowWindow(impl_->hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(impl_->hwnd);
    }

    Win32Host::Capture Win32Host::captureClientArea(stl::Buffer& rgba, bool preferWindow) noexcept {
        Capture capture;

        if (!impl_ || !impl_->hwnd || impl_->destroyed || !impl_->windowDc) {
            return capture;
        }

        RECT client;

        if (!GetClientRect(impl_->hwnd, &client)) {
            return capture;
        }

        const i32 width = client.right - client.left;
        const i32 height = client.bottom - client.top;

        if (width <= 0 || height <= 0) {
            return capture;
        }

        // Scratch top-down 32bpp DIB: GDI readback, then BGRA -> RGBA decode.
        BITMAPINFO info{};

        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP scratch = CreateDIBSection(impl_->windowDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);

        if (!scratch || !bits) {
            if (scratch) {
                DeleteObject(scratch);
            }

            return capture;
        }

        HDC scratchDc = CreateCompatibleDC(impl_->windowDc);

        if (!scratchDc) {
            DeleteObject(scratch);
            return capture;
        }

        HGDIOBJ old = SelectObject(scratchDc, scratch);
        bool copied = false;

        if (preferWindow) {
            copied = BitBlt(scratchDc, 0, 0, width, height, impl_->windowDc, 0, 0, SRCCOPY) != FALSE;
            capture.fromWindow = copied;
        }

        if (!copied) {
            copied = impl_->blitTo(scratchDc, width, height);
            capture.fromWindow = false;
        }

        if (copied) {
            rgba.zero((size_t)width * (size_t)height * 4u);

            u8* dst = static_cast<u8*>(rgba.mutData());
            const u8* src = static_cast<const u8*>(bits);
            const u8* first = src;
            bool varied = false;

            for (i32 y = 0; y < height; ++y) {
                for (i32 x = 0; x < width; ++x) {
                    dst[0] = src[2];
                    dst[1] = src[1];
                    dst[2] = src[0];
                    dst[3] = src[3];

                    if (!varied && (src[0] != first[0] || src[1] != first[1] || src[2] != first[2])) {
                        varied = true;
                    }

                    dst += 4;
                    src += 4;
                }
            }

            capture.canvas = Canvas{width, height, width * 4, static_cast<u8*>(rgba.mutData())};
            capture.varied = varied;
        }

        SelectObject(scratchDc, old);
        DeleteDC(scratchDc);
        DeleteObject(scratch);

        return capture;
    }

    bool Win32Host::writeBmp(stl::StringView utf8Path, Canvas const& canvas) noexcept {
        if (utf8Path.empty() || canvas.empty()) {
            return false;
        }

        wchar_t path[1024];
        const int length = MultiByteToWideChar(CP_UTF8, 0, (char const*)utf8Path.data(), (int)utf8Path.length(), path, 1023);

        if (length <= 0) {
            return false;
        }

        path[length] = 0;

        const i32 width = canvas.width;
        const i32 height = canvas.height;
        const u32 rowBytes = (u32)width * 3u;
        const u32 stride = (rowBytes + 3u) & ~3u;
        const u32 imageBytes = stride * (u32)height;
        const u32 fileBytes = 54u + imageBytes;

        u8 header[54] = {};

        header[0] = (u8)'B';
        header[1] = (u8)'M';
        putLittleU32(header + 2, fileBytes);
        putLittleU32(header + 10, 54u);          // pixel data offset
        putLittleU32(header + 14, 40u);          // BITMAPINFOHEADER
        putLittleU32(header + 18, (u32)width);
        putLittleU32(header + 22, (u32)height);  // positive: bottom-up rows
        putLittleU16(header + 26, 1u);           // planes
        putLittleU16(header + 28, 24u);          // bits per pixel
        putLittleU32(header + 34, imageBytes);
        putLittleU32(header + 38, 2835u);        // 72 dpi
        putLittleU32(header + 42, 2835u);

        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }

        DWORD written = 0;
        bool ok = WriteFile(file, header, 54, &written, nullptr) != FALSE && written == 54u;

        stl::Buffer row;

        row.zero(stride);

        for (i32 y = height - 1; ok && y >= 0; --y) {
            u8* out = static_cast<u8*>(row.mutData());
            const u8* src = canvas.row(y);

            for (i32 x = 0; x < width; ++x) {
                out[(size_t)x * 3u + 0u] = src[2];
                out[(size_t)x * 3u + 1u] = src[1];
                out[(size_t)x * 3u + 2u] = src[0];
                src += 4;
            }

            ok = WriteFile(file, out, stride, &written, nullptr) != FALSE && written == stride;
        }

        CloseHandle(file);

        if (!ok) {
            DeleteFileW(path);
        }

        return ok;
    }

    f32 Win32Host::dpiScale() const noexcept {
        return impl_ ? impl_->scale() : 1.0f;
    }

    bool Win32Host::poll(Event& event) {
        if (!impl_) {
            return false;
        }

        if (impl_->hasPending) {
            event = impl_->pending;
            impl_->hasPending = false;
            return true;
        }

        if (!impl_->hwnd || impl_->destroyed) {
            return false;
        }

        MSG msg;

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                impl_->quit = true;
                event = Event{};
                event.type = EventType::Quit;
                return true;
            }

            TranslateMessage(&msg);
            DispatchMessageW(&msg);

            if (impl_->hasPending) {
                event = impl_->pending;
                impl_->hasPending = false;
                return true;
            }
        }

        return false;
    }

    namespace {
    // Both platform waits are sliced: while they block, the owner can still run
    // work that is not an event (a fiber executor's queued continuations).
    constexpr DWORD waitSliceMs = 8;
}

bool Win32Host::wait(u64 deadlineUs) {
        if (!impl_) {
            return false;
        }

        for (;;) {
            if (impl_->hasPending) {
                return true;
            }

            if (!impl_->hwnd || impl_->destroyed) {
                return false;
            }

            MSG msg;

            // Readiness, not delivery: PeekMessage with PM_NOREMOVE leaves the
            // message queued for poll(), which is what the Host contract asks
            // for.
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE)) {
                return true;
            }

            if (deadlineUs == cx::noWaitUs) {
                return false;
            }

            // The wait is sliced so the owner can run work that is not an event:
            // an idle window still ticks its fiber executor, and a continuation
            // that arrived while nobody was watching returns from wait instead of
            // sitting in the queue until the user moves the mouse.
            DWORD timeout = waitSliceMs;

            if (deadlineUs != cx::foreverUs) {
                u64 now = cx::nowUs();

                if (now >= deadlineUs) {
                    return false;
                }

                // Round up: a one-millisecond timeout that expired early would
                // return before the deadline and make a caller spin.
                u64 left = deadlineUs - now;
                u64 ms = (left + 999u) / 1000u;

                if (ms < waitSliceMs) {
                    timeout = (DWORD)ms;
                }
            }

            // MWMO_INPUTAVAILABLE: a message already seen by an earlier
            // PeekMessage still counts as input, so wait cannot miss it and
            // then block for the whole timeout.
            DWORD res = MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

            if (res == WAIT_FAILED) {
                return false;
            }
            if (res == WAIT_TIMEOUT) {
                if (runWaitHook()) {
                    return true;
                }

                if (deadlineUs != cx::foreverUs && cx::nowUs() >= deadlineUs) {
                    return false;
                }

                continue;
            }
            // Input is ready: loop, PeekMessage reports it and wait returns
            // without consuming it.
        }
    }

    void Win32Host::present(Canvas const& canvas) {
        if (!impl_) {
            return;
        }

        ++impl_->presents;
        impl_->frameNeeded = false;

        if (!impl_->hwnd || impl_->destroyed || canvas.empty() || !impl_->ensureDib(canvas.width, canvas.height)) {
            return;
        }

        impl_->copyCanvas(canvas);

        if (impl_->windowDc) {
            impl_->blit(impl_->windowDc);
        }
    }

    void Win32Host::present(Canvas const& canvas, Damage const& damage) {
        if (!impl_) {
            return;
        }

        // A partial present is a pure 1:1 BitBlt. When the canvas is not exactly
        // the client's pixel rectangle (the scale mismatch the full present
        // stretches, or a window still being resized) the whole frame goes
        // through the full path instead of blitting the wrong pixels.
        if (canvas.empty() || canvas.width != impl_->dibWidth || canvas.height != impl_->dibHeight ||
            canvas.width != static_cast<i32>(impl_->pixels.w) ||
            canvas.height != static_cast<i32>(impl_->pixels.h)) {
            present(canvas);

            return;
        }

        Rect rects[Damage::maxRects];
        const u32 count = pixelDamage(damage, canvas.width, canvas.height, rects);

        if (!impl_->hwnd || impl_->destroyed || count == 0) {
            return;
        }

        ++impl_->presents;
        impl_->frameNeeded = false;

        impl_->copyCanvasDamage(canvas, rects, count);

        if (impl_->windowDc) {
            impl_->blitDamage(impl_->windowDc, rects, count);
        }
    }

    bool Win32Host::enableGl() noexcept {
        if (!impl_ || !impl_->hwnd || impl_->destroyed) {
            return false;
        }

        if (!ensureGl()) {
            return false;
        }

        if (impl_->glSurface == nullptr) {
            // Pool memory, destructor called from the host's dtor: the surface
            // borrows the window's context and DC, so it cannot outlive them.
            auto* surface = new (pool_->allocate(sizeof(Win32WindowGlSurface))) Win32WindowGlSurface(*this);

            if (!surface->init() || !gl::ensureLoaded(surface->getProcAddress())) {
                stl::destruct(surface);

                return false;
            }

            impl_->glSurface = surface;
        }

        return true;
    }

    gl::GlSurface* Win32Host::glSurface() noexcept {
        return impl_ != nullptr ? impl_->glSurface : nullptr;
    }

    bool Win32Host::glReady() const noexcept {
        return impl_ != nullptr && impl_->glSurface != nullptr && impl_->glOk;
    }

    bool Win32Host::readGlPixels(stl::Buffer& rgba) noexcept {
        if (!impl_ || !impl_->glOk || impl_->glSurface == nullptr || !impl_->makeGlCurrent()) {
            return false;
        }

        gl::Api& gl = gl::api();

        if (!gl.valid() || gl.ReadPixels == nullptr || gl.BindFramebuffer == nullptr) {
            return false;
        }

        const i32 width = impl_->pixels.w > 0.0f ? static_cast<i32>(impl_->pixels.w + 0.5f) : 0;
        const i32 height = impl_->pixels.h > 0.0f ? static_cast<i32>(impl_->pixels.h + 0.5f) : 0;

        if (width <= 0 || height <= 0) {
            return false;
        }

        const size_t stride = static_cast<size_t>(width) * 4u;
        const size_t bytes = stride * static_cast<size_t>(height);

        rgba.grow(bytes);
        u8* data = static_cast<u8*>(rgba.mutData());

        // The window's default framebuffer is double buffered and the renderer
        // has just drawn, so the back buffer holds the frame; the frame is read
        // before swap() discards it.
        gl.BindFramebuffer(gl::Framebuffer, 0);
        gl.ReadPixels(0, 0, width, height, gl::Rgba, gl::UnsignedByte, data);

        if (gl.GetError() != gl::NoError) {
            return false;
        }

        // glReadPixels is bottom-up; Canvas and the BMP writer are top-down.
        for (i32 y = 0; y < height / 2; ++y) {
            u8* top = data + static_cast<size_t>(y) * stride;
            u8* bottom = data + static_cast<size_t>(height - 1 - y) * stride;

            for (size_t i = 0; i < stride; ++i) {
                const u8 tmp = top[i];

                top[i] = bottom[i];
                bottom[i] = tmp;
            }
        }

        // grow() only reserves capacity; publish the image length as well.
        rgba.seekAbsolute(bytes);

        return true;
    }

    bool Win32Host::quitRequested() const noexcept {
        return impl_ && impl_->quit;
    }

    bool Win32Host::frameNeeded() const noexcept {
        return impl_ && impl_->frameNeeded;
    }

    void Win32Host::clearFrameNeeded() noexcept {
        if (impl_) {
            impl_->frameNeeded = false;
        }
    }

    bool Win32Host::ensureGl() noexcept {
        if (!impl_ || !impl_->hwnd) {
            return false;
        }

        if (!impl_->glTried) {
            impl_->glTried = true;
            impl_->glOk = impl_->createGl();
        }

        if (!impl_->glOk) {
            return false;
        }

        return impl_->makeGlCurrent();
    }

    bool Win32Host::glAvailable() const noexcept {
        return impl_ && impl_->glOk;
    }

    bool Win32Host::glCore() const noexcept {
        return impl_ && impl_->glCore;
    }

    stl::StringView Win32Host::glVersion() const noexcept {
        if (!impl_ || !impl_->glOk) {
            return {};
        }

        size_t len = 0;

        while (len < sizeof(impl_->glVersion) && impl_->glVersion[len]) {
            ++len;
        }

        return stl::StringView((u8 const*)impl_->glVersion, len);
    }

    void* Win32Host::glProc(char const* name) noexcept {
        if (!impl_ || !impl_->glOk) {
            return nullptr;
        }

        return impl_->proc(name);
    }

    bool Win32Host::glMakeCurrent() noexcept {
        return impl_ && impl_->glOk && impl_->makeGlCurrent();
    }

    void Win32Host::glSwapBuffers() {
        if (impl_ && impl_->glOk && impl_->windowDc) {
            SwapBuffers(impl_->windowDc);
            ++impl_->glSwaps;
        }
    }

    u64 Win32Host::glSwapCount() const noexcept {
        return impl_ ? impl_->glSwaps : 0;
    }

    u64 Win32Host::presentCount() const noexcept {
        return impl_ ? impl_->presents : 0;
    }

    u64 Win32Host::presentedChecksum() const noexcept {
        if (!impl_) {
            return 0;
        }

        // A damage-limited present only copies the changed rectangles, so the
        // checksum of the retained DIB is rebuilt on demand instead of after
        // every partial copy (the full path keeps it current for free).
        if (impl_->checksumDirty) {
            impl_->checksum = impl_->hashDib();
            impl_->checksumDirty = false;
        }

        return impl_->checksum;
    }

    Color Win32Host::presentedPixel(i32 x, i32 y) const noexcept {
        if (!impl_ || !impl_->dibBits || x < 0 || y < 0 || x >= impl_->dibWidth || y >= impl_->dibHeight) {
            return Color{(u8)0, (u8)0, (u8)0, (u8)0};
        }

        const u8* pixel = impl_->dibBits + ((size_t)y * (size_t)impl_->dibWidth + (size_t)x) * 4u;

        return Color{pixel[2], pixel[1], pixel[0], pixel[3]};
    }

    bool Win32Host::enableUia(View const& root) noexcept {
        if (!impl_ || impl_->hwnd == nullptr) {
            return false;
        }

        if (impl_->uia != nullptr) {
            win32UiaPublish(impl_->uia, root, impl_->scale());

            return true;
        }

        impl_->uia = win32UiaCreate(pool_, root, impl_->hwnd, impl_->scale());

        return impl_->uia != nullptr;
    }

    void Win32Host::publishUia(View const& root) noexcept {
        if (impl_ != nullptr && impl_->uia != nullptr) {
            win32UiaPublish(impl_->uia, root, impl_->scale());
        }
    }

    bool Win32Host::uiaEnabled() const noexcept {
        return impl_ != nullptr && impl_->uia != nullptr;
    }

    bool Win32Host::takeUiaAction(View const*& target) noexcept {
        if (impl_ == nullptr || impl_->uia == nullptr) {
            return false;
        }

        const View* pending = win32UiaTakeAction(impl_->uia);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    bool Win32Host::takeUiaFocus(View const*& target) noexcept {
        if (impl_ == nullptr || impl_->uia == nullptr) {
            return false;
        }

        const View* pending = win32UiaTakeFocus(impl_->uia);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    bool Win32Host::takeUiaEdit(View const*& target, stl::Buffer& text) noexcept {
        if (impl_ == nullptr || impl_->uia == nullptr) {
            return false;
        }

        const View* pending = win32UiaTakeEdit(impl_->uia, text);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    bool Win32Host::takeUiaSelection(View const*& target, u32& start, u32& end) noexcept {
        if (impl_ == nullptr || impl_->uia == nullptr) {
            return false;
        }

        const View* pending = win32UiaTakeSelection(impl_->uia, start, end);

        if (pending == nullptr) {
            return false;
        }

        target = pending;

        return true;
    }

    void* Win32Host::uiaProvider() const noexcept {
        return impl_ != nullptr ? impl_->uia : nullptr;
    }

    u32 Win32Host::classRegistrationCount() noexcept {
        return stdAtomicFetch(&g_classRegistrations, stl::MemoryOrder::Acquire);
    }
}

#endif
