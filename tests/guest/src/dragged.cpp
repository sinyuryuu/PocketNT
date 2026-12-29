// Programs that draw their own title bar have Windows move the window, and name no true place for it: Qt lets the mouse go and
// posts SC_MOVE | 2 with 0, LINE gives -1, others make up a press on the caption with 0. The window has to go as far as the pointer goes, and not
// as far as the pointer is from the corner of the screen. The same with a corner that sizes. When the button is up
// again before the command comes, nothing moves and nobody has the mouse.
#include <windows.h>
#include <cstdio>

static int g_way;
static bool g_asked;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_LBUTTONUP && g_way == 4 && !g_asked) {
        g_asked = true;
        PostMessageW(w, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, -1);
        return 0;
    }
    if (m != WM_LBUTTONDOWN || g_way == 4) return DefWindowProcW(w, m, wp, lp);
    ReleaseCapture();
    if (g_way == 0) PostMessageW(w, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
    if (g_way == 1) SendMessageW(w, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    if (g_way == 2) PostMessageW(w, WM_SYSCOMMAND, SC_SIZE | WMSZ_BOTTOMRIGHT, 0);
    if (g_way == 3) PostMessageW(w, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, -1);
    return 0;
}

static void mouse(DWORD flags) {
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags;
    SendInput(1, &i, sizeof i);
}

static void go(int x, int y) {
    SetCursorPos(x, y);
    mouse(MOUSEEVENTF_MOVE);
}

// The hand, which goes on while the window's thread is in the system's own loop.
static DWORD WINAPI hand(void* at) {
    const POINT p = *static_cast<POINT*>(at);
    for (int step = 1; step <= 4; ++step) {
        Sleep(100);
        go(p.x + 15 * step, p.y + 10 * step);
    }
    Sleep(100);
    if (g_way == 4) mouse(MOUSEEVENTF_LEFTDOWN);  // ends a move that should not have begun
    mouse(MOUSEEVENTF_LEFTUP);
    return 0;
}

static void pump(DWORD ms) {
    MSG m;
    for (const DWORD until = GetTickCount() + ms; static_cast<int>(until - GetTickCount()) > 0; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"dragged";
    RegisterClassW(&c);
    HWND w = CreateWindowW(L"dragged", L"dragged", WS_POPUP | WS_VISIBLE, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    pump(200);
    static const char* const kWays[] = {"command posted", "press made up", "size posted", "place of -1", "button up again"};
    for (g_way = 0; g_way < 5; ++g_way) {
        SetWindowPos(w, nullptr, 100, 100, 400, 300, SWP_NOZORDER);
        POINT p{250, 180};
        go(p.x, p.y);
        pump(100);
        mouse(MOUSEEVENTF_LEFTDOWN);
        if (g_way == 4) {
            mouse(MOUSEEVENTF_LEFTUP);
            pump(100);
        }
        HANDLE t = CreateThread(nullptr, 0, hand, &p, 0, nullptr);
        pump(800);
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
        RECT r;
        GetWindowRect(w, &r);
        printf("%s: moved by %ld,%ld, size %ldx%ld\n", kWays[g_way], r.left - 100, r.top - 100, r.right - r.left, r.bottom - r.top);
    }
}
