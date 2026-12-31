// The DC of a window that does not show: nothing is drawn there, and it takes no longer for a large window. A program may take it
// then, keep it, show the window and draw on.
#include <windows.h>
#include <stdio.h>
#include <algorithm>

static void draw(const char* what, HDC d, int x, int y) {
    const COLORREF red = RGB(200, 0, 0);
    SetPixel(d, x, y, red);
    const COLORREF c = GetPixel(d, x, y);
    printf("  %s: %s\n", what, c == CLR_INVALID ? "nothing to draw on" : c == red ? "drawn" : "not drawn");
}

static void copy(HDC from) {  // must not crash; which pixels come is not documented
    HDC to = CreateCompatibleDC(from);
    HBITMAP b = CreateCompatibleBitmap(from, 300, 200);
    HGDIOBJ old = SelectObject(to, b);
    BitBlt(to, 0, 0, 300, 200, from, 0, 0, SRCCOPY);
    SelectObject(to, old);
    DeleteObject(b);
    DeleteDC(to);
}

static HWND make(DWORD style, int cx, int cy, HWND parent) {
    return CreateWindowExW(0, L"hiddendc", L"", style, 0, 0, cx, cy, parent, nullptr, nullptr, nullptr);
}

static void kept(const char* name, bool child) {
    printf("%s\n", name);
    HWND top = make(WS_POPUP, 300, 200, nullptr), w = child ? make(WS_CHILD | WS_VISIBLE, 2000, 2000, top) : top;
    HDC d = GetDC(w);
    draw("hidden", d, 299, 199);
    copy(d);
    ShowWindow(top, SW_SHOWNA);
    draw("shown", d, 299, 199);
    ShowWindow(top, SW_HIDE);
    draw("hidden again", d, 299, 199);
    SetWindowPos(top, nullptr, 0, 0, 600, 500, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(top, SW_SHOWNA);
    draw("shown again, larger", d, 599, 499);
    ReleaseDC(w, d);
    DestroyWindow(top);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.lpszClassName = L"hiddendc";
    RegisterClassW(&c);
    kept("a window's DC", false);
    kept("a child's DC", true);
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    LONGLONG least = MAXLONGLONG;  // of ten, as the processor may be busy
    for (int i = 0; i < 10; ++i) {
        HWND w = make(WS_POPUP, 2000, 2000, nullptr);
        QueryPerformanceCounter(&a);
        HDC d = GetDC(w);
        QueryPerformanceCounter(&b);
        ReleaseDC(w, d);
        DestroyWindow(w);
        least = std::min(least, b.QuadPart - a.QuadPart);
    }
    printf("the first DC of a large one takes %s\n", least * 1000 < f.QuadPart ? "less than a millisecond" : "longer");
}
