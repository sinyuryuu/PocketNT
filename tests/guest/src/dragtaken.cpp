// A window is dragged by its caption, and the program itself takes the message that the button is up again out of its queue while it
// is asked about the move: Chrome and Edge look for messages from their timers. The drag has to end all the same.
#include <windows.h>

#include <cstdio>

static int g_ticks, g_entered, g_left, g_taken;
static bool g_late;

static void CALLBACK tick(HWND w, UINT, UINT_PTR, DWORD) {
    ++g_ticks;
    if (g_ticks <= 3) mouse_event(MOUSEEVENTF_MOVE, 20, 10, 0, 0);
    if (g_ticks == 4) {
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        MSG m;
        for (int i = 0; i < 100 && !g_taken; ++i) {
            if (PeekMessageW(&m, nullptr, WM_LBUTTONUP, WM_LBUTTONUP, PM_REMOVE) || PeekMessageW(&m, nullptr, WM_NCLBUTTONUP, WM_NCLBUTTONUP, PM_REMOVE)) ++g_taken, DispatchMessageW(&m);
            else Sleep(5);
        }
    }
    if (g_ticks == 6) mouse_event(MOUSEEVENTF_MOVE, 20, 10, 0, 0);
    if (g_ticks == 40) g_late = true, ReleaseCapture();
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_ENTERSIZEMOVE) ++g_entered;
    if (m == WM_EXITSIZEMOVE) ++g_left;
    return DefWindowProcW(w, m, a, b);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"dragtaken", c.hCursor = LoadCursorW(nullptr, reinterpret_cast<const wchar_t*>(32512));
    RegisterClassW(&c);
    HWND w = CreateWindowExW(WS_EX_TOPMOST, L"dragtaken", L"dragtaken", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    SetCursorPos(250, 115);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    SetTimer(w, 1, 50, tick);
    const DWORD until = GetTickCount() + 6000;
    MSG m;
    while (!g_left && GetTickCount() < until) {
        if (!PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) Sleep(5);
        else DispatchMessageW(&m);
    }
    KillTimer(w, 1);
    printf("the move began %d, ended %d\n", g_entered, g_left);
    printf("the button's message was taken %d times\n", g_taken);
    printf("the move went on without the button: %s\n", g_late ? "yes" : "no");
    RECT r;
    GetWindowRect(w, &r);
    printf("moved: %s\n", r.left != 100 ? "yes" : "no");
    DestroyWindow(w);
}
