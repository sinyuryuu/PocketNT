// A minimized window keeps its size and, out of sight, its place, whatever SetWindowPos says; the place that it goes back to stays, too.
#include <windows.h>

#include <cstdio>

static RECT g_small, g_normal;

static void say(HWND h, const char *what) {
    RECT r;
    GetWindowRect(h, &r);
    WINDOWPLACEMENT p{sizeof p};
    GetWindowPlacement(h, &p);
    printf("  %s: %s, %s, goes back to %s\n", what, IsIconic(h) ? "minimized" : "not minimized",
           EqualRect(&r, &g_small) ? "where it was" : EqualRect(&r, &g_normal) ? "in its old place" : "somewhere else",
           EqualRect(&p.rcNormalPosition, &g_normal) ? "its old place" : "another");
}

static void look(HINSTANCE self, const char *what) {
    printf("%s\n", what);
    HWND h = CreateWindowExW(0, L"minimized", L"small", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 30, 40, 400, 300, nullptr, nullptr, self, nullptr);
    GetWindowRect(h, &g_normal);
    ShowWindow(h, SW_MINIMIZE);
    GetWindowRect(h, &g_small);
    say(h, "minimized");
    const UINT stay = SWP_NOZORDER | SWP_NOACTIVATE;
    SetWindowPos(h, nullptr, 0, 0, 350, 250, stay | SWP_NOMOVE);
    say(h, "another size");
    if (g_small.left == -32000) {
        SetWindowPos(h, nullptr, 50, 60, 0, 0, stay | SWP_NOSIZE);
        say(h, "another place");
        SetWindowPos(h, nullptr, 50, 60, 350, 250, stay | SWP_FRAMECHANGED);
        say(h, "both");
        MoveWindow(h, 50, 60, 350, 250, TRUE);
        say(h, "MoveWindow");
    }
    ShowWindow(h, SW_RESTORE);
    say(h, "restored");
    SetWindowPos(h, nullptr, 50, 60, 350, 250, stay);
    say(h, "placed anew");
    DestroyWindow(h);
}

int wmain() {
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"minimized";
    RegisterClassW(&c);
    look(c.hInstance, "without a taskbar");
    // With one, minimized windows are out of sight.
    c.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&c);
    HWND bar = CreateWindowExW(WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, c.hInstance, nullptr);
    look(c.hInstance, "with a taskbar");
    DestroyWindow(bar);
    return 0;
}
