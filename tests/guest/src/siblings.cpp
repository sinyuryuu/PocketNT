// Siblings that overlap are painted from the top of the Z order down, and one that does not clip the others covers them if it is
// painted, too. The pages of installers rely on it: they lie below the lines of their window and hide them.
#include <windows.h>
#include <stdio.h>

static const COLORREF kLine = RGB(200, 0, 0), kPage = RGB(0, 200, 0);
static char g_order[32];
static HWND g_wanted;  // the page has this painted anew when it is painted

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    const int id = GetDlgCtrlID(w);
    if (m == WM_ERASEBKGND && id == 2) {  // the page is all ground
        RECT r;
        GetClientRect(w, &r);
        HBRUSH h = CreateSolidBrush(kPage);
        FillRect(reinterpret_cast<HDC>(a), &r, h);
        DeleteObject(h);
        return 1;
    }
    if (m == WM_PAINT && id) {
        PAINTSTRUCT p;
        BeginPaint(w, &p);
        if (id == 1) {  // the line has no ground
            RECT r;
            GetClientRect(w, &r);
            HBRUSH h = CreateSolidBrush(kLine);
            FillRect(p.hdc, &r, h);
            DeleteObject(h);
        }
        EndPaint(w, &p);
        if (id == 2 && g_wanted) InvalidateRect(g_wanted, nullptr, FALSE);
        const size_t n = strlen(g_order);
        if (n < sizeof g_order - 2) g_order[n] = id == 1 ? 'L' : 'P', g_order[n + 1] = 0;
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

static void look(HWND top, const char* what) {
    for (int i = 0; i < 20; ++i, Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC d = GetDC(top);
    const COLORREF c = GetPixel(d, 50, 50);
    ReleaseDC(top, d);
    printf("  %s: painted %s, %s is seen\n", what, *g_order ? g_order : "nothing", c == kLine ? "the line" : c == kPage ? "the page" : "neither");
    *g_order = 0;
}

static void test(const char* name, DWORD line_style, DWORD page_style) {
    printf("%s\n", name);
    HWND top = CreateWindowExW(0, L"siblings", L"", WS_POPUP, 0, 0, 200, 200, 0, 0, 0, 0);
    HWND line = CreateWindowExW(0, L"siblings", L"", WS_CHILD | WS_VISIBLE | line_style, 0, 48, 200, 4, top, reinterpret_cast<HMENU>(1), 0, 0);
    HWND page = CreateWindowExW(0, L"siblings", L"", WS_CHILD | WS_VISIBLE | page_style, 0, 0, 200, 150, top, reinterpret_cast<HMENU>(2), 0, 0);
    printf("  the line is above: %s\n", GetWindow(line, GW_HWNDNEXT) == page ? "yes" : "no");
    ShowWindow(top, SW_SHOWNA);
    look(top, "shown");
    InvalidateRect(line, nullptr, FALSE);
    look(top, "the line anew");
    InvalidateRect(page, nullptr, TRUE);
    look(top, "the page anew");
    InvalidateRect(line, nullptr, FALSE);
    InvalidateRect(page, nullptr, TRUE);
    look(top, "both anew");
    InvalidateRect(line, nullptr, FALSE);
    InvalidateRect(page, nullptr, FALSE);
    look(top, "both anew, the ground stays");
    ShowWindow(page, SW_HIDE);
    look(top, "the page hidden");
    ShowWindow(page, SW_SHOWNA);
    InvalidateRect(line, nullptr, FALSE);
    look(top, "the page shown, the line anew");
    g_wanted = line;
    InvalidateRect(page, nullptr, TRUE);
    look(top, "the page anew, which wants the line");
    g_wanted = nullptr;
    DestroyWindow(top);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"siblings";
    RegisterClassW(&c);
    test("neither clips", 0, 0);
    test("the page clips", 0, WS_CLIPSIBLINGS);
    test("the line clips", WS_CLIPSIBLINGS, 0);
}
