// SetCursorPos: WM_MOUSEMOVE is "posted to a window when the cursor moves" (its documentation), whoever moves it. Tooltips begin with that message.
// They then ask at a timer where that message found the mouse. A game puts the mouse back into the middle at each one, which must come to an end, and adds up how far the user went, of which nothing may be lost.
#include <windows.h>
#include <commctrl.h>
#include <cstdio>

static HWND g_one, g_two;
static int g_moves[2], g_left[2], g_far, g_x, g_y;
static bool g_game;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    const int k = w == g_two;
    if (m == WM_MOUSELEAVE) ++g_left[k];
    if (m == WM_TIMER || m == WM_CHAR) {
        const DWORD at = GetMessagePos();
        printf("%s finds the mouse at %d,%d\n", m == WM_TIMER ? "a timer" : "a letter", static_cast<short>(LOWORD(at)), static_cast<short>(HIWORD(at)));
        if (m == WM_TIMER) KillTimer(w, wp);
    }
    if (m == WM_MOUSEMOVE) {
        ++g_moves[k];
        g_x = static_cast<short>(LOWORD(lp)), g_y = static_cast<short>(HIWORD(lp));
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
        if (g_game) g_far += g_x - 100, SetCursorPos(300, 300);
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void pump(DWORD ms) {
    MSG m;
    for (const DWORD until = GetTickCount() + ms; static_cast<int>(until - GetTickCount()) > 0; Sleep(5))
        for (int n = 0; n < 100 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); ++n) TranslateMessage(&m), DispatchMessageW(&m);
}

static void look(const char* what) {
    g_moves[0] = g_moves[1] = g_left[0] = g_left[1] = 0, g_x = g_y = -1;
    pump(300);
    printf("%s: moves %d and %d, left %d and %d, last at %d,%d\n", what, g_moves[0], g_moves[1], g_left[0], g_left[1], g_x, g_y);
}

static void user(int x) {
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = MOUSEEVENTF_MOVE, i.mi.dx = x;
    SendInput(1, &i, sizeof i);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"setcursor";
    RegisterClassW(&c);
    g_one = CreateWindowW(L"setcursor", L"", WS_POPUP | WS_VISIBLE, 200, 200, 200, 200, nullptr, nullptr, nullptr, nullptr);
    g_two = CreateWindowW(L"setcursor", L"", WS_POPUP | WS_VISIBLE, 500, 200, 200, 200, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(g_one);
    SetCursorPos(10, 10);
    pump(300);
    SetCursorPos(240, 230);
    look("onto the first");
    SetCursorPos(240, 230);
    look("to the same place");
    SetCursorPos(250, 230), SetCursorPos(260, 230), SetCursorPos(270, 230);
    look("three times");
    SetCursorPos(550, 260);
    look("onto the second");
    SetCapture(g_two);
    SetCursorPos(300, 300);
    look("away while it has the mouse");
    ReleaseCapture();
    pump(300);
    g_game = true;
    for (int i = 0; i < 5; ++i) user(7), pump(30);
    printf("a game heard %d\n", g_far);
    look("then the mouse rests");
    g_game = false;
    SetCursorPos(10, 10);
    look("off both");

    LoadLibraryW(L"comctl32.dll");
    HWND tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, g_one, nullptr, nullptr, nullptr);
    TOOLINFOW t{};
    t.cbSize = TTTOOLINFOW_V1_SIZE, t.hwnd = g_one, t.uFlags = TTF_IDISHWND | TTF_SUBCLASS, t.uId = reinterpret_cast<UINT_PTR>(g_one);
    wchar_t text[] = L"What it does";
    t.lpszText = text;
    printf("a tooltip: %d\n", static_cast<int>(SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&t))));
    SetForegroundWindow(g_one);
    SetTimer(g_one, 1, 50, nullptr);
    SetCursorPos(240, 230);
    pump(1500);
    RECT r;
    GetWindowRect(tip, &r);
    printf("the mouse rests: %s\n", IsWindowVisible(tip) && r.right > r.left && r.right - r.left < 400 ? "it is there" : "nothing comes");
    INPUT k[2]{};
    k[0].type = k[1].type = INPUT_KEYBOARD;
    k[0].ki.wVk = k[1].ki.wVk = 'A', k[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, k, sizeof k[0]);
    pump(200);
}
