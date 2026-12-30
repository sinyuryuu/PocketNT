// An icon in the notification area, and what the taskbar tells about itself. Waits for the desktop.
// tray.exe SECONDS on a desktop waits for clicks on the icon, and writes them to C:\t\tray.out.
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const UINT kCallback = WM_APP + 1;
static FILE *g_out = stdout;
static bool g_wait, g_shown, g_clicked, g_menu;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == kCallback && LOWORD(lp) == NIN_BALLOONSHOW) g_shown = true;
    if (m == kCallback && HIWORD(lp) == 9 && LOWORD(lp) == NIN_SELECT) g_clicked = true;
    if (m == kCallback && HIWORD(lp) == 9 && LOWORD(lp) == WM_CONTEXTMENU) g_menu = true;
    if (m == kCallback && LOWORD(lp) != WM_MOUSEMOVE && g_wait) {
        fprintf(g_out, "icon %d: %x at %d, %d\n", HIWORD(lp), LOWORD(lp), (short)LOWORD(wp), (short)HIWORD(wp));
        fflush(g_out);
        if (LOWORD(lp) == WM_CONTEXTMENU) PostQuitMessage(0);
    }
    if (m == WM_TIMER) PostQuitMessage(1);
    return DefWindowProcW(w, m, wp, lp);
}

static HWND taskbar() {
    HWND w = FindWindowW(L"Shell_TrayWnd", nullptr);
    return IsWindowVisible(w) ? w : nullptr;
}

static const char *yes(bool b) { return b ? "yes" : "no"; }

// Until it is so, for 5 seconds.
template <typename F> static bool wait(F so) {
    MSG m;
    for (int i = 0; i < 500 && !so(); ++i, Sleep(10))
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    return so();
}

static bool inside(const RECT &r, HWND w) {
    RECT all, both;
    return GetWindowRect(w, &all) && IntersectRect(&both, &r, &all) && EqualRect(&both, &r);
}

static void click(HWND to, const RECT &r, UINT down, UINT up) {
    POINT p{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    ScreenToClient(to, &p);
    PostMessageW(to, down, 0, MAKELPARAM(p.x, p.y));
    PostMessageW(to, up, 0, MAKELPARAM(p.x, p.y));
}

// The third icon is behind an arrow.
static void behind_arrow(NOTIFYICONDATAW n) {
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    for (n.uID = 8; n.uID <= 9; ++n.uID) {
        Shell_NotifyIconW(NIM_ADD, &n);
        Shell_NotifyIconW(NIM_SETVERSION, &n);
    }
    NOTIFYICONIDENTIFIER id{sizeof id, n.hWnd, 9};
    HWND more = FindWindowW(L"PntHiddenIcons", nullptr);
    auto open = [&] { return IsWindowVisible(more) != 0; };
    RECT r{};
    Shell_NotifyIconGetRect(&id, &r);
    fprintf(g_out, "third icon: in the taskbar %s, others shown %s\n", yes(inside(r, taskbar())), yes(open()));
    click(taskbar(), r, WM_LBUTTONDOWN, WM_LBUTTONUP);
    fprintf(g_out, "after a click on the arrow: shown %s", yes(wait(open)));
    Shell_NotifyIconGetRect(&id, &r);
    fprintf(g_out, ", the icon among them %s\n", yes(inside(r, more)));
    click(more, r, WM_LBUTTONDOWN, WM_LBUTTONUP);
    fprintf(g_out, "the program hears of a click: %s\n", yes(wait([] { return g_clicked; })));
    click(more, r, WM_RBUTTONDOWN, WM_RBUTTONUP);
    fprintf(g_out, "and is asked for its menu: %s\n", yes(wait([] { return g_menu; })));
    for (n.uID = 8; n.uID <= 9; ++n.uID) Shell_NotifyIconW(NIM_DELETE, &n);
    fprintf(g_out, "shown when none is left: %s\n", yes(!wait([&] { return !open(); })));
}

int main(int argc, char **argv) {
    g_wait = argc > 1;
    if (g_wait) g_out = fopen("C:\\t\\tray.out", "w");
    for (int i = 0; i < 300 && !taskbar(); ++i) Sleep(100);
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"tray";
    RegisterClassW(&c);
    HWND w = CreateWindowW(L"tray", L"tray", WS_POPUP, 0, 0, 10, 10, 0, 0, 0, 0);
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = w;
    n.uID = 7;
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = kCallback;
    n.hIcon = LoadIconW(0, MAKEINTRESOURCEW(32516));
    wcscpy(n.szTip, L"A test icon");
    fprintf(g_out, "modify before it is there: %d\n", Shell_NotifyIconW(NIM_MODIFY, &n));
    fprintf(g_out, "add: %d\n", Shell_NotifyIconW(NIM_ADD, &n));
    fprintf(g_out, "add again: %d\n", Shell_NotifyIconW(NIM_ADD, &n));
    n.uVersion = NOTIFYICON_VERSION_4;
    fprintf(g_out, "version: %d\n", Shell_NotifyIconW(NIM_SETVERSION, &n));
    n.uFlags = NIF_TIP | NIF_SHOWTIP;
    wcscpy(n.szTip, L"Another tip");
    fprintf(g_out, "modify: %d\n", Shell_NotifyIconW(NIM_MODIFY, &n));
    n.uFlags = NIF_INFO;
    wcscpy(n.szInfoTitle, L"Backup finished");
    wcscpy(n.szInfo, L"All 1,204 files were copied. Nothing was left out, and the next backup is tomorrow at 9:00.");
    n.dwInfoFlags = NIIF_INFO;
    fprintf(g_out, "notify: %d\n", Shell_NotifyIconW(NIM_MODIFY, &n));
    fprintf(g_out, "the program hears that it is shown: %s\n", yes(wait([] { return g_shown; })));
    RECT bar{}, r{};
    GetWindowRect(taskbar(), &bar);
    NOTIFYICONIDENTIFIER id{sizeof id, w, 7};
    HRESULT hr = Shell_NotifyIconGetRect(&id, &r);
    fprintf(g_out, "icon rect: %lx, in the taskbar %s\n", hr, yes(inside(r, taskbar())));
    APPBARDATA b{sizeof b};
    UINT_PTR ok = SHAppBarMessage(ABM_GETTASKBARPOS, &b);
    fprintf(g_out, "taskbar: %d, edge %u, its place %s\n", (int)ok, b.uEdge, EqualRect(&b.rc, &bar) ? "right" : "wrong");
    if (!g_wait) behind_arrow(n);
    fflush(g_out);
    if (g_wait) {
        SetTimer(w, 1, atoi(argv[1]) * 1000, 0);
        MSG m;
        while (GetMessageW(&m, 0, 0, 0) > 0) DispatchMessageW(&m);
    }
    fprintf(g_out, "delete: %d\n", Shell_NotifyIconW(NIM_DELETE, &n));
    fprintf(g_out, "delete again: %d\n", Shell_NotifyIconW(NIM_DELETE, &n));
    fclose(g_out);
    return 0;
}
