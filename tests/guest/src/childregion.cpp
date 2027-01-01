// A child window with a region (SetWindowRgn) shows only within it, and covers nothing beyond it. Explorer hides the texts of the page
// that it leaves so: they stayed above the files.
#include <windows.h>

#include <cstdio>

static HWND g_top, g_low, g_high;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m != WM_PAINT) return DefWindowProcW(h, m, w, l);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(h, &p);
    HBRUSH b = CreateSolidBrush(h == g_top ? RGB(0, 0, 255) : h == g_low ? RGB(0, 255, 0) : RGB(255, 0, 0));
    FillRect(dc, &p.rcPaint, b);
    DeleteObject(b);
    EndPaint(h, &p);
    return 0;
}

static void shows(HWND h, const char* name) {
    HDC dc = GetDC(h);
    HRGN r = CreateRectRgn(0, 0, 0, 0);
    GetRandomRgn(dc, r, SYSRGN);
    RECT b;
    const int kind = GetRgnBox(r, &b);
    POINT o{};
    ClientToScreen(g_top, &o);
    if (kind == NULLREGION) printf("  %s: nothing", name);
    else printf("  %s: %ld,%ld-%ld,%ld%s", name, b.left - o.x, b.top - o.y, b.right - o.x, b.bottom - o.y, kind == COMPLEXREGION ? " in parts" : "");
    DeleteObject(r);
    ReleaseDC(h, dc);
}

static const char* name(HWND h) { return h == g_top ? "window" : h == g_low ? "below" : h == g_high ? "above" : "?"; }

// What a program is told of the region, and which child is at a point.
static void asked() {
    HRGN r = CreateRectRgn(0, 0, 0, 0);
    RECT b{}, box{};
    const int kind = GetWindowRgn(g_high, r), same = GetWindowRgnBox(g_high, &box);
    GetRgnBox(r, &b);
    if (kind) printf("  asked: %d %ld,%ld-%ld,%ld", kind, b.left, b.top, b.right, b.bottom);
    else printf("  asked: none");
    if (same != kind || (kind > NULLREGION && !EqualRect(&b, &box))) printf(", the box: %d %ld,%ld-%ld,%ld", same, box.left, box.top, box.right, box.bottom);
    DeleteObject(r);
    printf("\n  the children:");
    for (int x = 10; x < 200; x += 30) {
        const POINT at{x, 60};
        printf(" %s", name(ChildWindowFromPointEx(g_top, at, CWP_ALL)));
        if (HWND real = RealChildWindowFromPoint(g_top, at); real != ChildWindowFromPointEx(g_top, at, CWP_ALL)) printf("/%s", name(real));
    }
    printf("\n");
}

static void show(const char* what) {
    MSG m;
    for (const DWORD end = GetTickCount() + 100; GetTickCount() < end; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    printf("%s\n", what);
    shows(g_low, "below");
    shows(g_high, "above");
    printf("\n  the colours:");
    HDC dc = GetDC(nullptr);
    POINT o{};
    ClientToScreen(g_top, &o);
    for (int x = 10; x < 200; x += 30) {
        const COLORREF c = GetPixel(dc, o.x + x, o.y + 60);
        printf(" %s", c == RGB(0, 0, 255) ? "window" : c == RGB(0, 255, 0) ? "below" : c == RGB(255, 0, 0) ? "above" : "?");
    }
    ReleaseDC(nullptr, dc);
    printf("\n");
    asked();
}

static void say(const char* what, HRGN r) {
    SetWindowRgn(g_high, r, TRUE);
    show(what);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"childregion";
    RegisterClassW(&c);
    const DWORD child = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS;
    g_top = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, 50, 50, 200, 120, nullptr, nullptr, nullptr, nullptr);
    g_high = CreateWindowW(c.lpszClassName, L"", child, 40, 20, 110, 80, g_top, nullptr, nullptr, nullptr);
    g_low = CreateWindowW(c.lpszClassName, L"", child, 20, 40, 100, 40, g_top, nullptr, nullptr, nullptr);
    say("no region", nullptr);
    say("its left part", CreateRectRgn(0, 0, 30, 80));
    say("nothing", CreateRectRgn(0, 0, 0, 0));
    say("its right part, and beyond", CreateRectRgn(70, 0, 500, 80));
    say("a part of it", CreateRectRgn(20, 0, 60, 80));
    MoveWindow(g_high, 80, 20, 110, 80, TRUE);
    show("moved");
    MoveWindow(g_high, 80, 20, 40, 80, TRUE);
    show("smaller");
    MoveWindow(g_high, 40, 20, 110, 80, TRUE);
    show("as it was");
    say("no region again", nullptr);
    DestroyWindow(g_top);
    return 0;
}
