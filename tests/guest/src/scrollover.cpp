// ScrollWindowEx in a window with a child that stays where it is, as a list scrolls below its header: the child's picture does not
// come along, and what it covered before is to be drawn. With SW_SCROLLCHILDREN the child moves with the rest.
#include <windows.h>

#include <cstdio>

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_ERASEBKGND) {
        RECT r;
        GetClientRect(w, &r);
        HBRUSH b = CreateSolidBrush(GetParent(w) ? 0x0000FF : 0xFFFFFF);
        FillRect(reinterpret_cast<HDC>(wp), &r, b);
        DeleteObject(b);
        return 1;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void scroll(const char* what, HWND w, HWND child, UINT flags) {
    SetWindowPos(child, nullptr, 0, 0, 200, 20, SWP_NOZORDER);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    ScrollWindowEx(w, 0, 30, nullptr, nullptr, nullptr, nullptr, flags);
    GdiFlush();
    RECT r;
    GetWindowRect(child, &r);
    MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&r), 2);
    HRGN u = CreateRectRgn(0, 0, 0, 0);
    GetUpdateRgn(w, u, FALSE);
    HDC dc = GetDCEx(w, nullptr, DCX_CACHE);
    printf("%s: it is at %ld\n", what, r.top);
    static const int at[] = {25, 40, 60};
    for (int y : at) printf("  at %d: %06lx%s\n", y, GetPixel(dc, 100, y), PtInRegion(u, 100, y) ? ", to be drawn" : "");
    DeleteObject(u);
    ReleaseDC(w, dc);
    ValidateRect(w, nullptr);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"scrollover";
    RegisterClassW(&c);
    HWND w = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    HWND child = CreateWindowExW(0, c.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 20, w, nullptr, nullptr, nullptr);
    scroll("the child stays", w, child, SW_INVALIDATE | SW_ERASE);
    scroll("the child moves too", w, child, SW_INVALIDATE | SW_ERASE | SW_SCROLLCHILDREN);
    DestroyWindow(w);
}
