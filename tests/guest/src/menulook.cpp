// The background of popup menus: the brush that a program gives them (MENUINFO.hbrBack) is around the items, too, and separators
// that the program draws itself are measured and drawn like its other items. An item without a text is a separator, too.
#include <windows.h>

#include <commctrl.h>

#include <cstdio>
#include <initializer_list>

static int g_measured, g_drawn;

static void look(HWND h);

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) look(h);
    if (m == WM_MEASUREITEM) {
        auto *x = reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (x->itemData == 2) ++g_measured;
        x->itemWidth = 100, x->itemHeight = x->itemData == 2 ? 15 : 30;
        return TRUE;
    }
    if (m == WM_DRAWITEM) {
        auto *x = reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (x->itemData == 2) ++g_drawn;
        SetDCBrushColor(x->hDC, x->itemData == 2 ? RGB(200, 0, 0) : RGB(0, 0, 200));
        FillRect(x->hDC, &x->rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return TRUE;
    }
    return DefWindowProcW(h, m, w, l);
}

static HMENU g_menu;
static const char *g_what;

static unsigned at(HDC dc, int x, int y) {
    const COLORREF c = GetPixel(dc, x, y);
    return GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
}

// Runs while the menu is open.
static void look(HWND h) {
    HWND popup = WindowFromPoint({110, 110});  // the owner is only 50 wide
    if (popup == GetDesktopWindow()) return;
    KillTimer(h, 1);
    RECT r, first, line;
    GetWindowRect(popup, &r);
    GetMenuItemRect(popup, g_menu, 0, &first);
    GetMenuItemRect(popup, g_menu, 1, &line);
    HDC dc = GetWindowDC(popup);
    const int right = r.right - r.left, bottom = r.bottom - r.top;
    printf("%s: border %06x %06x %06x %06x, item %06x, separator %06x, %ld high\n", g_what, at(dc, 1, bottom / 2), at(dc, right - 2, bottom / 2),
           at(dc, right / 2, 1), at(dc, right / 2, bottom - 2), at(dc, right - 5, first.top - r.top + 3), at(dc, 6, line.top - r.top + 5),
           line.bottom - line.top);
    ReleaseDC(popup, dc);
    EndMenu();
}

enum Middle { Separator, NoText, EmptyText };

static void show(HWND w, const char *what, HBRUSH back, UINT type, Middle middle = Separator) {
    g_what = what;
    g_menu = CreatePopupMenu();
    AppendMenuW(g_menu, type, 1, type ? reinterpret_cast<LPCWSTR>(1) : L"One");
    if (middle == Separator) {
        AppendMenuW(g_menu, type | MF_SEPARATOR, 0, reinterpret_cast<LPCWSTR>(2));
    } else {  // as Task Manager's menus say it: with a number, but neither a type nor a text
        MENUITEMINFOW item{};
        item.cbSize = sizeof item, item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID, item.wID = 0x800;
        if (middle == EmptyText) item.fMask |= MIIM_STRING, item.dwTypeData = const_cast<LPWSTR>(L"");
        InsertMenuItemW(g_menu, 1, TRUE, &item);
    }
    AppendMenuW(g_menu, type, 3, type ? reinterpret_cast<LPCWSTR>(3) : L"Two");
    if (back) {
        MENUINFO info{};
        info.cbSize = sizeof info, info.fMask = MIM_BACKGROUND, info.hbrBack = back;
        SetMenuInfo(g_menu, &info);
    }
    SetTimer(w, 1, 200, nullptr);
    TrackPopupMenu(g_menu, TPM_RETURNCMD, 100, 100, 0, w, nullptr);
    DestroyMenu(g_menu);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"MenuLook";
    RegisterClassW(&wc);
    HWND w = CreateWindowW(L"MenuLook", L"", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    const HBRUSH dark = CreateSolidBrush(RGB(32, 33, 34));
    show(w, "plain", nullptr, 0);
    show(w, "brush", dark, 0);
    show(w, "null brush", static_cast<HBRUSH>(GetStockObject(NULL_BRUSH)), 0);
    show(w, "no text", nullptr, 0, NoText);
    show(w, "empty text", nullptr, 0, EmptyText);
    show(w, "own items", dark, MF_OWNERDRAW);
    printf("separator measured %d, drawn %s\n", g_measured, g_drawn ? "yes" : "no");
    DestroyWindow(w);

    // The common controls fill what an icon of a menu is drawn on with CLR_NONE: past the palette's end, so its first colour, black.
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof info.bmiHeader, 4, -4, 1, 32};
    DWORD *bits;
    SelectObject(dc, CreateDIBSection(dc, &info, 0, reinterpret_cast<void **>(&bits), nullptr, 0));
    const RECT all{0, 0, 4, 4};
    for (COLORREF c : {RGB(1, 2, 3), PALETTERGB(1, 2, 3), PALETTEINDEX(19), PALETTEINDEX(1000), static_cast<COLORREF>(CLR_NONE)}) {
        SetBkColor(dc, c);
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &all, nullptr, 0, nullptr);
        GdiFlush();
        printf("%08lx fills with %08lx\n", c, bits[0]);
    }
}
