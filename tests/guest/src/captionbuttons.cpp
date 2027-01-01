// The mouse over the title bar: the buttons are where they are drawn, whichever part of the title bar the window itself says. Windows' theme says
// narrower ones than are drawn, so DefWindowProc's answer is wrong for a part of them. The expected lines are what Windows 11 does.
#define UNICODE
#include <windows.h>
#include <cstdio>

static int says, moved, pressed, command;
static HWND window;

static bool caption(LRESULT hit) { return hit == HTCAPTION || hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE; }

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_NCHITTEST: {
        const LRESULT r = DefWindowProcW(w, m, a, b);
        return caption(r) ? says : r;
    }
    case WM_NCMOUSEMOVE: moved = static_cast<int>(a); break;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        pressed = static_cast<int>(a);
        if (a == HTCAPTION) return 0;  // or it would be dragged
        m = WM_NCLBUTTONDOWN;
        break;
    case WM_SYSCOMMAND: command = a & 0xFFF0; return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

static void pump(DWORD ms) {
    const DWORD start = GetTickCount();
    do {
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        Sleep(1);
    } while (GetTickCount() - start < ms);
}

static DWORD WINAPI press(void*) {  // from another thread: a button is followed until the mouse comes up
    INPUT i{};
    i.type = INPUT_MOUSE;
    static const DWORD kDownUp[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP};
    for (DWORD f : kDownUp) {
        i.mi.dwFlags = f;
        SendInput(1, &i, sizeof i);
        Sleep(20);
    }
    return 0;
}

static const char* part(int hit) {
    return hit == HTCAPTION ? "title" : hit == HTMINBUTTON ? "minimize" : hit == HTMAXBUTTON ? "maximize" : hit == HTCLOSE ? "close" : "another";
}

// Where: how far from the right edge, at 96 dpi
template <int N> static void look(const char* name, DWORD style, DWORD ex, int say, const int (&where)[N]) {
    says = say;
    window = CreateWindowExW(ex | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"PntCaption", L"", style, 200, 150, 600, 300, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    pump(150);
    RECT r{};
    GetWindowRect(window, &r);
    const int dpi = static_cast<int>(GetDpiForWindow(window));
    printf("%s, says %s:", name, part(say));
    for (int from : where) {
        moved = pressed = command = 0;
        SetCursorPos(r.right - from * dpi / 96, r.top + 14 * dpi / 96);
        pump(30);
        HANDLE t = CreateThread(nullptr, 0, press, nullptr, 0, nullptr);
        pump(60);
        WaitForSingleObject(t, 1000);
        CloseHandle(t);
        pump(10);
        const char* does = command == SC_MINIMIZE ? "minimizes" : command == SC_MAXIMIZE ? "maximizes" : command == SC_CLOSE ? "closes" : command ? "another" : "-";
        if (moved == pressed) printf(" %d %s %s,", from, part(moved), does);
        else printf(" %d %s, pressed %s %s,", from, part(moved), part(pressed), does);
    }
    printf("\n");
    DestroyWindow(window);
    pump(20);
}

int main() {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"PntCaption", c.hCursor = LoadCursorW(nullptr, IDC_ARROW), c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&c);
    static const int kThree[] = {154, 138, 110, 96, 62, 48, 14}, kOne[] = {154, 96, 62, 24, 14};
    static const int kSays[] = {HTCAPTION, HTMINBUTTON, HTMAXBUTTON, HTCLOSE};
    for (int say : kSays) look("both boxes", WS_OVERLAPPEDWINDOW, 0, say, kThree);
    look("only minimize", WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 0, HTMINBUTTON, kThree);
    look("dialog", WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_DLGMODALFRAME, HTMINBUTTON, kOne);
    look("tool window", WS_CAPTION | WS_SYSMENU, WS_EX_TOOLWINDOW, HTMINBUTTON, kOne);
    look("no window menu", WS_CAPTION | WS_MINIMIZEBOX | WS_MAXIMIZEBOX, 0, HTMINBUTTON, kThree);
}
