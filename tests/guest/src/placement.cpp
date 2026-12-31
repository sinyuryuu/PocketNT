// The place of a window as GetWindowPlacement and GetWindowRect tell it, also while it is told of its new size: programs
// that find them different (VLC) take the window for one snapped to an edge and leave its size alone.
#include <windows.h>
#include <stdio.h>
#pragma comment(lib, "user32")

static int g_same, g_other, g_sizes;
static bool g_tell, g_least;

static void look(HWND w, bool print) {
    WINDOWPLACEMENT p = {sizeof p};
    RECT r;
    MONITORINFO m = {sizeof m};
    GetWindowPlacement(w, &p);
    GetWindowRect(w, &r);
    GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &m);
    OffsetRect(&r, m.rcMonitor.left - m.rcWork.left, m.rcMonitor.top - m.rcWork.top);
    bool same = EqualRect(&p.rcNormalPosition, &r);
    ++(same ? g_same : g_other);
    RECT& n = p.rcNormalPosition;
    if (print || !same) printf("  show %u, normal %ld,%ld %ldx%ld, now %ld,%ld %ldx%ld\n", p.showCmd, n.left, n.top, n.right - n.left, n.bottom - n.top, r.left, r.top, r.right - r.left, r.bottom - r.top);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (g_tell && m == WM_SIZE && a == SIZE_RESTORED) ++g_sizes, look(w, false);
    if (g_least && m == WM_GETMINMAXINFO) {
        reinterpret_cast<MINMAXINFO*>(b)->ptMinTrackSize = {240, 180};
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT before, work;  // as with a taskbar on the left and one on top
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &before, 0);
    work = {before.left + 40, before.top + 30, before.right, before.bottom};
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, 0);
    WNDCLASSW c = {0, proc, 0, 0, GetModuleHandleW(0), 0, 0, 0, 0, L"placement"};
    RegisterClassW(&c);
    HWND w = CreateWindowExW(0, L"placement", L"placement", WS_OVERLAPPEDWINDOW, 100, 50, 400, 300, 0, 0, c.hInstance, 0);
    printf("made\n");
    look(w, true);
    g_tell = true;
    ShowWindow(w, SW_SHOWNORMAL);
    printf("shown\n");
    look(w, true);
    MoveWindow(w, 120, 60, 300, 200, TRUE);
    printf("moved\n");
    look(w, true);
    SetWindowPos(w, 0, 0, 0, 500, 260, SWP_NOMOVE | SWP_NOZORDER);
    printf("sized\n");
    look(w, true);
    ShowWindow(w, SW_MAXIMIZE);
    ShowWindow(w, SW_RESTORE);
    printf("maximized and back\n");
    look(w, true);
    WINDOWPLACEMENT p = {sizeof p};
    RECT was, is;
    GetWindowRect(w, &was);
    GetWindowPlacement(w, &p);
    SetWindowPlacement(w, &p);
    GetWindowRect(w, &is);
    printf("put back where it was: %s\n", EqualRect(&was, &is) ? "yes" : "no");
    g_tell = false;  // Task Manager puts its window at 0 x 0, and counts on Windows to make it as large as it has to be
    g_least = true;
    SetWindowPos(w, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOZORDER);
    GetWindowRect(w, &is);
    printf("the least size: %ldx%ld\n", is.right - is.left, is.bottom - is.top);
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &before, 0);
    const int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    for (int i = 0; i < 3; ++i) {  // a dialog that does not fit where a program puts it, one above the screen, and one that is hidden like that
        const int x = i == 2 ? -20000 : cx - 100, y = i == 2 ? -20000 : i ? -50 : cy - 60;
        HWND d = CreateWindowExW(0, L"placement", L"dialog", WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, 300, 200, 0, 0, c.hInstance, 0);
        ShowWindow(d, SW_SHOW);
        GetWindowRect(d, &is);
        printf("a dialog: %s, %ldx%ld\n", is.left == cx - 300 && is.top == (i ? 0 : cy - 200) ? "moved into sight" : is.left == x && is.top == y ? "as placed" : "elsewhere",
               is.right - is.left, is.bottom - is.top);
        DestroyWindow(d);
    }
    HWND a = CreateWindowExW(0, L"placement", L"a", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, 0, 0, c.hInstance, 0), b = CreateWindowExW(0, L"placement", L"b", WS_OVERLAPPEDWINDOW, 9, 9, 200, 200, 0, 0, c.hInstance, 0);
    ShowWindow(a, SW_SHOW);
    ShowWindow(b, SW_SHOW);
    printf("shown: %s", GetActiveWindow() == b ? "active" : "not active");
    ShowWindow(a, SW_SHOW);
    printf(", shown again: %s\n", GetActiveWindow() == a ? "active" : "not active");
    DestroyWindow(b);
    DestroyWindow(a);
    HWND made[3];  // a window, a pop-up (a tooltip is made like that) and another window, all without a place and a size
    RECT at[3];
    for (int i = 0; i < 3; ++i) {
        made[i] = CreateWindowExW(0, L"placement", L"", i == 1 ? WS_POPUP : WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, 0, 0, c.hInstance, 0);
        GetWindowRect(made[i], &at[i]);
    }
    printf("a pop-up made without a place and a size: %ld,%ld %ldx%ld\n", at[1].left, at[1].top, at[1].right - at[1].left, at[1].bottom - at[1].top);
    printf("windows made without a place and a size: %s\n", at[0].right - at[0].left > 400 && at[2].left != at[0].left && at[2].right - at[2].left == at[0].right - at[0].left ? "large, at different places" : "otherwise");
    for (HWND k : made) DestroyWindow(k);
    WNDCLASSW t = {0, DefWindowProcW, 0, 0, GetModuleHandleW(0), 0, 0, 0, 0, L"Shell_TrayWnd"};
    RegisterClassW(&t);
    HWND bar = CreateWindowExW(WS_EX_TOOLWINDOW, L"Shell_TrayWnd", L"", WS_POPUP, 0, 0, 10, 10, 0, 0, c.hInstance, 0);
    ShowWindow(w, SW_MINIMIZE);
    GetWindowRect(w, &is);
    printf("minimized with a taskbar: %ld,%ld\n", is.left, is.top);
    ShowWindow(w, SW_RESTORE);
    GetWindowRect(w, &is);
    printf("back in sight: %s\n", is.left >= 0 && is.top >= 0 ? "yes" : "no");
    DestroyWindow(bar);
    printf("the same %d times, different %d times, sizes heard: %s\n", g_same, g_other, g_sizes >= 3 ? "yes" : "no");
    return g_other;
}
