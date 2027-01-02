// An app can opt into pointer messages and begin a caption drag from its client
// area. The move loop still needs the mouse release; the app does not own it.
#include <windows.h>
#include <cstdio>
#include <initializer_list>

static bool drag, entered, left, escaped, pointer_up, pointer_down;
static bool info_ok;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_POINTERDOWN) {
        pointer_down = true;
        POINTER_INFO p{};
        info_ok = GetPointerInfo(GET_POINTERID_WPARAM(wp), &p) &&
                  p.pointerType == PT_MOUSE && p.hwndTarget == w;
        if (drag) SendMessageW(w, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, lp);
        return 0;
    }
    if (m == WM_POINTERUP) {
        pointer_up = true;
        if (entered && !left) PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        return 0;
    }
    if (m == WM_ENTERSIZEMOVE) entered = true;
    if (m == WM_EXITSIZEMOVE) left = true;
    if (m == WM_TIMER && wp == 1 && entered && !left) {
        escaped = true;
        PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void pump() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static bool click(HWND w, bool filtered = false) {
    POINT at{40, 40};
    if (!ClientToScreen(w, &at) || !SetCursorPos(at.x, at.y)) return false;
    pump();
    if (WindowFromPoint(at) != w) return false;
    INPUT buttons[2]{};
    buttons[0].type = buttons[1].type = INPUT_MOUSE;
    buttons[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    buttons[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (SendInput(2, buttons, sizeof(INPUT)) != 2) return false;
    DWORD start = GetTickCount();
    if (filtered) {
        MSG peek{}, take{};
        for (UINT id : {UINT(WM_POINTERDOWN), UINT(WM_POINTERUP)}) {
            while (!PeekMessageW(&peek, w, id, id, PM_NOREMOVE)) {
                if (GetTickCount() - start >= 1500) return false;
                Sleep(1);
            }
            // Who asks for those of the mouse gets this one, too, and not the original one.
            const UINT older = id == WM_POINTERDOWN ? WM_LBUTTONDOWN : WM_LBUTTONUP;
            if (!PeekMessageW(&take, w, older, older, PM_NOREMOVE) || take.message != id) return false;
            if (!PeekMessageW(&take, w, id, id, PM_REMOVE) || take.message != peek.message ||
                take.wParam != peek.wParam || take.lParam != peek.lParam || take.hwnd != w) return false;
            DispatchMessageW(&take);
        }
    } else {
        do { pump(); Sleep(1); } while (!(drag ? left : pointer_up) && GetTickCount() - start < 1500);
    }
    return true;
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"PointerMove";
    if (!RegisterClassW(&c)) return 1;
    HWND w = CreateWindowW(c.lpszClassName, L"Pointer move", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           40, 40, 270, 160, nullptr, nullptr, c.hInstance, nullptr);
    if (!w) return 2;
    SetForegroundWindow(w);
    // This is the per-thread entry used by XAML; do not opt in other threads.
    using Enable = BOOL (WINAPI *)();
    auto enable = reinterpret_cast<Enable>(GetProcAddress(GetModuleHandleW(L"win32u.dll"),
                                                         "NtUserEnableMouseInPointerForThread"));
    if (!enable || !enable()) return 3;
    bool app = click(w) && pointer_down && pointer_up && info_ok;
    pointer_down = pointer_up = info_ok = false;
    bool filtered = click(w, true) && pointer_down && pointer_up && info_ok;
    drag = true;
    pointer_down = pointer_up = info_ok = false;
    if (!SetTimer(w, 1, 1200, nullptr)) return 4;
    bool tracked = click(w) && entered && left && !escaped && !pointer_up && pointer_down && info_ok;
    KillTimer(w, 1);
    GUITHREADINFO state{sizeof(state)};
    bool released = GetGUIThreadInfo(GetCurrentThreadId(), &state) && !state.hwndCapture && !state.hwndMoveSize;
    printf("application pointer click: %d\n", app);
    printf("filtered pointer click: %d\n", filtered);
    printf("move loop consumed release: %d\n", tracked);
    printf("capture and move cleared: %d\n", released);
    DestroyWindow(w);
    return app && filtered && tracked && released ? 0 : 5;
}
