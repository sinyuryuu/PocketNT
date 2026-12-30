// A window that scrolls: what came free still shows what was there before until the program has painted it, and nobody is to see
// that on the screen. The same for one that clears its ground before it paints. A program that paints nothing is shown all the same. And what moves is right, whichever way it goes and
// whatever is in the way.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

constexpr int W = 300, H = 200, STEP = 40, TRIES = 24;
static HWND g_window;
static COLORREF g_colour = RGB(200, 0, 0);
static HANDLE g_scrolled, g_seen;
static COLORREF g_found[TRIES];
static bool g_paints = true, g_clears = false;

static void fill(HDC dc, const RECT& r, COLORREF colour) {
    HBRUSH b = CreateSolidBrush(colour);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_ERASEBKGND && g_clears) {
        RECT r;
        GetClientRect(w, &r);
        fill(reinterpret_cast<HDC>(wp), r, RGB(255, 255, 255));
        return 1;
    }
    if (m != WM_PAINT) return DefWindowProcW(w, m, wp, lp);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(w, &p);
    if (g_clears) SetEvent(g_scrolled), Sleep(4);  // someone looks at the screen now
    if (g_paints) fill(dc, p.rcPaint, g_colour);
    EndPaint(w, &p);
    return 0;
}

static void pump(DWORD ms) {
    MSG m;
    for (const DWORD until = GetTickCount() + ms; static_cast<int>(until - GetTickCount()) > 0; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

// Looks at the screen as soon as the window has scrolled.
static DWORD WINAPI eye(void*) {
    for (COLORREF& found : g_found) {
        WaitForSingleObject(g_scrolled, INFINITE);
        HDC screen = GetDC(nullptr);
        found = GetPixel(screen, 100 + W / 2, 100 + H - STEP / 2);
        ReleaseDC(nullptr, screen);
        SetEvent(g_seen);
    }
    return 0;
}

// By WM_PAINT; or as Notepad does it: with ScrollDC, and what came free is drawn with another DC, after a look at the font.
static void seen(bool by_dc) {
    g_scrolled = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_seen = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, eye, nullptr, 0, nullptr);
    int old = 0, other = 0;
    for (COLORREF& found : g_found) {
        const COLORREF before = g_colour;
        g_colour ^= RGB(200, 0, 200);
        RECT fresh;
        if (by_dc) {
            HDC dc = GetDC(g_window);
            ScrollDC(dc, 0, -STEP, nullptr, nullptr, nullptr, &fresh);
            ReleaseDC(g_window, dc);
            dc = GetDC(g_window);
            TEXTMETRICW font;
            GetTextMetricsW(dc, &font);
            ReleaseDC(g_window, dc);
        } else {
            ScrollWindowEx(g_window, 0, -STEP, nullptr, nullptr, nullptr, nullptr, SW_INVALIDATE);
        }
        SetEvent(g_scrolled);
        Sleep(4);  // the program is about to paint
        if (by_dc) {
            HDC dc = GetDC(g_window);
            fill(dc, fresh, g_colour);
            ReleaseDC(g_window, dc);
        } else {
            UpdateWindow(g_window);
        }
        WaitForSingleObject(g_seen, INFINITE);
        old += found == before;
        other += found != before && found != g_colour;
        pump(30);
    }
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    // Now and then a busy machine lets the program paint too late.
    printf("what came free, painted by %s: on the screen %s%s\n", by_dc ? "the program itself" : "WM_PAINT", old * 3 < TRIES ? "painted" : "AS BEFORE", other ? ", ANOTHER COLOUR" : "");
}

// Its ground is cleared first, and what is on it comes a moment later.
static void cleared() {
    g_scrolled = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_seen = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, eye, nullptr, 0, nullptr);
    int empty = 0;
    g_clears = true;
    for (COLORREF& found : g_found) {
        g_colour ^= RGB(200, 0, 200);
        InvalidateRect(g_window, nullptr, TRUE);
        UpdateWindow(g_window);
        WaitForSingleObject(g_seen, INFINITE);
        empty += found == RGB(255, 255, 255);
        pump(30);
    }
    g_clears = false;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    printf("a window that clears its ground first: on the screen %s\n", empty * 3 < TRIES ? "painted" : "EMPTY");
}

static void unpainted() {
    g_paints = false;
    HDC dc = GetDC(g_window);
    RECT mark{0, H - 2 * STEP, W, H - STEP};
    fill(dc, mark, RGB(0, 200, 0));
    ReleaseDC(g_window, dc);
    ScrollWindowEx(g_window, 0, -STEP, nullptr, nullptr, nullptr, nullptr, 0);
    HDC screen = GetDC(nullptr);
    bool there = false;
    for (int i = 0; i < 50 && !there; ++i, Sleep(10)) there = GetPixel(screen, 100 + W / 2, 100 + H - 5 * STEP / 2) == RGB(0, 200, 0);
    ReleaseDC(nullptr, screen);
    printf("a program that paints nothing: %s\n", there ? "scrolled on the screen" : "NOT SCROLLED");
}

static COLORREF at(int x, int y) { return RGB(x % 256, y % 256, 64 + x / 256); }

static void moved() {
    HWND pane = CreateWindowW(L"scrollpaint", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, W, H, g_window, nullptr, nullptr, nullptr);
    HWND over = CreateWindowW(L"static", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 60, 50, 90, 30, g_window, nullptr, nullptr, nullptr);
    SetWindowPos(over, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    pump(50);
    HDC dc = GetDC(pane), mem = CreateCompatibleDC(dc);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, W, -H, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    DWORD* px;
    SelectObject(mem, CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0));
    const RECT hole{60, 50, 150, 80};
    for (int dy : {-7, 0, 7})
        for (int dx : {-110, -5, 0, 5, 110}) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const COLORREF c = at(x, y);
                    px[y * W + x] = GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
                }
            BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
            HRGN anew = CreateRectRgn(0, 0, 0, 0);
            ScrollWindowEx(pane, dx, dy, nullptr, nullptr, anew, nullptr, 0);
            BitBlt(mem, 0, 0, W, H, dc, 0, 0, SRCCOPY);
            GdiFlush();
            int wrong = 0, right = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    if (PtInRect(&hole, {x, y}) || PtInRegion(anew, x, y)) continue;
                    const COLORREF c = at(x - dx, y - dy);
                    const DWORD want = GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
                    ++((px[y * W + x] & 0xFFFFFF) == want ? right : wrong);
                }
            printf("by %d,%d: %d right, %d wrong\n", dx, dy, right, wrong);
            DeleteObject(anew);
        }
    ReleaseDC(pane, dc);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"scrollpaint";
    RegisterClassW(&c);
    g_window = CreateWindowExW(WS_EX_TOPMOST, L"scrollpaint", L"", WS_POPUP | WS_VISIBLE, 100, 100, W, H, nullptr, nullptr, nullptr, nullptr);
    UpdateWindow(g_window);
    pump(300);
    seen(false);
    seen(true);
    cleared();
    unpainted();
    moved();
    return 0;
}
