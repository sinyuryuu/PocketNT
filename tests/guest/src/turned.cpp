// The screen is turned while Start or another popup of the taskbar is open: each goes to its place on the new screen. So does Start when the round
// corners change, and a notification when the scale does. Waits for the desktop.
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdlib>

template <typename F> static bool wait(int ms, F so) {
    MSG m;
    for (const ULONGLONG until = GetTickCount64() + ms; !so() && GetTickCount64() < until; Sleep(10))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    return so();
}
static void rest(int ms) { wait(ms, [] { return false; }); }

static HWND bar() { return FindWindowW(L"Shell_TrayWnd", nullptr); }

static RECT place_of(HWND w) {
    RECT r{};
    GetWindowRect(w, &r);
    return r;
}

static bool desktop() {
    HWND view = FindWindowExW(FindWindowW(L"Progman", nullptr), nullptr, L"SHELLDLL_DefView", nullptr);
    return FindWindowExW(view, nullptr, L"SysListView32", nullptr) && bar();
}

static void press(BYTE key, BYTE with = 0) {
    if (with) keybd_event(with, 0, 0, 0);
    keybd_event(key, 0, 0, 0);
    keybd_event(key, 0, KEYEVENTF_KEYUP, 0);
    if (with) keybd_event(with, 0, KEYEVENTF_KEYUP, 0);
}

// Popups slide in, and a phone with much to do takes longer for it: until one has stayed where it is while the taskbar answered some times.
static void settle(HWND popup) {
    RECT last = place_of(popup);
    for (int same = 0, tries = 0; same < 6 && tries < 100; ++tries) {
        DWORD_PTR answer;
        SendMessageTimeoutW(popup, WM_NULL, 0, 0, SMTO_NORMAL, 10000, &answer);
        rest(60);
        const RECT now = place_of(popup);
        same = EqualRect(&now, &last) ? same + 1 : 0;
        last = now;
    }
}

static const NOTIFYICONIDENTIFIER *g_icon;  // what the popup is over, whose place depends on how wide the clock is, and so on the day

static void say(const char *what, HWND popup) {
    RECT r = place_of(popup), work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (g_icon) {
        RECT icon{};
        Shell_NotifyIconGetRect(g_icon, &icon);
        printf("%s on %ldx%ld: %s, over the arrow: %d, %ld from below\n", what, work.right - work.left, work.bottom - work.top, IsWindowVisible(popup) ? "open" : "closed",
               labs(r.left + r.right - icon.left - icon.right) <= 2, work.bottom - r.bottom);
        return;
    }
    printf("%s on %ldx%ld: %s, %ld from the left, %ld from the right, %ld from below\n", what, work.right - work.left, work.bottom - work.top,
           IsWindowVisible(popup) ? "open" : "closed", r.left - work.left, work.right - r.right, work.bottom - r.bottom);
}

// What the app sends: width, height, and the DPI if it is another one.
static void change(HWND popup, const char *to) {
    const RECT before = place_of(popup), screen = place_of(bar());
    FILE *f = fopen("C:\\t\\turn.in", "ab");
    if (!f) return;
    fprintf(f, "z %s\n", to);
    fclose(f);
    wait(20000, [&] { return place_of(bar()).right != screen.right; });
    wait(3000, [&] { const RECT now = place_of(popup); return !EqualRect(&now, &before); });
    settle(popup);
}
static void turn(HWND popup) { change(popup, place_of(bar()).right == 412 ? "915 412" : "412 915"); }

static void close(HWND popup) {
    press(VK_ESCAPE);
    wait(5000, [&] { return !IsWindowVisible(popup); });
}

static HWND look(const char *what, const wchar_t *name) {
    HWND popup = FindWindowW(name, nullptr);
    if (!wait(10000, [&] { return IsWindowVisible(popup); })) printf("%s did not open\n", what);
    settle(popup);
    say(what, popup);
    turn(popup);
    say(what, popup);
    return popup;
}

static COLORREF pixel(int x, int y) {
    HDC screen = GetDC(nullptr);
    const COLORREF c = GetPixel(screen, x, y);
    ReleaseDC(nullptr, screen);
    return c;
}

// Whether the first program that was found is marked up to the right side of Start.
static bool marked() {
    const RECT r = place_of(FindWindowW(L"PntStart", nullptr));
    return pixel(r.right - 40, r.top + 90) != pixel(r.right - 40, r.top + 200);
}

static void with_menu(const char *what, HWND of, int x, int y) {
    auto open = [] { return IsWindowVisible(FindWindowW(L"#32768", nullptr)); };
    PostMessageW(of, WM_RBUTTONUP, 0, MAKELPARAM(x, y));
    printf("a menu of %s is open: %d", what, wait(5000, open));
    turn(of);
    wait(5000, [&] { return !open(); });
    printf(", and after a turn: %d\n", open());
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!wait(60000, desktop)) return printf("no desktop\n"), 1;
    rest(3000);
    turn(bar());  // upright

    press(VK_LWIN);
    HWND start = look("Start", L"PntStart");
    for (const char *c = "notepad"; *c; ++c) PostMessageW(start, WM_CHAR, *c, 0);
    printf("a program is found and marked: %d\n", wait(20000, marked));
    turn(start);
    say("Start", start);
    turn(start);
    say("Start", start);
    printf("marked in all of the new width: %d\n", marked());

    with_menu("Start", start, 100, 90);
    const UINT corners = RegisterWindowMessageW(L"PntLook");  // how the app tells the taskbar of round corners
    SendMessageW(bar(), corners, 30, 0);
    say("Start between round corners", start);
    SendMessageW(bar(), corners, 0, 0);
    press(VK_ESCAPE);  // clears what was typed; the next one closes Start
    close(start);
    with_menu("the taskbar", bar(), 300, 20);

    NOTIFYICONDATAW n{sizeof n};
    n.hWnd = CreateWindowW(L"STATIC", L"turned", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 200, nullptr, nullptr, nullptr, nullptr);
    n.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32516));
    n.uFlags = NIF_ICON;
    for (n.uID = 1; n.uID <= 3; ++n.uID) Shell_NotifyIconW(NIM_ADD, &n);  // the third one is behind the arrow
    press(VK_TAB, VK_LWIN);
    close(look("the open windows", L"PntSwitcher"));

    NOTIFYICONIDENTIFIER third{sizeof third, n.hWnd, 3};
    RECT r{};
    Shell_NotifyIconGetRect(&third, &r);
    PostMessageW(bar(), WM_LBUTTONDOWN, 0, MAKELPARAM((r.left + r.right) / 2, 20));
    PostMessageW(bar(), WM_LBUTTONUP, 0, MAKELPARAM((r.left + r.right) / 2, 20));
    g_icon = &third;
    close(look("the hidden icons", L"PntHiddenIcons"));
    g_icon = nullptr;

    n.uID = 1;
    n.uFlags = NIF_INFO;
    lstrcpyW(n.szInfo, L"The screen is turned.");
    Shell_NotifyIconW(NIM_MODIFY, &n);
    HWND note = look("a notification", L"PntToast");
    PostMessageW(note, WM_MOUSEMOVE, 0, 0);  // its time begins again
    change(note, "915 412 144");
    say("a notification with another scale", note);
    change(bar(), "412 915 96");
    press('N', VK_LWIN);
    close(look("all notifications", L"PntNotifications"));
}
