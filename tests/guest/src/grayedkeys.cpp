// A shortcut (TranslateAccelerator) is another way to choose the menu item with its identifier. The window hears of the menu first, as if it
// was opened, because many programs gray their items only then, and an item that is grayed or disabled gets no command. The keys are made
// here, without Shift, Ctrl or Alt: nobody has to be at the keyboard.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

static HWND g_window;
static HMENU g_bar, g_file, g_more;  // g_more opens from g_file, which opens from g_bar
static HMENU g_system;  // the window menu, once the program asked for its own
static char g_heard[600];
static UINT g_when;       // the message in which the program does g_then
static void (*g_then)();

static void hear(const char* format, ...) {
    va_list list;
    va_start(list, format);
    const size_t n = strlen(g_heard);
    vsnprintf(g_heard + n, sizeof g_heard - n, format, list);
    va_end(list);
}

static HMENU system_menu() {
    return g_system ? g_system : g_system = GetSystemMenu(g_window, FALSE);
}

static const char* name(WPARAM menu) {
    const HMENU h = reinterpret_cast<HMENU>(menu);
    if (h == g_bar || h == g_file || h == g_more) return h == g_bar ? "bar" : h == g_file ? "file" : "more";
    return !g_system ? "not its own" : h == g_system ? "system" : "other";
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_INITMENU:  // for the window menu, Windows names another one here than the program gets
        hear(" INITMENU(%s, %d)", reinterpret_cast<HMENU>(wp) == g_bar ? "bar" : "not the bar", static_cast<int>(lp));
        break;
    case WM_INITMENUPOPUP: hear(" INITMENUPOPUP(%s, %d, %d)", name(wp), LOWORD(lp), HIWORD(lp)); break;
    case WM_UNINITMENUPOPUP: hear(" UNINITMENUPOPUP(%s)", name(wp)); break;
    case WM_ENTERMENULOOP: hear(" ENTERMENULOOP"); break;
    case WM_EXITMENULOOP: hear(" EXITMENULOOP"); break;
    case WM_MENUSELECT: hear(" MENUSELECT"); break;
    case WM_MENUCOMMAND: hear(" MENUCOMMAND"); break;
    case WM_COMMAND: hear(" COMMAND(%u, %u, %d)", LOWORD(wp), HIWORD(wp), static_cast<int>(lp)); break;
    case WM_SYSCOMMAND: hear(" SYSCOMMAND(%x, %u, %d)", LOWORD(wp), HIWORD(wp), static_cast<int>(lp)); break;
    }
    if (g_then && m == g_when) {
        void (*then)() = g_then;
        g_then = nullptr;
        then();
    }
    return m == WM_COMMAND || m == WM_SYSCOMMAND ? 0 : DefWindowProcW(w, m, wp, lp);
}

static void open(DWORD style = WS_OVERLAPPEDWINDOW) {
    g_system = nullptr;
    g_bar = CreateMenu(), g_file = CreatePopupMenu(), g_more = CreatePopupMenu();
    AppendMenuW(g_more, MF_STRING, 120, L"deep");
    AppendMenuW(g_file, MF_STRING, 100, L"save");
    AppendMenuW(g_file, MF_POPUP, reinterpret_cast<UINT_PTR>(g_more), L"more");
    AppendMenuW(g_bar, MF_STRING, 110, L"run");
    AppendMenuW(g_bar, MF_POPUP, reinterpret_cast<UINT_PTR>(g_file), L"file");
    g_window = CreateWindowExW(0, L"grayedkeys", L"", style, 40, 40, 400, 300, nullptr, g_bar, nullptr, nullptr);
    ShowWindow(g_window, SW_SHOWNOACTIVATE);
}

// Presses the key of a command, says what the window heard of it, and closes the window.
static void press(const char* what, WORD command, HWND w = nullptr, bool only_command = false) {
    ACCEL a{FVIRTKEY, VK_F5, command};
    HACCEL table = CreateAcceleratorTableW(&a, 1);
    MSG m{};
    m.hwnd = w ? w : g_window;
    m.message = WM_KEYDOWN;
    m.wParam = VK_F5;
    m.lParam = 1;
    g_heard[0] = 0;
    const bool r = TranslateAcceleratorW(m.hwnd, table, &m) != 0;
    if (only_command) printf("%s: %d, %s\n", what, r, strstr(g_heard, " SYSCOMMAND(f060,") ? "sent" : "not sent");
    else printf("%s: %d%s\n", what, r, g_heard[0] ? g_heard : " nothing");
    fflush(stdout);
    g_then = nullptr;
    DestroyAcceleratorTable(table);
    if (GetCapture()) ReleaseCapture();
    if (IsWindow(g_window)) DestroyWindow(g_window);
}

static void state(HMENU menu, UINT item, UINT flags) { EnableMenuItem(menu, item, MF_BYCOMMAND | flags); }
static void during(UINT message, void (*then)()) { g_when = message, g_then = then; }

int main() {
    WNDCLASSW k{};
    k.lpfnWndProc = proc;
    k.lpszClassName = L"grayedkeys";
    RegisterClassW(&k);

    open(), press("enabled", 100);
    open(), state(g_file, 100, MF_GRAYED), press("grayed", 100);
    open(), state(g_file, 100, MF_DISABLED), press("disabled", 100);
    open(), press("in no menu", 300);
    open(), press("on the bar", 110);
    open(), state(g_bar, 110, MF_GRAYED), press("on the bar, grayed", 110);
    open(), press("deeper", 120);
    open(), state(g_more, 120, MF_GRAYED), press("deeper, grayed", 120);
    open(), EnableMenuItem(g_bar, 1, MF_BYPOSITION | MF_GRAYED), press("its menu grayed", 100);

    // What the program does when it hears of the menu counts.
    open(), during(WM_INITMENU, [] { state(g_file, 100, MF_GRAYED); }), press("grayed in INITMENU", 100);
    open(), during(WM_INITMENUPOPUP, [] { state(g_file, 100, MF_GRAYED); }), press("grayed in INITMENUPOPUP", 100);
    open(), state(g_file, 100, MF_GRAYED), during(WM_INITMENUPOPUP, [] { state(g_file, 100, MF_ENABLED); });
    press("enabled in INITMENUPOPUP", 100);
    open(), during(WM_INITMENUPOPUP, [] { DeleteMenu(g_file, 100, MF_BYCOMMAND); }), press("removed in INITMENUPOPUP", 100);
    open(), during(WM_INITMENU, [] { SetMenu(g_window, nullptr), DestroyMenu(g_bar); }), press("menu destroyed in INITMENU", 100);
    open(), during(WM_INITMENU, [] { DestroyWindow(g_window); }), press("window destroyed in INITMENU", 100);
    open(), during(WM_INITMENUPOPUP, [] { DestroyWindow(g_window); }), press("window destroyed in INITMENUPOPUP", 100);

    // The window menu.
    open(), press("close, never asked for the menu", SC_CLOSE);
    open(), system_menu(), press("close", SC_CLOSE);
    open(), state(system_menu(), SC_CLOSE, MF_GRAYED), press("close, grayed", SC_CLOSE);
    open(), AppendMenuW(system_menu(), MF_STRING, 0x200, L"own"), press("own item in the window menu", 0x200);
    open(), AppendMenuW(system_menu(), MF_STRING, 100, L"own"), press("in both menus", 100);
    // Another shortcut does not touch what the program grayed there.
    open(), state(system_menu(), SC_SIZE, MF_GRAYED);
    during(WM_COMMAND, [] { hear(" size is %s", GetMenuState(g_system, SC_SIZE, MF_BYCOMMAND) & (MF_GRAYED | MF_DISABLED) ? "grayed" : "enabled"); });
    press("another key after graying", 300);
    open(WS_OVERLAPPED | WS_CAPTION), press("close, without a window menu", SC_CLOSE);

    open(), EnableWindow(g_window, FALSE), press("window disabled", 100);
    open(), EnableWindow(g_window, FALSE), press("window disabled, in no menu", 300);

    open(), SetCapture(g_window), press("mouse captured", 100);
    open(), SetCapture(g_window), state(g_file, 100, MF_GRAYED), press("mouse captured, grayed", 100);
    open(), SetCapture(g_window), press("mouse captured, in no menu", 300);

    open(), ShowWindow(g_window, SW_SHOWMINNOACTIVE), press("minimized", 100);
    open(), ShowWindow(g_window, SW_SHOWMINNOACTIVE), press("minimized, in no menu", 300);
    open(), system_menu(), ShowWindow(g_window, SW_SHOWMINNOACTIVE), press("minimized, restore", SC_RESTORE);

    // The menu of a child window is a number, here one that looks like the handle of a menu in which the item is grayed.
    open(), state(g_file, 100, MF_GRAYED);
    const HMENU id = reinterpret_cast<HMENU>(static_cast<UINT_PTR>(LOWORD(reinterpret_cast<UINT_PTR>(g_bar))));
    press("child window", 100, CreateWindowExW(0, L"grayedkeys", L"", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, g_window, id, nullptr, nullptr));

    // No room for another menu: the one handle that is given back is for the table of shortcuts. What is told of the menu depends on
    // whether the system made it before, so only the command counts.
    static HMENU menus[20000];
    int n = 0;
    open();
    while (n < 20000 && (menus[n] = CreateMenu())) ++n;
    if (n) DestroyMenu(menus[--n]);
    press("close, with all handles in use", SC_CLOSE, nullptr, true);
    while (n) DestroyMenu(menus[--n]);
    return 0;
}
