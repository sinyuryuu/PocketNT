// Points from the device's coordinates to the program's and back, in a window's DC while it is painted. Many programs that draw
// into a bitmap first take the size of what they copy from there.
#include <windows.h>
#include <cstdio>

static void there_and_back(const char* name, HDC dc) {
    POINT p[2] = {{0, 0}, {200, 100}};
    const BOOL back = DPtoLP(dc, p, 2);
    printf("  %s: %d, %ld,%ld %ld,%ld", name, back, p[0].x, p[0].y, p[1].x, p[1].y);
    const BOOL there = LPtoDP(dc, p, 2);
    printf("; %d, %ld,%ld %ld,%ld\n", there, p[0].x, p[0].y, p[1].x, p[1].y);
}

static void all(HDC dc) {
    there_and_back("as it is", dc);
    SetViewportOrgEx(dc, 5, 7, nullptr);
    there_and_back("viewport moved", dc);
    SetWindowOrgEx(dc, 20, 30, nullptr);
    there_and_back("window moved", dc);
    SetViewportOrgEx(dc, 20, 30, nullptr);
    there_and_back("both the same", dc);
    SetViewportOrgEx(dc, 0, 0, nullptr);
    SetWindowOrgEx(dc, 0, 0, nullptr);
    there_and_back("moved back", dc);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m != WM_PAINT) return DefWindowProcW(w, m, a, b);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(w, &p);
    all(dc);
    EndPaint(w, &p);
    return 0;
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"points";
    RegisterClassW(&c);
    for (int right = 0; right < 2; ++right) {
        printf(right ? "laid out from the right\n" : "a window\n");
        HWND w = CreateWindowExW(right ? WS_EX_LAYOUTRTL : 0, L"points", L"", WS_POPUP, 50, 50, 200, 100, nullptr, nullptr, nullptr, nullptr);
        ShowWindow(w, SW_SHOW);
        UpdateWindow(w);
        DestroyWindow(w);
    }
    printf("in memory\n");
    HDC mem = CreateCompatibleDC(nullptr);
    there_and_back("new", mem);
    all(mem);
    DeleteDC(mem);
}
