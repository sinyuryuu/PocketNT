// A window that has the mouse (SetCapture) is told when it loses it, by WM_CAPTURECHANGED: when it lets go, when another window takes the
// mouse, and also when Windows does, because the window is disabled, or to follow the mouse itself. A window that is not told believes that
// it still has the mouse. Edge gave the mouse to none of the pages in such a window any more.
#include <windows.h>
#include <windowsx.h>
#include <cstdio>

static int g_way;
static bool g_asked, g_believes;
static HWND g_window, g_other;

static const char* const kWays[] = {"let go",      "another window", "disabled", "WM_CANCELMODE",      "moved",
                                    "scroll bar",  "close button",   "menu",     "waited for a drag"};
enum { LetGo, Another, Disabled, Cancelled, Moved, ScrollBar, Button, Popup, Drag, Ways };

static void take() {
    SetCapture(g_window);
    g_believes = true;
}

static LPARAM on_screen(int x, int y) {
    POINT p{x, y};
    ClientToScreen(g_window, &p);
    return MAKELPARAM(p.x, p.y);
}

// What Windows does while the button is down: it follows the mouse until that comes up, or a key ends it.
static void follow(HWND w, LPARAM at) {
    RECT r;
    GetClientRect(w, &r);
    if (g_way == Moved) SendMessageW(w, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, on_screen(GET_X_LPARAM(at), GET_Y_LPARAM(at)));
    if (g_way == ScrollBar) SendMessageW(w, WM_NCLBUTTONDOWN, HTVSCROLL, on_screen(r.right + 5, r.bottom / 2));
    if (g_way == Button) SendMessageW(w, WM_NCLBUTTONDOWN, HTCLOSE, on_screen(r.right, -10));
    if (g_way == Popup) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"one");
        POINT p{r.right / 2, r.bottom / 2};
        ClientToScreen(w, &p);
        TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, w, nullptr);
        DestroyMenu(m);
    }
    if (g_way == Drag) {
        POINT p{GET_X_LPARAM(at), GET_Y_LPARAM(at)};
        ClientToScreen(w, &p);
        DragDetect(w, p);
    }
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CAPTURECHANGED && w == g_window) g_believes = false;
    if (m == WM_CLOSE) return 0;
    if (m != WM_LBUTTONDOWN || w != g_window || g_asked || g_way < Moved) return DefWindowProcW(w, m, wp, lp);
    g_asked = true;
    take();
    follow(w, lp);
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
static DWORD WINAPI hand(void*) {
    Sleep(150);
    go(180, 200);
    Sleep(50);
    go(190, 210);
    Sleep(50);
    mouse(MOUSEEVENTF_LEFTUP);
    if (g_way != Popup) return 0;
    Sleep(50);
    keybd_event(VK_ESCAPE, 1, 0, 0);
    keybd_event(VK_ESCAPE, 1, KEYEVENTF_KEYUP, 0);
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
    c.lpfnWndProc = proc, c.lpszClassName = L"captured";
    RegisterClassW(&c);
    g_window = CreateWindowW(L"captured", L"captured", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VSCROLL | WS_VISIBLE, 100, 100, 400, 300,
                             nullptr, nullptr, nullptr, nullptr);
    g_other = CreateWindowW(L"captured", L"other", WS_POPUP, 600, 100, 50, 50, nullptr, nullptr, nullptr, nullptr);
    SCROLLINFO s{sizeof s, SIF_RANGE | SIF_PAGE, 0, 100, 10, 0, 0};
    SetScrollInfo(g_window, SB_VERT, &s, FALSE);
    SetForegroundWindow(g_window);
    pump(200);
    for (g_way = 0; g_way < Ways; ++g_way) {
        g_asked = false;
        if (g_way < Moved) {
            take();
            if (g_way == LetGo) ReleaseCapture();
            if (g_way == Another) SetCapture(g_other);
            if (g_way == Disabled) EnableWindow(g_window, FALSE);
            if (g_way == Cancelled) SendMessageW(g_window, WM_CANCELMODE, 0, 0);
        } else {
            SetWindowPos(g_window, nullptr, 100, 100, 0, 0, SWP_NOZORDER | SWP_NOSIZE);
            go(150, 180);
            pump(50);
            HANDLE t = CreateThread(nullptr, 0, hand, nullptr, 0, nullptr);
            mouse(MOUSEEVENTF_LEFTDOWN);
            pump(400);
            WaitForSingleObject(t, INFINITE);
            CloseHandle(t);
            pump(50);
            if (!g_asked) printf("%s: the press did not come\n", kWays[g_way]);
        }
        const bool has = GetCapture() == g_window;
        printf("%s: %s\n", kWays[g_way], g_believes == has ? "knows who has the mouse" : has ? "has it and does not know" : "believes to have it");
        ReleaseCapture();
        EnableWindow(g_window, TRUE);
        g_believes = false;
    }
}
