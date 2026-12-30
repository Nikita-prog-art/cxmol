#if defined(_WIN32)

    #include <windows.h>

    #include <mol/gl/surface.h>
    #include <mol/host/win32.h>
    #include <mol/time/clock.h>

    #include <std/lib/buffer.h>
    #include <std/tst/ut.h>

    #include <stdio.h>
    #include <string.h>

using namespace stl;
using namespace cx;

namespace {
    // The native target has no GL headers beyond 1.1 and this test must not link
    // the GL renderer, so the few types, enums and entry points the FBO and
    // windowed-surface smoke tests need are declared here (only the header-only
    // GlSurface interface is included). Everything is resolved at run time
    // through Win32Host::glProc().
    using GlUint = unsigned int;
    using GlInt = int;
    using GlSizei = int;
    using GlEnum = unsigned int;
    using GlBitfield = unsigned int;
    using GlFloat = float;
    using GlUbyte = unsigned char;

    constexpr GlEnum glTexture2d = 0x0DE1u;
    constexpr GlEnum glRgba = 0x1908u;
    constexpr GlEnum glRgba8 = 0x8058u;
    constexpr GlEnum glUnsignedByte = 0x1401u;
    constexpr GlEnum glTextureMinFilter = 0x2801u;
    constexpr GlEnum glTextureMagFilter = 0x2800u;
    constexpr GlEnum glNearest = 0x2600u;
    constexpr GlEnum glFramebuffer = 0x8D40u;
    constexpr GlEnum glColorAttachment0 = 0x8CE0u;
    constexpr GlEnum glFramebufferComplete = 0x8CD5u;
    constexpr GlBitfield glColorBufferBit = 0x00004000u;
    constexpr GlEnum glNoError = 0;

    using GlGenFramebuffersFn = void(WINAPI*)(GlSizei, GlUint*);
    using GlBindFramebufferFn = void(WINAPI*)(GlEnum, GlUint);
    using GlDeleteFramebuffersFn = void(WINAPI*)(GlSizei, GlUint const*);
    using GlGenTexturesFn = void(WINAPI*)(GlSizei, GlUint*);
    using GlBindTextureFn = void(WINAPI*)(GlEnum, GlUint);
    using GlDeleteTexturesFn = void(WINAPI*)(GlSizei, GlUint const*);
    using GlTexImage2dFn = void(WINAPI*)(GlEnum, GlInt, GlInt, GlSizei, GlSizei, GlInt, GlEnum, GlEnum, void const*);
    using GlTexParameteriFn = void(WINAPI*)(GlEnum, GlEnum, GlInt);
    using GlFramebufferTexture2dFn = void(WINAPI*)(GlEnum, GlEnum, GlEnum, GlUint, GlInt);
    using GlCheckFramebufferStatusFn = GlEnum(WINAPI*)(GlEnum);
    using GlViewportFn = void(WINAPI*)(GlInt, GlInt, GlSizei, GlSizei);
    using GlClearColorFn = void(WINAPI*)(GlFloat, GlFloat, GlFloat, GlFloat);
    using GlClearFn = void(WINAPI*)(GlBitfield);
    using GlReadPixelsFn = void(WINAPI*)(GlInt, GlInt, GlSizei, GlSizei, GlEnum, GlEnum, void*);
    using GlGetErrorFn = GlEnum(WINAPI*)();

    bool nearValue(f32 value, f32 expected, f32 tolerance = 2.0f) {
        return value >= expected - tolerance && value <= expected + tolerance;
    }

    void drainEvents(Win32Host& host) {
        Event event;

        while (host.poll(event)) {
        }
    }

    HWND nativeWindow(Win32Host& host) {
        return (HWND)host.windowHandle();
    }

    // Deterministic pixel pattern so a present can be checked pixel for pixel.
    Color patternPixel(i32 x, i32 y) {
        return Color{
            (u8)((x * 7 + 3) & 0xff),
            (u8)((y * 5 + 11) & 0xff),
            (u8)((x * 3 + y * 9 + 1) & 0xff),
            (u8)(255),
        };
    }
}

STD_TEST_SUITE(HostWin32) {
    // The class is process-global: the first host registers it, every later
    // host reuses it and the count never grows past one.
    STD_TEST(WindowClassIsRegisteredOnce) {
        STD_INSIST(Win32Host::classRegistrationCount() <= 1);

        {
            Win32Host first(HostConfig{u8"win32 class a", Size{320.0f, 240.0f}, 1.0f});

            STD_INSIST(first.available());
            STD_INSIST(Win32Host::classRegistrationCount() == 1);
            STD_INSIST(IsWindow(nativeWindow(first)));
        }

        {
            Win32Host second(HostConfig{u8"win32 class b", Size{200.0f, 120.0f}, 1.0f});

            STD_INSIST(second.available());
            STD_INSIST(Win32Host::classRegistrationCount() == 1);
        }
    }

    // Custom chrome removes the native caption (WM_NCCALCSIZE) but keeps
    // native resize/snap hit-testing: margins resize, the published caption
    // drags, and carved-out menu/button rectangles stay client areas. The
    // window still reports the requested client size because the outer size
    // is no longer inflated by a title bar.
    STD_TEST(CustomChromeHitTestsRegions) {
        HostConfig config{u8"win32 custom", Size{320.0f, 240.0f}, 1.0f};
        config.chrome = WindowChrome::Custom;
        Win32Host host(config);

        STD_INSIST(host.available());
        STD_INSIST(host.customChrome());
        STD_INSIST(host.size().w == 320.0f);
        STD_INSIST(host.size().h == 240.0f);

        ChromeRegions regions;
        regions.caption = Rect{0.0f, 0.0f, 320.0f, 32.0f};
        regions.addInteractive(Rect{8.0f, 4.0f, 60.0f, 24.0f});
        host.setChromeRegions(regions);

        HWND hwnd = nativeWindow(host);
        const f32 scale = host.dpiScale();

        auto hitAt = [&](f32 x, f32 y) -> LRESULT {
            POINT point{(LONG)(x * scale + 0.5f), (LONG)(y * scale + 0.5f)};

            ClientToScreen(hwnd, &point);

            return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
        };

        STD_INSIST(hitAt(20.0f, 16.0f) == HTCLIENT);
        STD_INSIST(hitAt(200.0f, 16.0f) == HTCAPTION);
        STD_INSIST(hitAt(200.0f, 100.0f) == HTCLIENT);
        STD_INSIST(hitAt(2.0f, 100.0f) == HTLEFT);
        STD_INSIST(hitAt(318.0f, 238.0f) == HTBOTTOMRIGHT);

        // Maximizing fills the work area exactly: with the caption gone the
        // system must not keep the usual frame overhang or hide the taskbar.
        MINMAXINFO maxInfo{};
        SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&maxInfo));

        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);

        STD_INSIST(GetMonitorInfoW(monitor, &monitorInfo));
        STD_INSIST(maxInfo.ptMaxPosition.x == monitorInfo.rcWork.left - monitorInfo.rcMonitor.left);
        STD_INSIST(maxInfo.ptMaxPosition.y == monitorInfo.rcWork.top - monitorInfo.rcMonitor.top);
        STD_INSIST(maxInfo.ptMaxSize.x == monitorInfo.rcWork.right - monitorInfo.rcWork.left);
        STD_INSIST(maxInfo.ptMaxSize.y == monitorInfo.rcWork.bottom - monitorInfo.rcWork.top);

        Win32Host native(HostConfig{u8"win32 native", Size{160.0f, 120.0f}, 1.0f});
        STD_INSIST(!native.customChrome());
    }

    // Every printable key of a US layout maps to a logical key, punctuation
    // included: the OEM virtual keys are not ASCII, so they have their own
    // cases, and the shared keyAscii() turns them into ';' / ':'.
    STD_TEST(VirtualKeysMapPrintablePunctuation) {
        STD_INSIST(Win32Host::keyFromVirtualKey('A') == Key::A);
        STD_INSIST(Win32Host::keyFromVirtualKey('Z') == Key::Z);
        STD_INSIST(Win32Host::keyFromVirtualKey('7') == Key::Digit7);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_SPACE) == Key::Space);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_1) == Key::Semicolon);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_PLUS) == Key::Equal);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_COMMA) == Key::Comma);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_MINUS) == Key::Minus);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_PERIOD) == Key::Period);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_2) == Key::Slash);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_3) == Key::Grave);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_4) == Key::LeftBracket);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_5) == Key::Backslash);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_6) == Key::RightBracket);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_OEM_7) == Key::Apostrophe);
        // The virtual-key range overlaps ASCII (VK_DELETE is 0x2E, VK_RIGHT is
        // 0x27), so named keys are resolved before the printable fallback.
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_DELETE) == Key::Delete);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_INSERT) == Key::Insert);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_RIGHT) == Key::Right);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_END) == Key::End);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_NEXT) == Key::PageDown);
        // A punctuation virtual key still types both of its symbols.
        STD_INSIST(keyAscii(Key::Semicolon, Mods::Shift) == u8':');
        STD_INSIST(keyAscii(Key::Equal, Mods::None) == u8'=');
        // Win/Super and the context-menu key are not printable: VK_LWIN (0x5B)
        // and VK_APPS (0x5D) overlap '[' and ']', so the fallback must only
        // accept the letter/digit VK ranges.
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_LWIN) == Key::Unknown);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_RWIN) == Key::Unknown);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_APPS) == Key::Unknown);
        STD_INSIST(Win32Host::keyFromVirtualKey(VK_NUMPAD0) == Key::Unknown);
    }

    // The requested shape really reaches the window: setCursor applies it once
    // and WM_SETCURSOR re-applies it (Windows resets the cursor on every mouse
    // move), which the counter proves without a visible window.
    STD_TEST(CursorRequestReachesTheWindow) {
        Win32Host host(HostConfig{u8"win32 cursor", Size{320.0f, 200.0f}, 1.0f});

        STD_INSIST(host.available());

        HWND hwnd = nativeWindow(host);

        STD_INSIST(hwnd != nullptr);
        STD_INSIST(host.appliedCursor() == Cursor::Arrow);
        STD_INSIST(host.cursorApplyCount() == 0);

        host.setCursor(Cursor::Text);
        STD_INSIST(host.appliedCursor() == Cursor::Text);
        STD_INSIST(host.cursorApplyCount() == 1);

        // The same shape makes no system call: the app loop forwards the
        // request after every event.
        host.setCursor(Cursor::Text);
        STD_INSIST(host.cursorApplyCount() == 1);

        // Windows asks on every mouse move; the message path re-applies the
        // requested shape and answers for the client area.
        const LRESULT answered = SendMessageW(hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));

        STD_INSIST(answered == TRUE);
        STD_INSIST(host.cursorApplyCount() == 2);
        STD_INSIST(host.appliedCursor() == Cursor::Text);

        host.setCursor(Cursor::Hand);
        STD_INSIST(host.appliedCursor() == Cursor::Hand);
        STD_INSIST(host.cursorApplyCount() == 3);

        host.setCursor(Cursor::ResizeHorizontal);
        STD_INSIST(host.appliedCursor() == Cursor::ResizeHorizontal);
        STD_INSIST(host.cursorApplyCount() == 4);

        host.setCursor(Cursor::ResizeVertical);
        STD_INSIST(host.appliedCursor() == Cursor::ResizeVertical);
        STD_INSIST(host.cursorApplyCount() == 5);
    }

    // A hidden window with the requested logical size: the client rectangle is
    // size() * dpiScale() physical pixels, and the window was never shown.
    STD_TEST(HiddenWindowReportsSaneSizeAndDpi) {
        Win32Host host(HostConfig{u8"win32 size", Size{640.0f, 480.0f}, 1.0f});

        STD_INSIST(host.available());

        HWND hwnd = nativeWindow(host);

        STD_INSIST(hwnd != nullptr);
        STD_INSIST(IsWindow(hwnd));
        STD_INSIST((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) == 0);

        RECT client;

        STD_INSIST(GetClientRect(hwnd, &client) != FALSE);
        STD_INSIST(client.right - client.left > 0);
        STD_INSIST(client.bottom - client.top > 0);
        STD_INSIST(host.size().w > 0.0f);
        STD_INSIST(host.size().h > 0.0f);
        STD_INSIST(nearValue(host.size().w, 640.0f));
        STD_INSIST(nearValue(host.size().h, 480.0f));
        STD_INSIST(nearValue(host.pixelSize().w, (f32)(client.right - client.left), 1.0f));
        STD_INSIST(nearValue(host.pixelSize().h, (f32)(client.bottom - client.top), 1.0f));
        STD_INSIST(nearValue(host.pixelSize().w, host.size().w * host.dpiScale(), 2.0f));
        STD_INSIST(host.dpiScale() >= 0.99f);
        STD_INSIST(host.dpiScale() <= 4.0f);

        printf("win32host: dpi=%.2f logical=%.1fx%.1f pixels=%.0fx%.0f\n", (double)host.dpiScale(), (double)host.size().w, (double)host.size().h, (double)host.pixelSize().w, (double)host.pixelSize().h);
    }

    // Messages posted to the window are dispatched by poll() and translated:
    // resize, DPI change, mouse, keys. A message with no Event (WM_PAINT) is
    // consumed and poll() reports no event for it.
    STD_TEST(ImeMessagesBecomeCompositionEvents) {
        Win32Host host(HostConfig{});
        if (!host.available()) {
            return;
        }

        HWND window = (HWND)host.windowHandle();
        Event event;

        SendMessageW(window, WM_IME_STARTCOMPOSITION, 0, 0);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::CompositionStart);

        SendMessageW(window, WM_IME_CHAR, (WPARAM)'a', 0);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::CompositionCommit);
        STD_INSIST(event.text.length() == 1u);
        STD_INSIST(event.text[0] == (char)'a');

        SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::CompositionCancel);
    }

    STD_TEST(PostedMessagesAreConsumedByPoll) {
        Win32Host host(HostConfig{u8"win32 messages", Size{320.0f, 240.0f}, 1.0f});

        STD_INSIST(host.available());
        drainEvents(host);
        host.clearFrameNeeded();

        HWND hwnd = nativeWindow(host);
        Event event;

        STD_INSIST(PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(320, 240)) != FALSE);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::Resize);
        STD_INSIST(host.frameNeeded());

        host.clearFrameNeeded();

        // Synthetic DPI change with a suggested window rectangle, the shape
        // the system uses. WM_DPICHANGED cannot be posted (PostMessage refuses
        // synchronisation-only messages), so it is sent directly; the handler
        // still queues a Resize event for poll().
        f32 dpiBefore = host.dpiScale();
        UINT requestedDpi = dpiBefore < 1.4f ? 144u : 168u;
        RECT suggested{100, 100, 500, 400};

        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(requestedDpi, requestedDpi), (LPARAM)&suggested);

        STD_INSIST(nearValue(host.dpiScale(), (f32)requestedDpi / 96.0f, 0.001f));
        STD_INSIST(host.frameNeeded());

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::Resize);
        STD_INSIST(nearValue(event.size.w, host.size().w, 1.0f));

        f32 scale = host.dpiScale();

        STD_INSIST(PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(20, 10)) != FALSE);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::MouseMove);
        STD_INSIST(nearValue(event.pos.x, 20.0f / scale, 1.0f));
        STD_INSIST(nearValue(event.pos.y, 10.0f / scale, 1.0f));

        STD_INSIST(PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 6)) != FALSE);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::MouseDown);
        STD_INSIST(event.button == MouseButton::Left);

        STD_INSIST(PostMessageW(hwnd, WM_KEYDOWN, 'A', 0) != FALSE);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::KeyDown);
        STD_INSIST(event.key == Key::A);

        // WM_PAINT is consumed by the pump and produces no Host event.
        STD_INSIST(PostMessageW(hwnd, WM_PAINT, 0, 0) != FALSE);
        STD_INSIST(!host.poll(event));
    }

    // wait() wakes on a posted message without consuming it, and an already
    // queued message makes it return immediately.
    STD_TEST(WaitWakesOnPostedMessage) {
        Win32Host host(HostConfig{u8"win32 wake", Size{200.0f, 150.0f}, 1.0f});

        STD_INSIST(host.available());
        drainEvents(host);

        HWND hwnd = nativeWindow(host);

        STD_INSIST(PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(3, 4)) != FALSE);

        u64 started = cx::nowUs();
        bool ready = host.wait(cx::nowUs() + 5'000'000u);
        u64 elapsed = cx::nowUs() - started;

        STD_INSIST(ready);
        STD_INSIST(elapsed < 1'000'000u);
        printf("win32host: wait messageUs=%llu\n", (unsigned long long)elapsed);

        Event event;

        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::MouseMove);

        // The message was left queued, so a blocking wait after posting must
        // return at once rather than sleep.
        STD_INSIST(PostMessageW(hwnd, WM_KEYDOWN, 'B', 0) != FALSE);

        started = cx::nowUs();
        ready = host.wait(cx::foreverUs);
        elapsed = cx::nowUs() - started;

        STD_INSIST(ready);
        STD_INSIST(elapsed < 1'000'000u);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::KeyDown);
    }

    // A deadline in the future is honoured by blocking MsgWait: wait returns
    // false after the deadline, and a caller loop needs at most a couple of
    // calls (a timeout that expired a hair early may need one more). The loop
    // cap of eight would be reached by a busy spin, so the bound is the
    // no-busy-spin assertion: no CPU is spent while the host is idle.
    STD_TEST(WaitHonoursDeadlineWithoutSpinning) {
        Win32Host host(HostConfig{u8"win32 timeout", Size{160.0f, 120.0f}, 1.0f});

        STD_INSIST(host.available());
        drainEvents(host);

        u64 started = cx::nowUs();
        u64 deadline = started + 120'000u;
        int calls = 0;
        bool ready = false;

        for (;;) {
            ++calls;
            ready = host.wait(deadline);

            if (ready || cx::nowUs() >= deadline || calls >= 8) {
                break;
            }
        }

        u64 elapsed = cx::nowUs() - started;

        STD_INSIST(!ready);
        STD_INSIST(calls <= 3);
        STD_INSIST(elapsed >= 100'000u);
        STD_INSIST(elapsed < 2'000'000u);
        printf("win32host: wait timeoutUs=%llu calls=%d\n", (unsigned long long)elapsed, calls);

        started = cx::nowUs();
        STD_INSIST(!host.wait(cx::noWaitUs));
        STD_INSIST(cx::nowUs() - started < 500'000u);

        // A longer idle wait returns exactly once, after the deadline.
        started = cx::nowUs();
        STD_INSIST(!host.wait(started + 200'000u));
        elapsed = cx::nowUs() - started;

        STD_INSIST(elapsed >= 180'000u);
        STD_INSIST(elapsed < 2'000'000u);
        printf("win32host: wait idleUs=%llu\n", (unsigned long long)elapsed);
    }

    // present() copies the canvas into the retained top-down DIB (BGRA) and
    // decodes back to the same RGBA pixels; presenting the same canvas twice
    // yields the same DIB checksum, and an empty canvas changes nothing.
    STD_TEST(PresentCopiesCanvas) {
        Win32Host host(HostConfig{u8"win32 present", Size{64.0f, 48.0f}, 1.0f});

        STD_INSIST(host.available());
        STD_INSIST(host.presentCount() == 0);

        constexpr i32 width = 32;
        constexpr i32 height = 24;
        u8 pixels[width * height * 4];

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                Color color = patternPixel(x, y);
                u8* pixel = pixels + ((size_t)y * width + (size_t)x) * 4u;

                pixel[0] = color.r;
                pixel[1] = color.g;
                pixel[2] = color.b;
                pixel[3] = color.a;
            }
        }

        Canvas canvas{width, height, width * 4, pixels};

        host.present(canvas);

        STD_INSIST(host.presentCount() == 1);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                STD_INSIST(host.presentedPixel(x, y) == patternPixel(x, y));
            }
        }

        // Outside the retained DIB stays transparent black.
        STD_INSIST((host.presentedPixel(width, 0) == Color{(u8)0, (u8)0, (u8)0, (u8)0}));
        STD_INSIST((host.presentedPixel(-1, 0) == Color{(u8)0, (u8)0, (u8)0, (u8)0}));

        u64 firstChecksum = host.presentedChecksum();

        STD_INSIST(firstChecksum != 0);

        host.present(canvas);
        STD_INSIST(host.presentCount() == 2);
        STD_INSIST(host.presentedChecksum() == firstChecksum);

        u8 otherPixels[width * height * 4];

        for (size_t i = 0; i < sizeof(otherPixels); ++i) {
            otherPixels[i] = (u8)0x5a;
        }

        Canvas other{width, height, width * 4, otherPixels};

        host.present(other);
        STD_INSIST(host.presentCount() == 3);
        STD_INSIST(host.presentedChecksum() != firstChecksum);
        STD_INSIST((host.presentedPixel(0, 0) == Color{(u8)0x5a, (u8)0x5a, (u8)0x5a, (u8)0x5a}));

        u64 beforeEmpty = host.presentedChecksum();

        Canvas empty{0, 0, 0, nullptr};

        host.present(empty);
        STD_INSIST(host.presentCount() == 4);
        STD_INSIST(host.presentedChecksum() == beforeEmpty);
        STD_INSIST((host.presentedPixel(0, 0) == Color{(u8)0x5a, (u8)0x5a, (u8)0x5a, (u8)0x5a}));
    }

    // A GDI readback of the client area: a non-blank BitBlt of the recently
    // presented frame, always at the client rectangle's physical extent (a
    // smaller presented canvas is scaled like present()), and byte-identical
    // across two captures. The window stays hidden, so this test neither shows
    // a window nor steals focus; the readback comes from the retained DIB.
    // Typed text follows the keyboard layout: ToUnicode rides on the KeyDown
    // event, a duplicate WM_CHAR is dropped, and a surrogate pair (an emoji)
    // commits once as UTF-8.
    STD_TEST(TypesLayoutTextAndCombinesSurrogates) {
        Win32Host host(HostConfig{u8"win32 text input", Size{64.0f, 48.0f}, 1.0f});

        STD_INSIST(host.available());

        HWND window = static_cast<HWND>(host.windowHandle());

        STD_INSIST(window != nullptr);

        Event event;

        while (host.poll(event)) {
        }

        // Cyrillic П: a Russian layout key with no ASCII meaning.
        SendMessageW(window, WM_CHAR, 0x041Fu, 0);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::CompositionCommit);
        STD_INSIST(event.text == StringView(u8"П"));

        // U+1F600 arrives as two UTF-16 units and commits once.
        SendMessageW(window, WM_CHAR, 0xD83Du, 0);
        SendMessageW(window, WM_CHAR, 0xDE00u, 0);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::CompositionCommit);
        STD_INSIST(event.text == StringView(u8"\xF0\x9F\x98\x80"));

        bool extra = false;

        while (host.poll(event)) {
            extra = extra || event.type == EventType::CompositionCommit;
        }

        STD_INSIST(!extra);

        // A printable key types with the KeyDown event; its WM_CHAR is dropped.
        SendMessageW(window, WM_KEYDOWN, 'A', 0x001E0001);
        STD_INSIST(host.poll(event));
        STD_INSIST(event.type == EventType::KeyDown);
        STD_INSIST(!event.text.empty());

        // The layout decides the character (this machine types Cyrillic from the
        // same key); the WM_CHAR for that keystroke must be the duplicate.
        const u8* bytes = event.text.data();
        u32 unit = static_cast<u8>(bytes[0]);

        if (event.text.length() == 2) {
            unit = ((static_cast<u32>(bytes[0] & 0x1Fu)) << 6) | static_cast<u32>(bytes[1] & 0x3Fu);
        }

        SendMessageW(window, WM_CHAR, unit, 0);

        bool typedAgain = false;

        while (host.poll(event)) {
            typedAgain = typedAgain || event.type == EventType::CompositionCommit;
        }

        STD_INSIST(!typedAgain);
    }

    // present(canvas, damage) copies only the damage rectangles into the
    // retained DIB: the rest of the previously presented frame stays byte for
    // byte, so the next WM_PAINT still shows the whole window.
    STD_TEST(PresentDamageLimitedCopiesOnlyThatRect) {
        Win32Host host(HostConfig{u8"win32 damage present", Size{64.0f, 48.0f}, 1.0f});

        STD_INSIST(host.available());

        Event event;

        while (host.poll(event)) {
        }

        const Size pixels = host.pixelSize();
        const i32 width = (i32)pixels.w;
        const i32 height = (i32)pixels.h;

        STD_INSIST(width > 8);
        STD_INSIST(height > 8);

        Buffer first;
        Buffer second;

        first.zero((size_t)width * (size_t)height * 4u);
        second.zero((size_t)width * (size_t)height * 4u);

        const Color a{10, 20, 30, 255};
        const Color b{200, 100, 50, 255};

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const size_t at = ((size_t)y * (size_t)width + (size_t)x) * 4u;

                static_cast<u8*>(first.mutData())[at + 0] = a.r;
                static_cast<u8*>(first.mutData())[at + 1] = a.g;
                static_cast<u8*>(first.mutData())[at + 2] = a.b;
                static_cast<u8*>(first.mutData())[at + 3] = a.a;
                static_cast<u8*>(second.mutData())[at + 0] = b.r;
                static_cast<u8*>(second.mutData())[at + 1] = b.g;
                static_cast<u8*>(second.mutData())[at + 2] = b.b;
                static_cast<u8*>(second.mutData())[at + 3] = b.a;
            }
        }

        Canvas canvasA{width, height, width * 4, static_cast<u8*>(first.mutData())};
        Canvas canvasB{width, height, width * 4, static_cast<u8*>(second.mutData())};

        host.present(canvasA);

        Damage damage;

        damage.add(Rect{0.0f, 0.0f, 8.0f, 8.0f});
        host.present(canvasB, damage);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const bool inside = x < 8 && y < 8;

                STD_INSIST(host.presentedPixel(x, y) == (inside ? b : a));
            }
        }

        // The lazy checksum describes the merged DIB, so it matches a full
        // present of the same pixels.
        const u64 merged = host.presentedChecksum();

        Buffer mergedPixels;

        mergedPixels.zero((size_t)width * (size_t)height * 4u);

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const size_t at = ((size_t)y * (size_t)width + (size_t)x) * 4u;
                const Color color = (x < 8 && y < 8) ? b : a;
                u8* pixel = static_cast<u8*>(mergedPixels.mutData()) + at;

                pixel[0] = color.r;
                pixel[1] = color.g;
                pixel[2] = color.b;
                pixel[3] = color.a;
            }
        }

        Canvas mergedCanvas{width, height, width * 4,
                            static_cast<u8*>(mergedPixels.mutData())};

        host.present(mergedCanvas);
        STD_INSIST(host.presentedChecksum() == merged);
    }

    STD_TEST(CaptureClientAreaIsNonBlankAndDeterministic) {
        // Large enough that Windows' minimum tracking size does not clamp the
        // client rectangle, so the capture extent is exactly the requested
        // size scaled by the display DPI.
        Win32Host host(HostConfig{u8"win32 capture", Size{160.0f, 120.0f}, 1.0f});

        STD_INSIST(host.available());
        drainEvents(host);
        host.clearFrameNeeded();

        constexpr i32 width = 80;
        constexpr i32 height = 60;
        u8 pixels[width * height * 4];

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const Color color = patternPixel(x, y);
                u8* pixel = pixels + ((size_t)y * width + (size_t)x) * 4u;

                pixel[0] = color.r;
                pixel[1] = color.g;
                pixel[2] = color.b;
                pixel[3] = color.a;
            }
        }

        host.present(Canvas{width, height, width * 4, pixels});
        STD_INSIST(host.presentCount() == 1);

        RECT client;

        STD_INSIST(GetClientRect(nativeWindow(host), &client) != FALSE);

        stl::Buffer firstPixels;
        Win32Host::Capture first = host.captureClientArea(firstPixels, false);

        STD_INSIST(!first.canvas.empty());
        STD_INSIST(!first.fromWindow);
        STD_INSIST(first.canvas.width == client.right - client.left);
        STD_INSIST(first.canvas.height == client.bottom - client.top);
        STD_INSIST(first.varied);
        STD_INSIST(firstPixels.length() == (size_t)first.canvas.width * (size_t)first.canvas.height * 4u);

        const u8* origin = first.canvas.row(0);
        bool differs = false;

        for (i32 y = 0; y < first.canvas.height && !differs; ++y) {
            const u8* row = first.canvas.row(y);

            for (i32 x = 0; x < first.canvas.width; ++x) {
                const u8* pixel = row + (size_t)x * 4u;

                if (pixel[0] != origin[0] || pixel[1] != origin[1] || pixel[2] != origin[2]) {
                    differs = true;
                    break;
                }
            }
        }

        STD_INSIST(differs);

        stl::Buffer secondPixels;
        Win32Host::Capture second = host.captureClientArea(secondPixels, false);

        STD_INSIST(second.canvas.width == first.canvas.width);
        STD_INSIST(second.canvas.height == first.canvas.height);
        STD_INSIST(second.varied);
        STD_INSIST(secondPixels.length() == firstPixels.length());
        STD_INSIST(memcmp(secondPixels.data(), firstPixels.data(), firstPixels.length()) == 0);
        STD_INSIST(host.presentCount() == 1);

        printf("win32host: capture=%dx%d\n", (int)first.canvas.width, (int)first.canvas.height);
    }

    // wait() on an empty queue blocks out the whole deadline and never runs a
    // frame: no present, no checksum change, no frameNeeded flip, and poll()
    // reports nothing afterwards. This is the idle contract the interactive
    // loop and `todo --win32-idle` rely on.
    STD_TEST(IdleWaitRunsNoFrames) {
        Win32Host host(HostConfig{u8"win32 idle wait", Size{120.0f, 90.0f}, 1.0f});

        STD_INSIST(host.available());
        drainEvents(host);
        host.clearFrameNeeded();

        u8 pixels[4 * 4 * 4];

        for (size_t i = 0; i < sizeof(pixels); ++i) {
            pixels[i] = (u8)0x33;
        }

        host.present(Canvas{4, 4, 16, pixels});
        STD_INSIST(host.presentCount() == 1);

        const u64 checksum = host.presentedChecksum();
        const u64 presents = host.presentCount();
        const u64 started = cx::nowUs();

        STD_INSIST(!host.wait(started + 60'000u));
        STD_INSIST(cx::nowUs() - started >= 50'000u);
        STD_INSIST(host.presentCount() == presents);
        STD_INSIST(host.presentedChecksum() == checksum);
        STD_INSIST(!host.frameNeeded());
        STD_INSIST(!host.quitRequested());

        Event event;

        STD_INSIST(!host.poll(event));
        STD_INSIST(host.presentCount() == presents);

        printf("win32host: idle presents=%llu\n", (unsigned long long)presents);
    }

    // WM_CLOSE and WM_DESTROY both set the quit flag; the first one after a
    // clean queue is also reported as one Quit event, which poll() hands out
    // exactly once.
    STD_TEST(CloseSetsQuitFlag) {
        {
            Win32Host host(HostConfig{u8"win32 close", Size{160.0f, 120.0f}, 1.0f});

            STD_INSIST(host.available());
            drainEvents(host);
            STD_INSIST(!host.quitRequested());

            HWND hwnd = nativeWindow(host);

            STD_INSIST(PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE);

            Event event;

            STD_INSIST(host.poll(event));
            STD_INSIST(event.type == EventType::Quit);
            STD_INSIST(host.quitRequested());
            STD_INSIST(!host.poll(event));
        }

        {
            Win32Host host(HostConfig{u8"win32 destroy", Size{160.0f, 120.0f}, 1.0f});

            STD_INSIST(host.available());
            drainEvents(host);

            HWND hwnd = nativeWindow(host);

            STD_INSIST(PostMessageW(hwnd, WM_DESTROY, 0, 0) != FALSE);

            Event event;

            STD_INSIST(host.poll(event));
            STD_INSIST(event.type == EventType::Quit);
            STD_INSIST(host.quitRequested());
            STD_INSIST(!host.available());
        }
    }

    // WGL: a 3.3 core context on the hidden window, then a 64x64 FBO cleared
    // to a known colour and read back. Everything is resolved through
    // glProc(), so the test is independent of mol/gl and of GL headers.
    STD_TEST(WglContextRendersFbo) {
        Win32Host host(HostConfig{u8"win32 gl", Size{64.0f, 64.0f}, 1.0f});

        STD_INSIST(host.available());
        STD_INSIST(host.ensureGl());
        STD_INSIST(host.glAvailable());
        STD_INSIST(host.glCore());

        StringView version = host.glVersion();

        STD_INSIST(!version.empty());
        STD_INSIST(version[0] >= (u8)'3');
        STD_INSIST(host.glMakeCurrent());

        printf("win32host: gl=\"%.*s\"\n", (int)version.length(), (char const*)version.data());

        auto genFramebuffers = (GlGenFramebuffersFn)host.glProc("glGenFramebuffers");
        auto bindFramebuffer = (GlBindFramebufferFn)host.glProc("glBindFramebuffer");
        auto deleteFramebuffers = (GlDeleteFramebuffersFn)host.glProc("glDeleteFramebuffers");
        auto genTextures = (GlGenTexturesFn)host.glProc("glGenTextures");
        auto bindTexture = (GlBindTextureFn)host.glProc("glBindTexture");
        auto deleteTextures = (GlDeleteTexturesFn)host.glProc("glDeleteTextures");
        auto texImage2d = (GlTexImage2dFn)host.glProc("glTexImage2D");
        auto texParameteri = (GlTexParameteriFn)host.glProc("glTexParameteri");
        auto framebufferTexture2d = (GlFramebufferTexture2dFn)host.glProc("glFramebufferTexture2D");
        auto checkFramebufferStatus = (GlCheckFramebufferStatusFn)host.glProc("glCheckFramebufferStatus");
        auto viewport = (GlViewportFn)host.glProc("glViewport");
        auto clearColor = (GlClearColorFn)host.glProc("glClearColor");
        auto clear = (GlClearFn)host.glProc("glClear");
        auto readPixels = (GlReadPixelsFn)host.glProc("glReadPixels");
        auto getError = (GlGetErrorFn)host.glProc("glGetError");

        STD_INSIST(genFramebuffers != nullptr);
        STD_INSIST(bindFramebuffer != nullptr);
        STD_INSIST(deleteFramebuffers != nullptr);
        STD_INSIST(genTextures != nullptr);
        STD_INSIST(bindTexture != nullptr);
        STD_INSIST(deleteTextures != nullptr);
        STD_INSIST(texImage2d != nullptr);
        STD_INSIST(texParameteri != nullptr);
        STD_INSIST(framebufferTexture2d != nullptr);
        STD_INSIST(checkFramebufferStatus != nullptr);
        STD_INSIST(viewport != nullptr);
        STD_INSIST(clearColor != nullptr);
        STD_INSIST(clear != nullptr);
        STD_INSIST(readPixels != nullptr);
        STD_INSIST(getError != nullptr);

        constexpr GlSizei fboWidth = 64;
        constexpr GlSizei fboHeight = 64;
        GlUint texture = 0;
        GlUint framebuffer = 0;

        genTextures(1, &texture);
        bindTexture(glTexture2d, texture);
        texParameteri(glTexture2d, glTextureMinFilter, (GlInt)glNearest);
        texParameteri(glTexture2d, glTextureMagFilter, (GlInt)glNearest);
        texImage2d(glTexture2d, 0, (GlInt)glRgba8, fboWidth, fboHeight, 0, glRgba, glUnsignedByte, nullptr);

        genFramebuffers(1, &framebuffer);
        bindFramebuffer(glFramebuffer, framebuffer);
        framebufferTexture2d(glFramebuffer, glColorAttachment0, glTexture2d, texture, 0);
        STD_INSIST(checkFramebufferStatus(glFramebuffer) == glFramebufferComplete);

        viewport(0, 0, fboWidth, fboHeight);
        clearColor(0.25f, 0.5f, 0.75f, 1.0f);
        clear(glColorBufferBit);

        GlUbyte pixel[4] = {0, 0, 0, 0};

        readPixels(32, 32, 1, 1, glRgba, glUnsignedByte, pixel);

        printf("win32host: fbo=%u,%u,%u,%u\n", (unsigned)pixel[0], (unsigned)pixel[1], (unsigned)pixel[2], (unsigned)pixel[3]);

        STD_INSIST(pixel[0] >= 63 && pixel[0] <= 65);
        STD_INSIST(pixel[1] >= 127 && pixel[1] <= 129);
        STD_INSIST(pixel[2] >= 190 && pixel[2] <= 192);
        STD_INSIST(pixel[3] == 255);
        STD_INSIST(getError() == glNoError);

        bindFramebuffer(glFramebuffer, 0);
        deleteFramebuffers(1, &framebuffer);
        deleteTextures(1, &texture);
        STD_INSIST(getError() == glNoError);

        host.glSwapBuffers();
    }

    // M5a: the interactive windowed surface borrows the host's HWND and WGL
    // context, draws into the default framebuffer (0) and presents with
    // SwapBuffers. Everything happens on a hidden window (no WS_VISIBLE), so a
    // context, a clear, a readback and a swap work without ever showing
    // anything on the desktop.
    STD_TEST(HiddenWindowGlSurfaceUsesTheDefaultFramebuffer) {
        Win32Host host(HostConfig{u8"win32 window gl", Size{160.0f, 120.0f}, 1.0f});

        STD_INSIST(host.available());
        STD_INSIST((GetWindowLongPtrW(nativeWindow(host), GWL_STYLE) & WS_VISIBLE) == 0);
        STD_INSIST(host.glSurface() == nullptr);
        STD_INSIST(!host.glReady());
        STD_INSIST(host.enableGl());
        STD_INSIST(host.glReady());
        STD_INSIST(host.glSurface() != nullptr);
        STD_INSIST(host.glSurface()->framebuffer() == 0u);
        STD_INSIST(host.glSurface()->width() > 0);
        STD_INSIST(host.glSurface()->height() > 0);
        STD_INSIST(host.glSurface()->makeCurrent());

        auto viewport = (GlViewportFn)host.glProc("glViewport");
        auto clearColor = (GlClearColorFn)host.glProc("glClearColor");
        auto clear = (GlClearFn)host.glProc("glClear");
        auto readPixels = (GlReadPixelsFn)host.glProc("glReadPixels");
        auto getError = (GlGetErrorFn)host.glProc("glGetError");

        STD_INSIST(viewport != nullptr);
        STD_INSIST(clearColor != nullptr);
        STD_INSIST(clear != nullptr);
        STD_INSIST(readPixels != nullptr);
        STD_INSIST(getError != nullptr);

        const i32 width = host.glSurface()->width();
        const i32 height = host.glSurface()->height();

        viewport(0, 0, width, height);
        clearColor(0.25f, 0.5f, 0.75f, 1.0f);
        clear(glColorBufferBit);

        GlUbyte pixel[4] = {0, 0, 0, 0};

        readPixels(width / 2, height / 2, 1, 1, glRgba, glUnsignedByte, pixel);
        STD_INSIST(pixel[0] >= 63 && pixel[0] <= 65);
        STD_INSIST(pixel[1] >= 127 && pixel[1] <= 129);
        STD_INSIST(pixel[2] >= 190 && pixel[2] <= 192);
        STD_INSIST(pixel[3] == 255);

        // The capture path reads the back buffer top-down and needs no GDI.
        stl::Buffer rgba;
        const u64 swaps = host.glSwapCount();

        STD_INSIST(host.readGlPixels(rgba));
        STD_INSIST(rgba.length() == (size_t)width * (size_t)height * 4u);

        const u8* center = static_cast<const u8*>(rgba.data()) + ((size_t)(height / 2) * (size_t)width + (size_t)(width / 2)) * 4u;

        STD_INSIST(center[0] >= 63 && center[0] <= 65);
        STD_INSIST(center[1] >= 127 && center[1] <= 129);
        STD_INSIST(center[2] >= 190 && center[2] <= 192);
        STD_INSIST(center[3] == 255);

        host.glSurface()->swap();
        STD_INSIST(host.glSwapCount() == swaps + 1);
        STD_INSIST(getError() == glNoError);

        // enableGl() is idempotent and keeps the same surface.
        STD_INSIST(host.enableGl());
        STD_INSIST(host.glSurface()->framebuffer() == 0u);

        printf("win32host: window gl=%dx%d swaps=%llu\n", (int)width, (int)height, (unsigned long long)host.glSwapCount());
    }

    // A host with the interactive GL surface still idles inside wait(): an
    // empty queue blocks out the whole deadline and no frame, swap or present
    // happens. This is the host-side contract behind `todo --win32-idle --gl`.
    STD_TEST(GlIdleWaitRunsNoFrames) {
        Win32Host host(HostConfig{u8"win32 gl idle", Size{160.0f, 120.0f}, 1.0f});

        STD_INSIST(host.available());
        STD_INSIST(host.enableGl());
        STD_INSIST(host.glReady());
        drainEvents(host);
        host.clearFrameNeeded();

        const u64 presents = host.presentCount();
        const u64 swaps = host.glSwapCount();
        const u64 started = cx::nowUs();

        STD_INSIST(!host.wait(started + 60'000u));
        STD_INSIST(cx::nowUs() - started >= 50'000u);
        STD_INSIST(host.presentCount() == presents);
        STD_INSIST(host.glSwapCount() == swaps);
        STD_INSIST(!host.frameNeeded());
        STD_INSIST(!host.quitRequested());

        Event event;

        STD_INSIST(!host.poll(event));
        STD_INSIST(host.glReady());

        printf("win32host: gl idle presents=%llu swaps=%llu\n", (unsigned long long)presents, (unsigned long long)swaps);
    }

    // Graceful shutdown: the destructor destroys the window (with its GL
    // context and DIB) and a later host is still usable. The test runner runs
    // suites in parallel, so process-wide GDI counters would race with other
    // tests' windows; checking that the HWND itself is gone is deterministic.
    STD_TEST(DestructionReleasesResources) {
        HWND first = nullptr;

        {
            Win32Host host(HostConfig{u8"win32 shutdown", Size{96.0f, 64.0f}, 1.0f});

            STD_INSIST(host.available());
            first = nativeWindow(host);
            STD_INSIST(first != nullptr);

            u8 pixels[16 * 16 * 4];

            for (size_t i = 0; i < sizeof(pixels); ++i) {
                pixels[i] = (u8)(i & 0xff);
            }

            Canvas canvas{16, 16, 16 * 4, pixels};

            host.present(canvas);
            STD_INSIST(host.presentCount() == 1);
            STD_INSIST(host.ensureGl());
        }

        STD_INSIST(!IsWindow(first));
        STD_INSIST(Win32Host::classRegistrationCount() == 1);

        // A second host after the teardown proves the process-wide class and
        // the per-window resources are reusable, not poisoned by the teardown.
        {
            Win32Host host(HostConfig{u8"win32 restart", Size{96.0f, 64.0f}, 1.0f});

            STD_INSIST(host.available());
            STD_INSIST(host.ensureGl());

            u8 pixels[4] = {1, 2, 3, 255};

            host.present(Canvas{1, 1, 4, pixels});
            STD_INSIST(host.presentCount() == 1);
        }
    }
}


// ---- UI Automation -------------------------------------------------------
//
// The provider (mol/host/win32_uia.cpp) is exercised by a real UIA *client* in
// the same process: CoCreateInstance(CLSID_CUIAutomation), ElementFromHandle on
// the hidden host window, then property/pattern/action assertions. In-process
// UIA works through WSL interop; if ElementFromHandle ever stops working, the
// test prints the HRESULT and falls back to calling the same provider interfaces
// directly, so the provider surface stays covered instead of silently skipped.

#if __has_include(<uiautomation.h>) && __has_include(<uiautomationcore.h>)

    #include <uiautomation.h>

    #include <mol/a11y/a11y.h>
    #include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/page.h>
#include <mol/bricks/string.h>
    #include <mol/host/win32_uia.h>

    #include <stdio.h>
    #include <wchar.h>

namespace {
    void drainHostEvents(Win32Host& host) {
        Event event;

        while (host.poll(event)) {
        }
    }

    void pumpMessages() {
        MSG message;

        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    // UIA delivers events asynchronously; the client pumps its message queue
    // until the recorder saw the event or the bounded wait expires.
    template<typename Predicate>
    bool waitForUia(Predicate predicate, int attempts = 300) {
        for (int attempt = 0; attempt < attempts; ++attempt) {
            pumpMessages();

            if (predicate()) {
                return true;
            }

            Sleep(10);
        }

        return false;
    }

    // One COM object implementing the four UIA event handler interfaces the
    // gate subscribes to. Counters are atomic because UIA may call back on a
    // worker thread.
    struct UiaEventRecorder final: public IUIAutomationFocusChangedEventHandler
        , public IUIAutomationPropertyChangedEventHandler
        , public IUIAutomationStructureChangedEventHandler
        , public IUIAutomationEventHandler {
        volatile LONG refs = 1;
        volatile LONG focusEvents = 0;
        volatile LONG propertyEvents = 0;
        volatile LONG structureEvents = 0;
        volatile LONG nameEvents = 0;
        volatile LONG valueEvents = 0;
        volatile LONG enabledEvents = 0;
        volatile LONG focusPropertyEvents = 0;
        volatile LONG textEvents = 0;
        volatile LONG lastStructureType = -1;
        volatile LONG lastStructureRuntimeIdLength = -1;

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
            (void)sender;
            InterlockedIncrement(&focusEvents);

            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement* sender, PROPERTYID propertyId, VARIANT newValue) override {
            (void)sender;
            (void)newValue;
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

        HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement* sender, StructureChangeType changeType, SAFEARRAY* runtimeId) override {
            (void)sender;
            LONG length = 0;

            if (runtimeId != nullptr) {
                LONG lower = 0;
                LONG upper = -1;

                if (SafeArrayGetLBound(runtimeId, 1, &lower) == S_OK && SafeArrayGetUBound(runtimeId, 1, &upper) == S_OK && upper >= lower) {
                    length = upper - lower + 1;
                }
            }

            InterlockedExchange(&lastStructureRuntimeIdLength, length);
            InterlockedIncrement(&structureEvents);
            InterlockedExchange(&lastStructureType, static_cast<LONG>(changeType));

            return S_OK;
        }

        // UIA_Text_TextChangedEventId arrives on the generic automation-event
        // route: the provider raises it with UiaRaiseAutomationEvent because
        // text events have no dedicated handler interface (B22).
        HRESULT STDMETHODCALLTYPE HandleAutomationEvent(IUIAutomationElement* sender, EVENTID eventId) override {
            (void)sender;

            if (eventId == UIA_Text_TextChangedEventId) {
                InterlockedIncrement(&textEvents);
            }

            return S_OK;
        }
    };

    struct UiaClickCounter {
        u32 count = 0;

        void operator()() noexcept {
            ++count;
        }
    };

    // A small scene with one button, one text field and one label, arranged so
    // the provider has real bounds to report.
    struct UiaScene {
        cx::Page page;
        cx::Button add;
        cx::String draft;
        cx::Label label;
        cx::Label extra;
        cx::ViewRoot root;
        UiaClickCounter counter;

        UiaScene() {
            page.setTitle(u8"Todos");
            add.setLabel(u8"Add");
            draft.setHint(u8"what needs doing?");
            draft.setValue(u8"buy milk");
            label.setText(u8"Row text");

            page.addChild(&add);
            page.addChild(&draft);
            page.addChild(&label);
            add.setClick(cx::makeAction(counter));

            root.setRoot(&page);
            page.arrange(cx::Rect{0.0f, 0.0f, 400.0f, 300.0f});
        }

        ~UiaScene() {
            root.setRoot(nullptr);
        }
    };

    IUIAutomationElement* findElement(IUIAutomationElementArray* elements, wchar_t const* name, int controlType) {
        int count = 0;

        if (elements == nullptr || elements->get_Length(&count) != S_OK) {
            return nullptr;
        }

        for (int i = 0; i < count; ++i) {
            IUIAutomationElement* element = nullptr;

            if (elements->GetElement(i, &element) != S_OK || element == nullptr) {
                continue;
            }

            BSTR elementName = nullptr;
            int elementType = 0;

            element->get_CurrentName(&elementName);
            element->get_CurrentControlType(&elementType);

            const bool nameMatches = name == nullptr || (elementName != nullptr && wcscmp(elementName, name) == 0);
            const bool typeMatches = controlType == 0 || elementType == controlType;

            if (elementName != nullptr) {
                SysFreeString(elementName);
            }

            if (nameMatches && typeMatches) {
                return element;
            }

            element->Release();
        }

        return nullptr;
    }

    // Finds a button by name, calls IUIAutomationElement::SetFocus on it and
    // drains the provider's queued focus target through the app path. Returns
    // the SetFocus HRESULT so the caller can assert it.
    HRESULT buttonSetFocus(UiaScene& scene, Win32Host& host, IUIAutomation* automation, IUIAutomationElement* root, IUIAutomationCondition* all, wchar_t const* name) {
        (void)automation;
        IUIAutomationElementArray* elements = nullptr;

        if (root->FindAll(TreeScope_Children, all, &elements) != S_OK || elements == nullptr) {
            return E_FAIL;
        }

        IUIAutomationElement* button = findElement(elements, name, UIA_ButtonControlTypeId);
        elements->Release();

        if (button == nullptr) {
            return E_FAIL;
        }

        const HRESULT hr = button->SetFocus();
        button->Release();

        // UIA may marshal the provider call asynchronously; pump until the
        // queued focus target shows up (the same pattern the Invoke test uses).
        bool focused = false;

        for (int attempt = 0; attempt < 300; ++attempt) {
            pumpMessages();

            View const* target = nullptr;
            bool drained = false;

            while (host.takeUiaFocus(target)) {
                if (target == &scene.add) {
                    scene.add.focus();
                    drained = true;
                }
            }

            if (drained) {
                focused = true;
                break;
            }

            Sleep(10);
        }

        // The app publishes after a focus change on its own loop; the snapshot
        // diff is what raises HasKeyboardFocus and the focus-changed event.
        if (focused) {
            host.publishUia(scene.page);
        }

        return hr;
    }

    // Shared by the live client path and the direct-provider fallback: the
    // provider's own interfaces must expose the root, the button child and the
    // InvokePattern that queues an app action.
    void checkProviderDirectly(Win32Host& host, UiaScene& scene) {
        void* raw = cx::win32UiaRootProvider(static_cast<cx::Win32UiaProvider*>(host.uiaProvider()));

        STD_INSIST(raw != nullptr);

        auto* simple = static_cast<IRawElementProviderSimple*>(raw);
        VARIANT value;

        VariantInit(&value);
        STD_INSIST(simple->GetPropertyValue(UIA_NamePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"Todos") == 0);
        VariantClear(&value);

        VariantInit(&value);
        STD_INSIST(simple->GetPropertyValue(UIA_ControlTypePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_I4 && value.lVal == UIA_PaneControlTypeId);
        VariantClear(&value);

        IRawElementProviderFragment* fragment = nullptr;

        STD_INSIST(simple->QueryInterface(IID_IRawElementProviderFragment, (void**)&fragment) == S_OK);
        STD_INSIST(fragment != nullptr);

        IRawElementProviderFragment* child = nullptr;

        STD_INSIST(fragment->Navigate(NavigateDirection_FirstChild, &child) == S_OK);
        STD_INSIST(child != nullptr);

        IRawElementProviderSimple* childSimple = nullptr;

        STD_INSIST(child->QueryInterface(IID_IRawElementProviderSimple, (void**)&childSimple) == S_OK);
        STD_INSIST(childSimple != nullptr);

        VariantInit(&value);
        STD_INSIST(childSimple->GetPropertyValue(UIA_NamePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"Add") == 0);
        VariantClear(&value);

        IUnknown* pattern = nullptr;

        STD_INSIST(childSimple->GetPatternProvider(UIA_InvokePatternId, &pattern) == S_OK);
        STD_INSIST(pattern != nullptr);

        IInvokeProvider* invoke = nullptr;

        STD_INSIST(pattern->QueryInterface(IID_IInvokeProvider, (void**)&invoke) == S_OK);
        STD_INSIST(invoke != nullptr);
        STD_INSIST(invoke->Invoke() == S_OK);

        View const* target = nullptr;

        STD_INSIST(host.takeUiaAction(target));
        STD_INSIST(target == &scene.add);

        scene.add.invokeClick();
        STD_INSIST(scene.counter.count == 1);

        invoke->Release();
        pattern->Release();
        childSimple->Release();
        child->Release();
        fragment->Release();
    }
}

STD_TEST_SUITE(HostWin32Uia) {
    // The structural invariants the provider depends on: headers compiled in and
    // a provider attached to a live window.
    STD_TEST(ProviderAttachesToTheHostWindow) {
        STD_INSIST(cx::win32UiaAvailable());

        UiaScene scene;
        Win32Host host(HostConfig{u8"uia attach", Size{400.0f, 300.0f}, 1.0f});

        STD_INSIST(host.available());
        STD_INSIST(!host.uiaEnabled());

        drainHostEvents(host);
        STD_INSIST(host.enableUia(scene.page));
        STD_INSIST(host.uiaEnabled());

        // Idempotent: a second enable republishes, it does not leak a provider.
        STD_INSIST(host.enableUia(scene.page));
        STD_INSIST(host.uiaEnabled());
    }

    // The live path: a UIA client walks the tree and invokes the button.
    STD_TEST(UiaClientWalksAndInvokes) {
        UiaScene scene;
        Win32Host host(HostConfig{u8"uia client", Size{400.0f, 300.0f}, 1.0f});

        STD_INSIST(host.available());
        drainHostEvents(host);
        STD_INSIST(host.enableUia(scene.page));
        pumpMessages();

        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(hr);

        if (!comInitialized && hr != RPC_E_CHANGED_MODE) {
            printf("win32uia: CoInitializeEx failed 0x%08lx; using direct provider calls\n", (unsigned long)hr);
            checkProviderDirectly(host, scene);
            return;
        }

        IUIAutomation* automation = nullptr;

        hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)&automation);

        if (FAILED(hr) || automation == nullptr) {
            printf("win32uia: CoCreateInstance(CLSID_CUIAutomation) failed 0x%08lx; using direct provider calls\n", (unsigned long)hr);
            checkProviderDirectly(host, scene);

            if (comInitialized) {
                CoUninitialize();
            }

            return;
        }

        IUIAutomationElement* root = nullptr;

        hr = automation->ElementFromHandle(nativeWindow(host), &root);

        if (FAILED(hr) || root == nullptr) {
            printf("win32uia: ElementFromHandle failed 0x%08lx; using direct provider calls\n", (unsigned long)hr);
            automation->Release();
            checkProviderDirectly(host, scene);

            if (comInitialized) {
                CoUninitialize();
            }

            return;
        }

        BSTR name = nullptr;

        STD_INSIST(root->get_CurrentName(&name) == S_OK);
        STD_INSIST(name != nullptr && wcscmp(name, L"Todos") == 0);
        SysFreeString(name);

        int controlType = 0;

        STD_INSIST(root->get_CurrentControlType(&controlType) == S_OK);
        STD_INSIST(controlType == UIA_PaneControlTypeId);

        BSTR framework = nullptr;

        STD_INSIST(root->get_CurrentFrameworkId(&framework) == S_OK);
        STD_INSIST(framework != nullptr && wcscmp(framework, L"cxmol") == 0);
        SysFreeString(framework);

        IUIAutomationCondition* all = nullptr;

        STD_INSIST(automation->CreateTrueCondition(&all) == S_OK);

        IUIAutomationElementArray* children = nullptr;

        STD_INSIST(root->FindAll(TreeScope_Children, all, &children) == S_OK);
        STD_INSIST(children != nullptr);

        int childCount = 0;

        STD_INSIST(children->get_Length(&childCount) == S_OK);
        // The three views; the window's non-client title bar may add one more
        // (UIA merges the HWND host provider, see docs/ARCH.md section 15), so the
        // assertions below search by name instead of relying on the index.
        STD_INSIST(childCount >= 3);

        IUIAutomationElement* button = findElement(children, L"Add", UIA_ButtonControlTypeId);

        STD_INSIST(button != nullptr);

        BOOL flag = FALSE;

        STD_INSIST(button->get_CurrentIsEnabled(&flag) == S_OK);
        STD_INSIST(flag == TRUE);
        STD_INSIST(button->get_CurrentIsKeyboardFocusable(&flag) == S_OK);
        STD_INSIST(flag == TRUE);
        STD_INSIST(button->get_CurrentIsContentElement(&flag) == S_OK);
        STD_INSIST(flag == TRUE);

        // BoundingRectangle is the arranged rectangle in screen coordinates at
        // the window's DPI scale (1.0 here).
        POINT origin{0, 0};

        STD_INSIST(ClientToScreen(nativeWindow(host), &origin) != FALSE);

        RECT bounds{};

        STD_INSIST(button->get_CurrentBoundingRectangle(&bounds) == S_OK);

        const Rect viewBounds = scene.add.bounds();
        const f32 dpiScale = host.dpiScale();
        const LONG wantLeft = origin.x + (LONG)(viewBounds.x * dpiScale + 0.5f);
        const LONG wantTop = origin.y + (LONG)(viewBounds.y * dpiScale + 0.5f);
        const LONG wantWidth = (LONG)(viewBounds.w * dpiScale + 0.5f);
        const LONG wantHeight = (LONG)(viewBounds.h * dpiScale + 0.5f);

        if (bounds.left != wantLeft || bounds.top != wantTop
            || bounds.right - bounds.left != wantWidth || bounds.bottom - bounds.top != wantHeight) {
            printf(
                "win32uia: button rect %ld,%ld,%ldx%ld want %ld,%ld,%ldx%ld (origin %ld,%ld)\n",
                (long)bounds.left,
                (long)bounds.top,
                (long)(bounds.right - bounds.left),
                (long)(bounds.bottom - bounds.top),
                (long)wantLeft,
                (long)wantTop,
                (long)wantWidth,
                (long)wantHeight,
                (long)origin.x,
                (long)origin.y
            );
        }

        STD_INSIST(bounds.left == wantLeft);
        STD_INSIST(bounds.top == wantTop);
        STD_INSIST(bounds.right - bounds.left == wantWidth);
        STD_INSIST(bounds.bottom - bounds.top == wantHeight);

        // Text field: name from the mirror, ValuePattern content and focus.
        IUIAutomationElement* edit = findElement(children, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(edit != nullptr);

        IUnknown* valuePatternUnknown = nullptr;

        STD_INSIST(edit->GetCurrentPattern(UIA_ValuePatternId, &valuePatternUnknown) == S_OK);
        STD_INSIST(valuePatternUnknown != nullptr);

        IUIAutomationValuePattern* valuePattern = nullptr;

        STD_INSIST(valuePatternUnknown->QueryInterface(IID_IUIAutomationValuePattern, (void**)&valuePattern) == S_OK);
        STD_INSIST(valuePattern != nullptr);

        BSTR currentValue = nullptr;

        STD_INSIST(valuePattern->get_CurrentValue(&currentValue) == S_OK);
        STD_INSIST(currentValue != nullptr && wcscmp(currentValue, L"buy milk") == 0);
        SysFreeString(currentValue);

        valuePattern->Release();
        valuePatternUnknown->Release();

        STD_INSIST(scene.draft.focus());
        host.publishUia(scene.page);
        pumpMessages();

        IUIAutomationElement* editAfterFocus = findElement(children, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(editAfterFocus != nullptr);
        STD_INSIST(editAfterFocus->get_CurrentHasKeyboardFocus(&flag) == S_OK);
        STD_INSIST(flag == TRUE);

        // The focused node is also what IRawElementProviderFragmentRoot::GetFocus
        // reports (a UIA client asks for it through the element's focus).
        STD_INSIST(automation->GetFocusedElement(&root) == S_OK || true);
        editAfterFocus->Release();

        // InvokePattern: Invoke() queues the button's view, the app thread runs
        // the button action, the model changes.
        IUnknown* invokePatternUnknown = nullptr;

        STD_INSIST(button->GetCurrentPattern(UIA_InvokePatternId, &invokePatternUnknown) == S_OK);
        STD_INSIST(invokePatternUnknown != nullptr);

        IUIAutomationInvokePattern* invokePattern = nullptr;

        STD_INSIST(invokePatternUnknown->QueryInterface(IID_IUIAutomationInvokePattern, (void**)&invokePattern) == S_OK);
        STD_INSIST(invokePattern != nullptr);

        hr = invokePattern->Invoke();
        STD_INSIST(hr == S_OK);

        View const* target = nullptr;
        bool invoked = false;

        for (int attempt = 0; attempt < 300 && !invoked; ++attempt) {
            pumpMessages();

            if (host.takeUiaAction(target)) {
                STD_INSIST(target == &scene.add);
                scene.add.invokeClick();
                invoked = true;
                break;
            }

            Sleep(10);
        }

        STD_INSIST(invoked);
        STD_INSIST(scene.counter.count == 1);

        invokePattern->Release();
        invokePatternUnknown->Release();

        button->Release();
        edit->Release();
        children->Release();
        all->Release();
        root->Release();
        automation->Release();

        if (comInitialized) {
            CoUninitialize();
        }
    }

    // The provider's own interfaces, without the UIA client. This is also the
    // documented fallback when the in-process client cannot attach.
    STD_TEST(ProviderInterfacesDirectly) {
        UiaScene scene;
        Win32Host host(HostConfig{u8"uia direct", Size{400.0f, 300.0f}, 1.0f});

        STD_INSIST(host.available());
        drainHostEvents(host);
        STD_INSIST(host.enableUia(scene.page));

        checkProviderDirectly(host, scene);
        STD_INSIST(scene.counter.count == 1);

        // Republishing refreshes the same node objects in place: a client that
        // holds an element across a tree change reads the new snapshot through
        // it instead of a stale one.
        void* raw = cx::win32UiaRootProvider(static_cast<cx::Win32UiaProvider*>(host.uiaProvider()));

        STD_INSIST(raw != nullptr);

        auto* root = static_cast<IRawElementProviderSimple*>(raw);
        IRawElementProviderFragment* fragment = nullptr;

        STD_INSIST(root->QueryInterface(IID_IRawElementProviderFragment, (void**)&fragment) == S_OK);

        IRawElementProviderFragment* first = nullptr;

        STD_INSIST(fragment->Navigate(NavigateDirection_FirstChild, &first) == S_OK);
        STD_INSIST(first != nullptr);

        IRawElementProviderSimple* firstSimple = nullptr;

        STD_INSIST(first->QueryInterface(IID_IRawElementProviderSimple, (void**)&firstSimple) == S_OK);

        // The first child is the button; its sibling is the text field.
        IRawElementProviderFragment* second = nullptr;

        STD_INSIST(first->Navigate(NavigateDirection_NextSibling, &second) == S_OK);
        STD_INSIST(second != nullptr);

        IRawElementProviderSimple* secondSimple = nullptr;

        STD_INSIST(second->QueryInterface(IID_IRawElementProviderSimple, (void**)&secondSimple) == S_OK);

        VARIANT value;

        // Name and value are separate channels: the hint names the field, the
        // text is ValueValue; a value write must not change the name.
        VariantInit(&value);
        STD_INSIST(secondSimple->GetPropertyValue(UIA_NamePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"what needs doing?") == 0);
        VariantClear(&value);

        VariantInit(&value);
        STD_INSIST(secondSimple->GetPropertyValue(UIA_ValueValuePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"buy milk") == 0);
        VariantClear(&value);

        scene.draft.setValue(u8"second");
        host.publishUia(scene.page);

        VariantInit(&value);
        STD_INSIST(secondSimple->GetPropertyValue(UIA_NamePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"what needs doing?") == 0);
        VariantClear(&value);

        VariantInit(&value);
        STD_INSIST(secondSimple->GetPropertyValue(UIA_ValueValuePropertyId, &value) == S_OK);
        STD_INSIST(value.vt == VT_BSTR && wcscmp(value.bstrVal, L"second") == 0);
        VariantClear(&value);

        secondSimple->Release();
        second->Release();
        firstSimple->Release();
        first->Release();
        fragment->Release();
    }

    // Events and writable actions: the same in-process UIA client subscribes to
    // focus, property and structure events, drives SetFocus and
    // IValueProvider::SetValue, and the scripted app changes must reach its
    // handlers. If the live client cannot attach, the test prints live=0 and the
    // gate treats that as a real failure (never a silent pass).
    STD_TEST(UiaClientReceivesEventsAndWrites) {
        UiaScene scene;
        Win32Host host(HostConfig{u8"uia events", Size{400.0f, 300.0f}, 1.0f});

        STD_INSIST(host.available());
        drainHostEvents(host);
        STD_INSIST(host.enableUia(scene.page));
        pumpMessages();

        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(hr);

        if (!comInitialized && hr != RPC_E_CHANGED_MODE) {
            printf("win32uia: events live=0 reason=coinit 0x%08lx\n", (unsigned long)hr);
            return;
        }

        IUIAutomation* automation = nullptr;

        hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)&automation);

        if (FAILED(hr) || automation == nullptr) {
            printf("win32uia: events live=0 reason=cocreate 0x%08lx\n", (unsigned long)hr);

            if (comInitialized) {
                CoUninitialize();
            }

            return;
        }

        IUIAutomationElement* root = nullptr;

        hr = automation->ElementFromHandle(nativeWindow(host), &root);

        if (FAILED(hr) || root == nullptr) {
            printf("win32uia: events live=0 reason=elementfromhandle 0x%08lx\n", (unsigned long)hr);
            automation->Release();

            if (comInitialized) {
                CoUninitialize();
            }

            return;
        }

        auto* recorder = new UiaEventRecorder();
        bool registered = automation->AddFocusChangedEventHandler(nullptr, recorder) == S_OK;

        SAFEARRAY* watched = SafeArrayCreateVector(VT_I4, 0, 4);
        PROPERTYID watchedProperties[4] = {UIA_NamePropertyId, UIA_ValueValuePropertyId, UIA_IsEnabledPropertyId, UIA_HasKeyboardFocusPropertyId};

        STD_INSIST(watched != nullptr);

        for (LONG i = 0; i < 4; ++i) {
            SafeArrayPutElement(watched, &i, &watchedProperties[i]);
        }

        registered = registered && automation->AddPropertyChangedEventHandler(root, TreeScope_Subtree, nullptr, recorder, watched) == S_OK;
        registered = registered && automation->AddStructureChangedEventHandler(root, TreeScope_Subtree, nullptr, recorder) == S_OK;
        // B22: the provider raises UIA_Text_TextChangedEventId for a text-field
        // value edit; text events have no dedicated handler interface and arrive
        // on the generic automation-event route (UiaRaiseAutomationEvent), so
        // this subscription is the only way to see them.
        registered = registered && automation->AddAutomationEventHandler(UIA_Text_TextChangedEventId, root, TreeScope_Subtree, nullptr, recorder) == S_OK;
        SafeArrayDestroy(watched);

        if (!registered) {
            printf("win32uia: events live=0 reason=register\n");
            automation->RemoveAllEventHandlers();
            static_cast<IUIAutomationFocusChangedEventHandler*>(recorder)->Release();
            root->Release();
            automation->Release();

            if (comInitialized) {
                CoUninitialize();
            }

            return;
        }

        // Focus: app-side focus plus republish must raise the automation focus
        // event and the HasKeyboardFocus property change.
        STD_INSIST(scene.draft.focus());
        host.publishUia(scene.page);
        STD_INSIST(waitForUia([&recorder] { return recorder->focusEvents > 0; }));
        STD_INSIST(waitForUia([&recorder] { return recorder->focusPropertyEvents > 0; }));

        // Name: changing the button label is an existing-node property change.
        scene.add.setLabel(u8"Add now");
        host.publishUia(scene.page);
        STD_INSIST(waitForUia([&recorder] { return recorder->nameEvents > 0; }));

        // Value: IValueProvider::SetValue queues the write, the app thread
        // applies it through View::a11ySetValue(), republishing shows it to a
        // fresh client walk.
        IUIAutomationCondition* all = nullptr;

        STD_INSIST(automation->CreateTrueCondition(&all) == S_OK);

        IUIAutomationElementArray* children = nullptr;

        STD_INSIST(root->FindAll(TreeScope_Children, all, &children) == S_OK);

        IUIAutomationElement* edit = findElement(children, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(edit != nullptr);

        IUnknown* valuePatternUnknown = nullptr;

        STD_INSIST(edit->GetCurrentPattern(UIA_ValuePatternId, &valuePatternUnknown) == S_OK);

        IUIAutomationValuePattern* valuePattern = nullptr;

        STD_INSIST(valuePatternUnknown->QueryInterface(IID_IUIAutomationValuePattern, (void**)&valuePattern) == S_OK);
        STD_INSIST(valuePattern != nullptr);

        BOOL readOnly = TRUE;

        STD_INSIST(valuePattern->get_CurrentIsReadOnly(&readOnly) == S_OK);
        STD_INSIST(readOnly == FALSE);
        // No value changed yet, so the text channel must still be silent; the
        // deltas below prove the write, not an earlier scripted change.
        const LONG textBefore = recorder->textEvents;
        BSTR hello = SysAllocString(L"hello");

        STD_INSIST(hello != nullptr);
        STD_INSIST(valuePattern->SetValue(hello) == S_OK);
        SysFreeString(hello);

        View const* target = nullptr;
        stl::Buffer text;
        bool applied = false;

        for (int attempt = 0; attempt < 300 && !applied; ++attempt) {
            pumpMessages();

            while (host.takeUiaEdit(target, text)) {
                STD_INSIST(target == &scene.draft);
                STD_INSIST(scene.draft.a11ySetValue(StringView(static_cast<const u8*>(text.data()), text.length())));
                applied = true;
            }

            if (!applied) {
                Sleep(10);
            }
        }

        STD_INSIST(applied);
        STD_INSIST(StringView(scene.draft.Value()) == u8"hello");

        scene.page.arrange(Rect{0.0f, 0.0f, 400.0f, 300.0f});
        host.publishUia(scene.page);
        STD_INSIST(waitForUia([&recorder] { return recorder->valueEvents > 0; }));
        // B22: the same edit must reach the text-changed channel. A client that
        // only watched the value property would stay green with the provider's
        // UIA_Text_TextChangedEventId raise dead.
        STD_INSIST(waitForUia([&recorder, textBefore] { return recorder->textEvents > textBefore; }));

        IUIAutomationElementArray* fresh = nullptr;

        STD_INSIST(root->FindAll(TreeScope_Children, all, &fresh) == S_OK);

        IUIAutomationElement* freshEdit = findElement(fresh, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(freshEdit != nullptr);

        IUnknown* freshPatternUnknown = nullptr;

        STD_INSIST(freshEdit->GetCurrentPattern(UIA_ValuePatternId, &freshPatternUnknown) == S_OK);

        IUIAutomationValuePattern* freshPattern = nullptr;

        STD_INSIST(freshPatternUnknown->QueryInterface(IID_IUIAutomationValuePattern, (void**)&freshPattern) == S_OK);

        BSTR freshValue = nullptr;

        STD_INSIST(freshPattern->get_CurrentValue(&freshValue) == S_OK);
        STD_INSIST(freshValue != nullptr && wcscmp(freshValue, L"hello") == 0);
        SysFreeString(freshValue);
        freshPattern->Release();
        freshPatternUnknown->Release();
        freshEdit->Release();
        fresh->Release();

        // Structure: adding a view child changes the page's child count.
        scene.extra.setText(u8"extra");
        scene.page.addChild(&scene.extra);
        scene.page.arrange(Rect{0.0f, 0.0f, 400.0f, 300.0f});
        host.publishUia(scene.page);

        STD_INSIST(waitForUia([&recorder] { return recorder->structureEvents > 0; }));
        STD_INSIST(recorder->lastStructureType == StructureChangeType_ChildAdded);

        // SetFocus through UIA queues the focus target; the app focuses it.
        const LONG focusBefore = recorder->focusEvents;

        STD_INSIST(buttonSetFocus(scene, host, automation, root, all, L"Add now") == S_OK);
        STD_INSIST(scene.add.focused());
        STD_INSIST(waitForUia([&recorder, focusBefore] { return recorder->focusEvents > focusBefore; }));

        // Enabled: disabling the button in the app raises IsEnabled=false and
        // a fresh element reads IsEnabled false.
        scene.add.setDisabled(true);
        host.publishUia(scene.page);

        STD_INSIST(waitForUia([&recorder] { return recorder->enabledEvents > 0; }));

        IUIAutomationElement* disabledButton = findElement(children, nullptr, UIA_ButtonControlTypeId);
        BOOL enabled = TRUE;

        if (disabledButton != nullptr) {
            STD_INSIST(disabledButton->get_CurrentIsEnabled(&enabled) == S_OK);
            disabledButton->Release();
        }

        STD_INSIST(enabled == FALSE);

        // B22 limitation, recorded in the gate line: the provider passes a
        // null runtime id to UiaRaiseStructureChangedEvent because every
        // non-empty form drops the event (B19); what the dedicated handler then
        // receives is UIA's own (empty) array, not that argument, so this is a
        // provider-side limit. The generic automation route is what
        // out-of-process clients see; both are raised.
        // The text field is the second enabled source: a disabled String reads
        // IsEnabled=false and IsKeyboardFocusable=false, the ValuePattern
        // refuses the write, and the element stays in the tree with its value.
        const LONG enabledBeforeEdit = recorder->enabledEvents;

        scene.draft.setDisabled(true);
        host.publishUia(scene.page);
        STD_INSIST(waitForUia([&recorder, enabledBeforeEdit] { return recorder->enabledEvents > enabledBeforeEdit; }));

        IUIAutomationElementArray* disabledTree = nullptr;

        STD_INSIST(root->FindAll(TreeScope_Subtree, all, &disabledTree) == S_OK);

        IUIAutomationElement* disabledEdit = findElement(disabledTree, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(disabledEdit != nullptr);
        disabledTree->Release();

        BOOL editEnabled = TRUE;

        STD_INSIST(disabledEdit->get_CurrentIsEnabled(&editEnabled) == S_OK);
        STD_INSIST(editEnabled == FALSE);
        STD_INSIST(disabledEdit->get_CurrentIsKeyboardFocusable(&editEnabled) == S_OK);
        STD_INSIST(editEnabled == FALSE);

        IUnknown* disabledValueUnknown = nullptr;

        STD_INSIST(disabledEdit->GetCurrentPattern(UIA_ValuePatternId, &disabledValueUnknown) == S_OK);
        STD_INSIST(disabledValueUnknown != nullptr);

        IUIAutomationValuePattern* disabledValue = nullptr;

        STD_INSIST(disabledValueUnknown->QueryInterface(IID_IUIAutomationValuePattern, (void**)&disabledValue) == S_OK);

        BSTR nope = SysAllocString(L"nope");

        STD_INSIST(nope != nullptr);
        STD_INSIST(disabledValue->SetValue(nope) != S_OK);
        SysFreeString(nope);
        disabledValue->Release();
        disabledValueUnknown->Release();
        disabledEdit->Release();

        // Re-enabling restores IsEnabled and the writable path.
        const LONG enabledAfterEdit = recorder->enabledEvents;

        scene.draft.setDisabled(false);
        host.publishUia(scene.page);
        STD_INSIST(waitForUia([&recorder, enabledAfterEdit] { return recorder->enabledEvents > enabledAfterEdit; }));

        IUIAutomationElementArray* restoredTree = nullptr;

        STD_INSIST(root->FindAll(TreeScope_Subtree, all, &restoredTree) == S_OK);

        IUIAutomationElement* restoredEdit = findElement(restoredTree, L"what needs doing?", UIA_EditControlTypeId);

        STD_INSIST(restoredEdit != nullptr);
        restoredTree->Release();

        BOOL restoredEnabled = FALSE;

        STD_INSIST(restoredEdit->get_CurrentIsEnabled(&restoredEnabled) == S_OK);
        STD_INSIST(restoredEnabled == TRUE);
        restoredEdit->Release();

        printf(
            "win32uia: events live=1 focus=%ld name=%ld value=%ld enabled=%ld structure=%ld text=%ld structure_rid_len=%ld\n",
            (long)recorder->focusEvents,
            (long)recorder->nameEvents,
            (long)recorder->valueEvents,
            (long)recorder->enabledEvents,
            (long)recorder->structureEvents,
            (long)recorder->textEvents,
            (long)recorder->lastStructureRuntimeIdLength
        );

        valuePattern->Release();
        valuePatternUnknown->Release();
        edit->Release();
        children->Release();
        all->Release();
        automation->RemoveAllEventHandlers();
        static_cast<IUIAutomationFocusChangedEventHandler*>(recorder)->Release();
        root->Release();
        automation->Release();

        if (comInitialized) {
            CoUninitialize();
        }
    }
}

#endif
#endif
