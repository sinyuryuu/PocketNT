// Fingers as programs get them: WM_POINTER messages, WM_TOUCH where a window asked for it, and the mouse for what nobody took.
#include <windows.h>

#include <cstdio>

static int g_takes;  // the window handles pointer messages itself
static int g_step;

static void flags(unsigned f) {
    printf("%s%s%s%s%s%s", f & POINTER_FLAG_INRANGE ? " range" : "", f & POINTER_FLAG_INCONTACT ? " contact" : "", f & POINTER_FLAG_PRIMARY ? " primary" : "",
           f & POINTER_FLAG_DOWN ? " down" : "", f & POINTER_FLAG_UPDATE ? " update" : "", f & POINTER_FLAG_UP ? " up" : "");
}

static UINT32 g_first;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_POINTERDOWN: case WM_POINTERUPDATE: case WM_POINTERUP: {
        UINT32 id = GET_POINTERID_WPARAM(w);
        if (!g_first) g_first = id;
        POINTER_INPUT_TYPE type = 0;
        POINTER_INFO p{};
        BOOL typed = GetPointerType(id, &type), told = GetPointerInfo(id, &p);
        POINT at = p.ptPixelLocation;
        ScreenToClient(h, &at);
        POINTER_TOUCH_INFO frame[10];
        UINT32 n = 10;
        BOOL all = GetPointerFrameTouchInfo(id, &n, frame);
        printf("%s finger %u: type %d %lu, info %d at %ld,%ld,", m == WM_POINTERDOWN ? "down" : m == WM_POINTERUP ? "up" : "move", id - g_first, typed, type, told,
               at.x, at.y);
        flags(p.pointerFlags);
        printf(", of %d %u\n", all, n);
        if (g_takes) return 0;
        break;
    }
    case WM_TOUCH: {
        TOUCHINPUT t[10];
        UINT n = LOWORD(w);
        BOOL ok = GetTouchInputInfo((HTOUCHINPUT)l, n, t, sizeof(TOUCHINPUT));
        printf("WM_TOUCH %u: %d", n, ok);
        for (UINT i = 0; ok && i < n; ++i) {
            POINT at{t[i].x / 100, t[i].y / 100};
            ScreenToClient(h, &at);
            printf(" [%ld,%ld%s%s%s%s]", at.x, at.y, t[i].dwFlags & TOUCHEVENTF_DOWN ? " down" : "", t[i].dwFlags & TOUCHEVENTF_MOVE ? " move" : "",
                   t[i].dwFlags & TOUCHEVENTF_UP ? " up" : "", t[i].dwFlags & TOUCHEVENTF_PRIMARY ? " primary" : "");
        }
        printf(", closed %d\n", CloseTouchInputHandle((HTOUCHINPUT)l));
        return 0;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        printf("%s at %d,%d, of a finger %d\n", m == WM_LBUTTONDOWN ? "button down" : "button up", (short)LOWORD(l), (short)HIWORD(l),
               (GetMessageExtraInfo() & 0xFFFFFF80) == 0xFF515780);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void pump(DWORD ms) {
    for (DWORD end = GetTickCount() + ms; (int)(end - GetTickCount()) > 0;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

static HWND g_window;

static void contact(POINTER_TOUCH_INFO& t, UINT32 id, int x, int y, POINTER_FLAGS f) {
    POINT at{x, y};
    ClientToScreen(g_window, &at);
    t = {};
    t.pointerInfo.pointerType = PT_TOUCH;
    t.pointerInfo.pointerId = id;
    t.pointerInfo.pointerFlags = f;
    t.pointerInfo.ptPixelLocation = at;
    t.rcContact = {at.x - 2, at.y - 2, at.x + 2, at.y + 2};
    t.touchMask = TOUCH_MASK_CONTACTAREA;
}

int main() {
    constexpr POINTER_FLAGS kHeld = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"Touches";
    c.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&c);
    g_window = CreateWindowExW(WS_EX_TOPMOST, L"Touches", L"Touches", WS_POPUP | WS_VISIBLE, 100, 100, 300, 300, nullptr, nullptr, c.hInstance, nullptr);
    SetForegroundWindow(g_window);
    pump(300);
    printf("injection: %d\n", InitializeTouchInjection(5, TOUCH_FEEDBACK_NONE));
    POINTER_TOUCH_INFO t[2];

    puts("-- two fingers, for a window that takes them");
    g_takes = 1;
    contact(t[0], 0, 50, 60, kHeld | POINTER_FLAG_DOWN);
    printf("sent %d\n", InjectTouchInput(1, t));
    pump(50);
    contact(t[0], 0, 50, 60, kHeld | POINTER_FLAG_UPDATE);
    contact(t[1], 1, 150, 160, kHeld | POINTER_FLAG_DOWN);
    printf("sent %d\n", InjectTouchInput(2, t));
    pump(50);
    contact(t[0], 0, 50, 60, POINTER_FLAG_UP);
    contact(t[1], 1, 150, 160, POINTER_FLAG_UP);
    printf("sent %d\n", InjectTouchInput(2, t));
    pump(50);

    puts("-- a tap that nobody takes");
    g_takes = 0;
    g_first = 0;
    contact(t[0], 0, 70, 80, kHeld | POINTER_FLAG_DOWN);
    InjectTouchInput(1, t);
    pump(50);
    contact(t[0], 0, 70, 80, POINTER_FLAG_UP);
    InjectTouchInput(1, t);
    pump(300);

    puts("-- a window for WM_TOUCH");
    g_first = 0;
    ULONG f = 99;
    printf("before %d", IsTouchWindow(g_window, &f));
    printf(", registered %d", RegisterTouchWindow(g_window, TWF_WANTPALM));
    printf(", now %d", IsTouchWindow(g_window, &f));
    printf(" %lu\n", f);
    contact(t[0], 0, 90, 100, kHeld | POINTER_FLAG_DOWN);
    InjectTouchInput(1, t);
    pump(50);
    contact(t[0], 0, 90, 100, POINTER_FLAG_UP);
    InjectTouchInput(1, t);
    pump(300);
    printf("unregistered %d, then %d\n", UnregisterTouchWindow(g_window), IsTouchWindow(g_window, nullptr));
}
