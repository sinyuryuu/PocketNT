// A window that is dragged to the left or the right edge of the screen gets that half of it, and at the top all of it. Dragged away
// again it has the size that it had. One that cannot be sized only moves.
#include <windows.h>
#include <cstdio>
#include <cstdlib>

static int g_frame;
static RECT g_work;

static void mouse(DWORD flags) {
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags;
    SendInput(1, &i, sizeof i);
}

static void go(int x, int y) {
    SetCursorPos(x, y);
    mouse(MOUSEEVENTF_MOVE);
}

struct Way { POINT from, to; };

// The hand, which goes on while the window's thread is in the system's own loop.
static DWORD WINAPI hand(void *p) {
    const Way w = *static_cast<Way *>(p);
    for (int step = 1; step <= 5; ++step) {
        Sleep(60);
        go(w.from.x + (w.to.x - w.from.x) * step / 5, w.from.y + (w.to.y - w.from.y) * step / 5);
    }
    Sleep(60);
    mouse(MOUSEEVENTF_LEFTUP);
    return 0;
}

static void pump(DWORD ms) {
    MSG m;
    for (const DWORD until = GetTickCount() + ms; static_cast<int>(until - GetTickCount()) > 0; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

static RECT place(HWND w) {
    RECT r;
    GetWindowRect(w, &r);
    return r;
}

// By the middle of its title bar.
static RECT drag(HWND w, int x, int y) {
    const RECT r = place(w);
    Way way{{(r.left + r.right) / 2, r.top + g_frame + GetSystemMetrics(SM_CYCAPTION) / 2}, {x, y}};
    go(way.from.x, way.from.y);
    pump(100);
    mouse(MOUSEEVENTF_LEFTDOWN);
    HANDLE t = CreateThread(nullptr, 0, hand, &way, 0, nullptr);
    pump(700);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    pump(100);
    return place(w);
}

static const char *yes(bool b) { return b ? "yes" : "no"; }

// But for the frame, most of which cannot be seen.
static bool at(const RECT &r, int left, int right) {
    return abs(r.left - left) <= g_frame && abs(r.right - right) <= g_frame && abs(r.top - g_work.top) <= g_frame && abs(r.bottom - g_work.bottom) <= g_frame;
}

static bool sized(const RECT &r, const RECT &as) { return r.right - r.left == as.right - as.left && r.bottom - r.top == as.bottom - as.top; }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW, c.lpszClassName = L"snapped";
    RegisterClassW(&c);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_work, 0);
    g_frame = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const int width = g_work.right - g_work.left, height = g_work.bottom - g_work.top;
    const int left = g_work.left, right = g_work.right, x = left + width / 2, y = g_work.top + height / 2;
    const bool upright = height > width;  // no halves there
    HWND w = CreateWindowW(L"snapped", L"snapped", WS_OVERLAPPEDWINDOW | WS_VISIBLE, left + width / 4, g_work.top + height / 4, width / 3, height / 3, nullptr,
                           nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    pump(200);
    const RECT first = place(w);

    RECT r = drag(w, left, y);
    printf("left edge: that half %s\n", yes(upright ? sized(r, first) : at(r, left, x)));
    r = drag(w, x, y);
    printf("away again: the size it had %s, under the pointer %s\n", yes(sized(r, first)), yes(r.left < x && x < r.right && r.top < y && y < r.bottom));
    r = drag(w, right - 1, y);
    printf("right edge: that half %s\n", yes(upright ? sized(r, first) : at(r, x, right)));
    r = drag(w, x, g_work.top);
    printf("top: all of it %s, maximized %s\n", yes(at(r, left, right)), yes(IsZoomed(w)));
    ShowWindow(w, SW_RESTORE);
    pump(100);
    printf("restored: the size it had %s\n", yes(sized(place(w), first)));
    r = drag(w, x + width / 8, y);
    printf("elsewhere: the size it had %s\n", yes(sized(r, first)));

    SetWindowLongW(w, GWL_STYLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE);
    const RECT fixed = place(w);
    r = drag(w, left, y);
    printf("one that cannot be sized, left edge: as it was %s, moved %s\n", yes(sized(r, fixed)), yes(r.left < fixed.left));
    r = drag(w, x, g_work.top);
    printf("one that cannot be sized, top: as it was %s, maximized %s\n", yes(sized(r, fixed)), yes(IsZoomed(w)));
}
