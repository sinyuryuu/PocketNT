// A single per-monitor-aware window survives a sequence of host display changes.
#include <windows.h>
#include <cstdio>

static int changes, screens;
static UINT reported;
static RECT suggested, initial;
static HWND fixed;

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DPICHANGED) {
        ++changes;
        reported = LOWORD(wp) == HIWORD(wp) ? LOWORD(wp) : 0;
        suggested = *reinterpret_cast<RECT*>(lp);
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) ++screens;
    return DefWindowProcW(w, msg, wp, lp);
}

static int check(HWND w, const char *request, int width, int height, int dpi, int expected) {
    const int before = screens;
    FILE *out = fopen("C:\\t\\live_dpi.in", "ab");
    if (!out) return 1;
    fprintf(out, "%s\n", request);
    fclose(out);
    for (int n = 0; n < 500 && screens == before; ++n) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(10);
    }
    HDC dc = GetDC(nullptr);
    const int device = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    const int system = GetDpiForSystem(), window = GetDpiForWindow(w);
    const int x = GetSystemMetrics(SM_CXSCREEN), y = GetSystemMetrics(SM_CYSCREEN);
    printf("%dx%d system=%d device=%d window=%d changes=%d\n", x, y, system, device, window, changes);
    if (screens == before || changes != expected || x != width || y != height) return 2;
    if (device != dpi || window != dpi || system != dpi || reported != static_cast<UINT>(dpi)) return 3;
    if (suggested.right <= suggested.left || suggested.bottom <= suggested.top) return 4;
    if (GetSystemMetrics(SM_CYCAPTION) != GetSystemMetricsForDpi(SM_CYCAPTION, dpi)) return 5;
    RECT current{};
    if (!GetClientRect(fixed, &current) || !EqualRect(&current, &initial)) return 8;
    return 0;
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"TestLiveDpi";
    cls.lpfnWndProc = proc;
    if (!RegisterClassW(&cls)) return 6;
    HWND w = CreateWindowW(cls.lpszClassName, L"Test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 5, 5, 350, 270,
                           nullptr, nullptr, cls.hInstance, nullptr);
    if (!w) return 7;
    fixed = CreateWindowW(L"STATIC", L"Fixed", WS_POPUP | WS_CAPTION | WS_VISIBLE, 30, 30, 320, 240,
                          nullptr, nullptr, cls.hInstance, nullptr);
    if (!fixed || !GetClientRect(fixed, &initial)) return 9;
    int result = check(w, "z 1280 800 144", 1280, 800, 144, 1);
    if (!result) result = check(w, "z 960 640", 960, 640, 144, 1);
    if (!result) result = check(w, "z 800 600 192", 800, 600, 192, 2);
    if (!result) result = check(w, "z 1280 800 96", 1280, 800, 96, 3);
    DestroyWindow(fixed);
    DestroyWindow(w);
    return result;
}
