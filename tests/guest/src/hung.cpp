// Programs that no longer look at their messages, and the taskbar: its buttons for them do nothing, but those of the others go on working, as
// everything else that the taskbar does. What such a window was asked for in the meantime happens once its program goes on. Waits for the desktop.
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>

static HANDLE g_stuck, g_wake;

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(w, msg, wp, lp);
}

static HWND make(const wchar_t *title) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"hung";
    c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    c.hIcon = LoadIconW(0, MAKEINTRESOURCEW(32515));
    RegisterClassW(&c);
    return CreateWindowW(L"hung", title, WS_OVERLAPPEDWINDOW, 100, 100, 500, 300, 0, 0, 0, 0);
}

static void pump(DWORD ms) {
    MSG m;
    for (const DWORD from = GetTickCount(); GetTickCount() - from < ms; Sleep(10))
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

// ---- the program that hangs ---------------------------------------------------------------------

enum Kind { kSleeps, kBusy, kMinimized, kHidden, kMaximized, kWaits, kKinds };
static const char *const kNames[] = {"sleeps", "busy", "minimized", "hidden, then shown", "maximized", "waits for a thread"};

static int hang(int kind) {
    HWND w = make(L"hangs");
    if (kind == kHidden) pump(200);
    ShowWindow(w, kind == kMinimized ? SW_SHOWMINNOACTIVE : kind == kMaximized ? SW_MAXIMIZE : SW_SHOW);
    if (kind != kHidden) pump(200);
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof icon;
    icon.hWnd = w;
    icon.uFlags = NIF_ICON | NIF_MESSAGE;
    icon.uCallbackMessage = WM_USER;
    icon.hIcon = LoadIconW(0, MAKEINTRESOURCEW(32515));
    Shell_NotifyIconW(NIM_ADD, &icon);
    SetEvent(g_stuck);
    if (kind == kBusy) {
        while (WaitForSingleObject(g_wake, 0) != WAIT_OBJECT_0)
            for (volatile int i = 0; i < 100000; i = i + 1) {}
    } else if (kind == kWaits) {
        HANDLE t = CreateThread(0, 0, [](void *) WINAPI -> DWORD { return WaitForSingleObject(g_wake, INFINITE); }, 0, 0, 0);
        WaitForSingleObject(t, INFINITE);
    } else {
        while (WaitForSingleObject(g_wake, 0) != WAIT_OBJECT_0) Sleep(50);
    }
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) DispatchMessageW(&m);
    Shell_NotifyIconW(NIM_DELETE, &icon);
    return 0;
}

// ---- the taskbar --------------------------------------------------------------------------------

static HWND g_bar;

static int px(int v) { return MulDiv(v, GetDpiForSystem(), 96); }

static const char *yes(bool b) { return b ? "yes" : "no"; }

static void click(int x) {
    const LPARAM at = MAKELPARAM(x, px(20));
    PostMessageW(g_bar, WM_LBUTTONDOWN, MK_LBUTTON, at);
    PostMessageW(g_bar, WM_LBUTTONUP, 0, at);
}
static int button(int i) { return px(142) + i * px(172) + px(86); }
static int from_right(int v) { return GetSystemMetrics(SM_CXSCREEN) - px(v); }

static bool g_lost;  // it answered no more: neither will it to what comes next, until the program goes on

template <typename F>
static bool soon(F f) {
    for (int i = 0; i < (g_lost ? 1 : 150); ++i, pump(20))
        if (f()) return true;
    return false;
}

// Whether clicks still do something: the clock opens the list of notifications and closes it. A message that is sent would say nothing, as a
// thread that waits for another one still answers those.
static bool answers() {
    pump(50);
    HWND list = FindWindowW(L"PntNotifications", 0);
    for (int open = 1; open >= 0 && !g_lost; --open) {
        click(from_right(60));
        g_lost = !soon([&] { return IsWindowVisible(list) == open; });
    }
    return !g_lost;
}

static void press(BYTE vk) {
    keybd_event(VK_LWIN, 0, 0, 0);
    keybd_event(vk, 0, 0, 0);
    keybd_event(vk, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_LWIN, 0, KEYEVENTF_KEYUP, 0);
}

// How long a call may take that does not wait for the window's thread.
template <typename F>
static bool at_once(F f) {
    struct Job { F *f; } job{&f};
    HANDLE t = CreateThread(0, 0, [](void *p) WINAPI -> DWORD { (*static_cast<Job *>(p)->f)(); return 0; }, &job, 0, 0);
    const bool ok = WaitForSingleObject(t, 2000) == WAIT_OBJECT_0;
    if (!ok) SetEvent(g_wake), WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return ok;
}

static bool g_only_calls;

static void with(int kind, HWND own) {
    wchar_t line[MAX_PATH + 8];
    const DWORD n = GetModuleFileNameW(0, line, MAX_PATH);
    wsprintfW(line + n, L" %d", kind);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION p{};
    ResetEvent(g_stuck);
    ResetEvent(g_wake);
    if (!CreateProcessW(0, line, 0, 0, FALSE, 0, 0, 0, &si, &p)) return void(printf("not started\n"));
    WaitForSingleObject(g_stuck, 20000);
    HWND w = FindWindowW(L"hung", L"hangs");
    pump(300);  // it has its button now
    printf("%s:", kNames[kind]);
    if (g_only_calls) {
        SetForegroundWindow(own);
        pump(300);
        printf(" minimize %s", yes(at_once([&] { ShowWindowAsync(w, SW_MINIMIZE); })));
        printf(", restore %s", yes(at_once([&] { ShowWindowAsync(w, SW_SHOWNOACTIVATE); })));
        printf(", move %s", yes(at_once([&] { SetWindowPos(w, 0, 60, 70, 410, 310, SWP_ASYNCWINDOWPOS | SWP_NOZORDER | SWP_NOACTIVATE); })));
        HWND gone = make(L"");
        printf(", behind another one %s", yes(at_once([&] { SetWindowPos(w, gone, 0, 0, 0, 0, SWP_ASYNCWINDOWPOS | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); })));
        DestroyWindow(gone);
        WINDOWPLACEMENT place{sizeof place};
        GetWindowPlacement(w, &place);
        place.flags = 4;  // WPF_ASYNCWINDOWPLACEMENT
        place.showCmd = SW_SHOWMINNOACTIVE;
        printf(", placement %s", yes(at_once([&] { SetWindowPlacement(w, &place); })));
        printf(", still as it was: %s", yes(!IsIconic(w)));
    } else {
        click(button(1));
        printf(" its button %s", yes(answers()));
        click(button(1));
        printf(", again %s", yes(answers()));
        PostMessageW(g_bar, WM_RBUTTONUP, 0, MAKELPARAM(button(1), px(20)));
        printf(", its menu %s", yes(answers()));
        click(from_right(10 + 88 + 4 + 11));
        printf(", its icon %s", yes(answers()));
        HWND all = FindWindowW(L"PntSwitcher", 0);
        for (int open = 1; open >= 0; --open) {
            click(px(46 + 23));
            g_lost = !soon([&] { return IsWindowVisible(all) == open; }) || g_lost;
        }
        printf(", all windows %s", yes(answers()));
        press(VK_LEFT);
        printf(", half the screen %s\n", yes(answers()));
        SetForegroundWindow(own);
        printf("  another one: in front %s", yes(soon([&] { return GetForegroundWindow() == own; })));
        pump(300);
        click(button(0));
        printf(", minimized %s", yes(soon([&] { return IsIconic(own) != 0; })));
        pump(300);
        click(button(0));
        printf(", back %s", yes(soon([&] { return !IsIconic(own) && GetForegroundWindow() == own; })));
        click(from_right(5));
        printf(", the desktop shown %s", yes(soon([&] { return IsIconic(own) != 0; })));
        click(from_right(5));
        printf(", and back %s", yes(soon([&] { return !IsIconic(own); })));
        printf(", the taskbar answers %s", yes(answers()));
    }
    SetEvent(g_wake);
    g_lost = false;
    if (g_only_calls) printf(", then: %s", yes(soon([&] { return IsIconic(w) != 0; })));
    if (g_only_calls) {  // the one to go behind is no more: it did not come to the top for that
        HWND k = GetTopWindow(0);
        while (k && k != own && k != w) k = GetWindow(k, GW_HWNDNEXT);
        printf(", not on top %s", yes(k == own));
    }
    PostMessageW(w, WM_CLOSE, 0, 0);
    const bool ended = [&] { for (int i = 0; i < 500; ++i, pump(20)) if (WaitForSingleObject(p.hProcess, 0) == WAIT_OBJECT_0) return true; return false; }();
    printf(", it goes on %s\n", yes(ended));
    if (!ended) TerminateProcess(p.hProcess, 1);
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    if (!g_only_calls) {
        if (IsIconic(own)) ShowWindow(own, SW_RESTORE);
        SetForegroundWindow(own);
    }
    pump(300);
    fflush(stdout);
}

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_stuck = CreateEventW(0, TRUE, FALSE, L"hung-stuck");
    g_wake = CreateEventW(0, TRUE, FALSE, L"hung-wake");
    if (argc > 1) return hang(atoi(argv[1]));
    for (int i = 0; i < 300 && !IsWindowVisible(g_bar); ++i, pump(100)) g_bar = FindWindowW(L"Shell_TrayWnd", 0);
    pump(3000);  // the desktop comes to the front as it starts
    HWND own = make(L"works");
    ShowWindow(own, SW_SHOW);
    SetForegroundWindow(own);
    pump(1500);

    // Normal windows, as before.
    click(button(0));
    printf("minimized %s", yes(soon([&] { return IsIconic(own) != 0; })));
    pump(300);
    click(button(0));
    printf(", back %s", yes(soon([&] { return !IsIconic(own) && GetForegroundWindow() == own; })));
    ShowWindow(own, SW_MAXIMIZE);
    pump(300);
    click(button(0));
    printf(", from maximized %s", yes(soon([&] { return IsIconic(own) != 0; })));
    pump(300);
    click(button(0));
    printf(", back %s", yes(soon([&] { return IsZoomed(own) && GetForegroundWindow() == own; })));
    pump(300);
    click(from_right(5));
    printf(", the desktop shown %s", yes(soon([&] { return IsIconic(own) != 0; })));
    pump(300);
    click(from_right(5));
    printf(", and back %s\n", yes(soon([&] { return IsZoomed(own) != 0; })));
    ShowWindow(own, SW_RESTORE);
    fflush(stdout);

    for (int kind = 0; kind < kKinds; ++kind) with(kind, own);
    g_only_calls = true;
    with(kSleeps, own);
}
