// An open popup menu: a large picture beside an item has room, and timers with a procedure of their own go on, as they do in the
// program's own message loop. The same timers while a window is moved.
#include <windows.h>

#include <cstdio>

static HMENU g_menu;
static HWND g_window;
static int g_wide, g_high;       // the popup, and its first item
static int g_window_ticks, g_thread_ticks, g_messages;
static bool g_moving, g_wrong;

static void look_and_close() {
    HWND popup = WindowFromPoint({110, 110});  // the owner is only 50 wide
    RECT all{}, first{};
    GetWindowRect(popup, &all);
    GetMenuItemRect(popup, g_menu, 0, &first);
    g_wide = all.right - all.left, g_high = first.bottom - first.top;
    EndMenu();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == 1) {
        if (g_moving) PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);  // ends it
        else look_and_close();
    }
    if (m == WM_TIMER && w == 2) ++g_messages;
    return DefWindowProcW(h, m, w, l);
}

static bool now(DWORD time) { return GetTickCount() - time + 1000 < 2000; }

static void CALLBACK window_timer(HWND h, UINT m, UINT_PTR id, DWORD time) {
    if (h != g_window || m != WM_TIMER || id != 2 || !now(time)) g_wrong = true;
    ++g_window_ticks;
}

static UINT_PTR g_thread_timer;

static void CALLBACK thread_timer(HWND h, UINT m, UINT_PTR id, DWORD time) {
    if (h || m != WM_TIMER || id != g_thread_timer || !now(time)) g_wrong = true;
    ++g_thread_ticks;
}

static void show(HBITMAP picture) {
    g_menu = CreatePopupMenu();
    AppendMenuW(g_menu, 0, 1, L"One");
    AppendMenuW(g_menu, 0, 2, L"Two");
    if (picture) {
        MENUITEMINFOW item{};
        item.cbSize = sizeof item, item.fMask = MIIM_BITMAP, item.hbmpItem = picture;
        SetMenuItemInfoW(g_menu, 0, TRUE, &item);
    }
    SetTimer(g_window, 1, 400, nullptr);
    TrackPopupMenu(g_menu, TPM_RETURNCMD, 100, 100, 0, g_window, nullptr);
    KillTimer(g_window, 1);
    DestroyMenu(g_menu);
}

static void tell(const char *when) {
    printf("%s: timer of the window %s, of the thread %s, what they are given is %s, as messages %d\n", when, g_window_ticks > 2 ? "runs" : "stands still",
           g_thread_ticks > 2 ? "runs" : "stands still", g_wrong ? "wrong" : "right", g_messages);
    g_window_ticks = g_thread_ticks = g_messages = 0;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc, cls.lpszClassName = L"openmenu";
    RegisterClassW(&cls);
    g_window = CreateWindowExW(0, L"openmenu", L"", WS_POPUP | WS_CAPTION | WS_VISIBLE, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(g_window);

    show(nullptr);
    const int wide = g_wide, high = g_high;
    show(CreateBitmap(40, 40, 1, 32, nullptr));
    printf("a picture of 40: %s, %s\n", g_high >= 40 && g_high > high ? "high enough" : "too low", g_wide > wide ? "wide enough" : "too narrow");
    show(CreateBitmap(8, 8, 1, 32, nullptr));
    printf("a picture of 8: %s\n", g_high == high && g_wide == wide ? "nothing moves" : "the menu is another");

    SetTimer(g_window, 2, 50, window_timer);
    g_thread_timer = SetTimer(nullptr, 0, 50, thread_timer);
    show(nullptr);
    tell("menu");
    g_moving = true;
    SetTimer(g_window, 1, 400, nullptr);
    SendMessageW(g_window, WM_SYSCOMMAND, SC_MOVE, 0);
    tell("move");
}
