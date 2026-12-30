// Popup menus of a program that asks uxtheme for dark ones, as Notepad++ and many others do (SetPreferredAppMode, an export without a name).
#include <windows.h>

#include <cstdio>

static HMENU g_menu;
static const char *g_what;

// Runs while the menu is open.
static void look() {
    HWND popup = WindowFromPoint({110, 110});  // the owner is only 50 wide
    RECT r, first;
    GetWindowRect(popup, &r);
    GetMenuItemRect(popup, g_menu, 0, &first);
    HDC dc = GetWindowDC(popup);
    const COLORREF ground = GetPixel(dc, r.right - r.left - 5, first.top - r.top + 3);
    bool light = false, dark = false;
    for (int y = first.top - r.top; y < first.bottom - r.top; ++y)
        for (int x = 5; x < r.right - r.left - 5; ++x) {
            const int green = GetGValue(GetPixel(dc, x, y));
            light |= green > 200, dark |= green < 40;
        }
    const bool on_dark = GetGValue(ground) < 128;
    printf("%s: ground %02x%02x%02x, text %s\n", g_what, GetRValue(ground), GetGValue(ground), GetBValue(ground),
           (on_dark ? light : dark) ? "to be read" : "not to be seen");
    ReleaseDC(popup, dc);
    EndMenu();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) look();
    if (m == WM_INITMENUPOPUP && !g_what) PostMessageW(h, WM_APP, 0, 0);
    if (m == WM_APP) EndMenu();
    return DefWindowProcW(h, m, w, l);
}

static void show(HWND w, const char *what, HBRUSH back = nullptr) {
    g_what = what;
    g_menu = CreatePopupMenu();
    AppendMenuW(g_menu, 0, 1, L"MMMM");
    AppendMenuW(g_menu, 0, 2, L"Two");
    if (back) {
        MENUINFO info{};
        info.cbSize = sizeof info, info.fMask = MIM_BACKGROUND, info.hbrBack = back;
        SetMenuInfo(g_menu, &info);
    }
    SetTimer(w, 1, 200, nullptr);
    TrackPopupMenu(g_menu, TPM_RETURNCMD, 100, 100, 0, w, nullptr);
    KillTimer(w, 1);
    DestroyMenu(g_menu);
}

static volatile LONG g_loads;

static DWORD WINAPI load_and_free(void *) {
    while (g_loads < 3000) {
        if (HMODULE style = LoadLibraryW(L"uxtheme.dll")) FreeLibrary(style);
        InterlockedIncrement(&g_loads);
    }
    return 0;
}

// Menus open while other threads load uxtheme and free it again.
static void show_meanwhile(HWND w) {
    g_what = nullptr;
    g_menu = CreatePopupMenu();
    AppendMenuW(g_menu, 0, 1, L"One");
    HANDLE threads[2];
    for (HANDLE &t : threads) t = CreateThread(nullptr, 0, load_and_free, nullptr, 0, nullptr);
    int menus = 0;
    for (const DWORD start = GetTickCount(); (g_loads < 3000 || menus < 50) && GetTickCount() - start < 10000; ++menus)
        TrackPopupMenu(g_menu, TPM_RETURNCMD, 100, 100, 0, w, nullptr);
    g_loads = 3000;
    WaitForMultipleObjects(2, threads, TRUE, 5000);
    DestroyMenu(g_menu);
    printf("uxtheme comes and goes: menus open %d\n", menus >= 50);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc, cls.lpszClassName = L"darkmenu";
    RegisterClassW(&cls);
    HWND w = CreateWindowExW(0, L"darkmenu", L"", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);

    show(w, "not asked");
    show_meanwhile(w);
    HMODULE style = LoadLibraryW(L"uxtheme.dll");
    auto mode = reinterpret_cast<int(WINAPI *)(int)>(GetProcAddress(style, MAKEINTRESOURCEA(135)));  // SetPreferredAppMode
    auto flush = reinterpret_cast<void(WINAPI *)()>(GetProcAddress(style, MAKEINTRESOURCEA(136)));   // FlushMenuThemes
    if (!mode || !flush) return puts("this uxtheme has no dark menus");
    mode(2), flush();  // always, whatever the user's setting
    show(w, "dark");
    show(w, "dark, with a brush", CreateSolidBrush(RGB(0xE0, 0xF0, 0xFF)));
    mode(3), flush();  // never
    show(w, "light");
}
