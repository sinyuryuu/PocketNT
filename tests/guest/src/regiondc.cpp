// GetDCEx with a region (DCX_INTERSECTRGN): what can be drawn on is within it, whatever clip region the program selects later.
// The common controls draw the edge of a list so: around it the old one is left out, and theirs comes there.
#include <windows.h>

#include <cstdio>

static void look(HWND w, const char* when) {
    HDC dc = GetWindowDC(w);
    printf("%s:", when);
    static const int at[] = {5, 45, 95};
    for (int x : at) printf(" %06lx", GetPixel(dc, x, 50));
    printf("\n");
    ReleaseDC(w, dc);
}

static void fill(HDC dc, COLORREF c) {
    const RECT all{0, 0, 200, 200};
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &all, b);
    DeleteObject(b);
    GdiFlush();
}

int main() {
    HWND w = CreateWindowExW(WS_EX_TOPMOST, L"Static", L"", WS_POPUP | WS_VISIBLE, 100, 100, 200, 100, nullptr, nullptr, nullptr, nullptr);
    UpdateWindow(w);
    HDC all = GetWindowDC(w);
    fill(all, 0xFFFFFF);
    ReleaseDC(w, all);

    HRGN middle = CreateRectRgn(120, 100, 180, 200);  // on the screen
    HDC dc = GetDCEx(w, middle, DCX_WINDOW | DCX_INTERSECTRGN | DCX_CACHE);
    HRGN mine = CreateRectRgn(0, 0, 0, 0);
    printf("a clip region of its own: %d\n", GetClipRgn(dc, mine));
    fill(dc, 0x0000FF);
    look(w, "red, at 5, 45 and 95");
    ExcludeClipRect(dc, 0, 0, 200, 200);
    fill(dc, 0x00FF00);
    look(w, "green, with everything left out");
    SelectClipRgn(dc, nullptr);
    fill(dc, 0xFF0000);
    look(w, "blue, with that taken back");
    ReleaseDC(w, dc);
    DestroyWindow(w);
}
