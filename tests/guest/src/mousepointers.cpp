// EnableMouseInPointer: a window hears of the mouse as of a pointer, and what it leaves to DefWindowProc comes once more as the older message of the
// mouse. That is so for all buttons, both wheels and the title bar. While a button is down, what became of its going down decides for the others.
#define _WIN32_WINNT 0x0A00
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

static HWND g_a, g_b;
enum Way { kLeave, kTake, kTakeDown, kLeaveDown, kTwice, kLoop };  // what a window does with the messages of a pointer
static Way g_way;

static bool is_mouse(UINT m) { return (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || (m >= WM_NCMOUSEMOVE && m <= WM_NCXBUTTONDBLCLK); }
static bool is_pointer(UINT m) { return m >= WM_NCPOINTERUPDATE && m <= WM_POINTERHWHEEL && m != WM_POINTERACTIVATE; }
static const char* name(HWND w) { return w == g_a ? "A" : w == g_b ? "B" : "another"; }

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_SETCURSOR) printf("  %s: cursor for %x, %x\n", name(w), HIWORD(b), LOWORD(b));
    if (m == WM_SYSCOMMAND || m == WM_CONTEXTMENU) return 0;
    if (is_mouse(m)) printf("  %s: %x, %llx\n", name(w), m, static_cast<unsigned long long>(a));
    if (!is_pointer(m)) return DefWindowProcW(w, m, a, b);
    POINTER_INFO i{};
    GetPointerInfo(GET_POINTERID_WPARAM(a), &i);
    printf("  %s: %x, %llx: flags %x, change %d, keys %lx, data %d, for %s\n", name(w), m, static_cast<unsigned long long>(a), i.pointerFlags, i.ButtonChangeType, i.dwKeyStates, static_cast<int>(i.InputData), name(i.hwndTarget));
    const bool down = m == WM_POINTERDOWN;
    if (g_way == kTake || g_way == (down ? kTakeDown : kLeaveDown)) return 0;
    if (g_way == kTwice) DefWindowProcW(w, m, a, b);
    if (g_way == kLoop && down)  // what comes in here is as if it had been taken
        for (MSG q; PeekMessageW(&q, nullptr, 0, 0, PM_REMOVE);) printf("  in it: %x\n", q.message), DispatchMessageW(&q);
    return DefWindowProcW(w, m, a, b);
}

static LRESULT CALLBACK hook(int code, WPARAM a, LPARAM b) {
    const MSG& m = *reinterpret_cast<MSG*>(b);
    if (code >= 0 && a && (is_mouse(m.message) || is_pointer(m.message))) printf("  a hook: %x\n", m.message);
    return CallNextHookEx(nullptr, code, a, b);
}

static POINT g_want;  // where the mouse was put: nothing is done when somebody else moves it

static void send(DWORD flags, DWORD data = 0, LONG x = 0, LONG y = 0) {
    POINT at;
    GetCursorPos(&at);
    if (labs(at.x - g_want.x) + labs(at.y - g_want.y) > 2) {
        if (GetAsyncKeyState(VK_LBUTTON) < 0) mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        printf("somebody else has the mouse\n"), exit(1);
    }
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags, i.mi.mouseData = data, i.mi.dx = x, i.mi.dy = y;
    SendInput(1, &i, sizeof i);
}

static void told(const char* step) {
    printf("%s\n", step);
    for (const DWORD end = GetTickCount() + 50; static_cast<int>(end - GetTickCount()) > 0; Sleep(2))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static void go(int x, int y) {
    const int l = GetSystemMetrics(SM_XVIRTUALSCREEN), t = GetSystemMetrics(SM_YVIRTUALSCREEN), w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    send(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0, static_cast<LONG>(((x - l) * 65536LL + 32768) / w), static_cast<LONG>(((y - t) * 65536LL + 32768) / h));
    g_want = {x, y};
}

static void move(const char* step, int x, int y) { go(x, y), told(step); }
static void button(const char* step, DWORD flags, DWORD data = 0) { send(flags, data), told(step); }

static void look(UINT lo, UINT hi, bool take) {
    MSG m;
    if (PeekMessageW(&m, nullptr, lo, hi, take ? PM_REMOVE : PM_NOREMOVE)) printf("  %s of %x to %x: %x\n", take ? "taken" : "seen", lo, hi, m.message);
    else printf("  none of %x to %x\n", lo, hi);
    if (take && is_pointer(m.message)) DispatchMessageW(&m);
}

static void ask(BOOL on) {
    SetLastError(0);
    const BOOL done = EnableMouseInPointer(on);
    printf("EnableMouseInPointer(%d): %d, %lu", on, done, GetLastError());
    printf(", now %d\n", IsMouseInPointerEnabled());
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    printf("at first: %d\n", IsMouseInPointerEnabled());
    ask(2), ask(TRUE), ask(TRUE), ask(FALSE);

    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"mousepointers", c.hCursor = LoadCursor(nullptr, IDC_ARROW), c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&c);
    POINT home;
    GetCursorPos(&home);
    g_a = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"A", WS_OVERLAPPEDWINDOW, 300, 200, 300, 220, nullptr, nullptr, nullptr, nullptr);
    g_b = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, c.lpszClassName, L"B", WS_POPUP, 620, 200, 200, 220, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(g_b, SW_SHOWNOACTIVATE), ShowWindow(g_a, SW_SHOW), SetForegroundWindow(g_a);
    told("windows");
    SetWindowsHookExW(WH_GETMESSAGE, hook, nullptr, GetCurrentThreadId());
    g_want = home;

    move("over A, which leaves them", 340, 300);
    float t[16];
    const auto transform = reinterpret_cast<BOOL(WINAPI*)(UINT32, UINT32, float*)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerInputTransform")));
    const BOOL has = transform(1, 1, t);
    printf("a transform: %d, %lu\n", has, GetLastError());
    for (const Way way : {kLeave, kTake}) {
        g_way = way;
        if (way == kTake) printf("A takes them\n");
        button("left down", MOUSEEVENTF_LEFTDOWN), move("moved", 344, 300), button("right down, too", MOUSEEVENTF_RIGHTDOWN), button("left up", MOUSEEVENTF_LEFTUP), button("right up", MOUSEEVENTF_RIGHTUP);
        button("middle down", MOUSEEVENTF_MIDDLEDOWN), button("middle up", MOUSEEVENTF_MIDDLEUP), button("side button down", MOUSEEVENTF_XDOWN, XBUTTON1), button("side button up", MOUSEEVENTF_XUP, XBUTTON1);
        button("wheel", MOUSEEVENTF_WHEEL, static_cast<DWORD>(-120)), button("wheel to the side", MOUSEEVENTF_HWHEEL, 120);
        move("to B", 700, 300), move("to A", 340, 300);
    }
    g_way = kLeave, printf("A leaves them\n");
    button("left down", MOUSEEVENTF_LEFTDOWN), move("over B", 700, 300), button("left up there", MOUSEEVENTF_LEFTUP), move("moved", 702, 300), move("to A", 340, 300);
    g_way = kTakeDown, printf("A takes only what goes down\n");
    button("left down", MOUSEEVENTF_LEFTDOWN), move("moved", 344, 300), button("left up", MOUSEEVENTF_LEFTUP), move("moved", 340, 300);
    g_way = kLeaveDown, printf("A leaves only what goes down\n");
    button("left down", MOUSEEVENTF_LEFTDOWN), move("moved", 344, 300), button("left up", MOUSEEVENTF_LEFTUP), move("moved", 340, 300);
    g_way = kTwice, printf("A leaves them twice\n");
    button("left down", MOUSEEVENTF_LEFTDOWN), button("left up", MOUSEEVENTF_LEFTUP);
    g_way = kLoop, printf("A has a loop before it leaves what goes down\n");
    button("left down", MOUSEEVENTF_LEFTDOWN), button("left up", MOUSEEVENTF_LEFTUP);
    g_way = kLeave;
    move("to the title bar", 420, 215), button("left down there", MOUSEEVENTF_LEFTDOWN), button("left up there", MOUSEEVENTF_LEFTUP);
    g_way = kTake;
    move("the same, and A takes them", 470, 215), button("left down there", MOUSEEVENTF_LEFTDOWN), button("left up there", MOUSEEVENTF_LEFTUP), move("over A", 340, 300);

    // Nobody has moved the mouse: that is no message of a pointer
    SetWindowPos(g_b, HWND_TOPMOST, 260, 230, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE), told("B comes to where the mouse is");
    SetWindowPos(g_b, HWND_TOPMOST, 620, 200, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE), told("and goes"), move("moved", 342, 300);

    // Who asks for messages of the mouse gets those of the pointer, too
    g_way = kLeave, printf("messages by their numbers\n");
    send(MOUSEEVENTF_LEFTDOWN), Sleep(40);
    look(WM_MOUSEFIRST, WM_MOUSELAST, false), look(WM_POINTERUP, WM_POINTERUP, false), look(WM_LBUTTONUP, WM_LBUTTONUP, false), look(WM_POINTERDOWN, WM_POINTERDOWN, true);
    look(WM_POINTERUPDATE, WM_POINTERUP, false), look(0, 0, false), look(WM_LBUTTONDOWN, WM_LBUTTONDOWN, true);
    send(MOUSEEVENTF_LEFTUP), Sleep(40);
    look(WM_MOUSEFIRST, WM_MOUSELAST, true), look(WM_MOUSEFIRST, WM_MOUSELAST, true), look(WM_MOUSEFIRST, WM_MOUSELAST, true);

    DestroyWindow(g_a), DestroyWindow(g_b);
    go(home.x, home.y);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
