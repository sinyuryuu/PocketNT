// Where the pointer was when a message came to be (MSG.pt, GetMessagePos), also for those that are made only when the program asks:
// of timers, for painting, for the end. A tip that comes up after a while finds its place that way.
#include <windows.h>

#include <cstdio>

static void next(const char* what, UINT which) {
    MSG m{};
    for (const DWORD end = GetTickCount() + 3000; static_cast<int>(end - GetTickCount()) > 0; Sleep(5)) {
        if (!PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) continue;
        if (m.message == which) break;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    const DWORD at = GetMessagePos();
    printf("%s: %d, at %ld %ld, GetMessagePos %d %d\n", what, m.message == which, m.pt.x, m.pt.y, static_cast<short>(LOWORD(at)), static_cast<short>(HIWORD(at)));
}

int main() {
    HWND w = CreateWindowExW(WS_EX_TOPMOST, L"Static", L"", WS_POPUP | WS_VISIBLE, 200, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    SetFocus(w);
    SetCursorPos(310, 220);
    PostMessageW(w, WM_APP, 0, 0);
    next("posted", WM_APP);
    SetTimer(w, 1, 20, nullptr);
    next("of a timer", WM_TIMER);
    KillTimer(w, 1);
    InvalidateRect(w, nullptr, TRUE);
    next("for painting", WM_PAINT);
    ValidateRect(w, nullptr);
    keybd_event('A', 0, 0, 0);
    keybd_event('A', 0, KEYEVENTF_KEYUP, 0);
    next("a letter", WM_CHAR);
    PostQuitMessage(0);
    next("the end", WM_QUIT);
    DestroyWindow(w);
}
