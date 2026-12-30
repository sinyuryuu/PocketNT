// RedrawWindow with RDW_INTERNALPAINT: one WM_PAINT though nothing is to be painted, as programs that draw frame by frame ask for.
#include <windows.h>
#include <stdio.h>

static int g_paints, g_empty, g_again;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_PAINT) {
        ++g_paints;
        g_empty += !GetUpdateRect(w, nullptr, FALSE);
        if (g_again && g_again--) RedrawWindow(w, nullptr, nullptr, RDW_INTERNALPAINT);
    }
    return DefWindowProcW(w, m, a, b);
}

static void pump(const char* what) {
    g_paints = g_empty = 0;
    MSG m;
    while (MsgWaitForMultipleObjectsEx(0, nullptr, 200, QS_ALLINPUT, MWMO_INPUTAVAILABLE) != WAIT_TIMEOUT)
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    printf("%s: painted %d times, %d without a reason\n", what, g_paints, g_empty);
}

int main() {
    WNDCLASSW c = {0, proc, 0, 0, GetModuleHandleW(0), 0, 0, 0, 0, L"repaint"};
    RegisterClassW(&c);
    HWND w = CreateWindowExW(0, L"repaint", L"", WS_POPUP | WS_VISIBLE, 0, 0, 100, 100, 0, 0, c.hInstance, 0);
    HWND none = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, L"repaint", L"", WS_POPUP | WS_VISIBLE, 0, 0, 0, 0, 0, 0, c.hInstance, 0);
    HWND hidden = CreateWindowExW(0, L"repaint", L"", WS_POPUP, 0, 0, 100, 100, 0, 0, c.hInstance, 0);
    pump("shown");
    RedrawWindow(w, nullptr, nullptr, RDW_INTERNALPAINT);
    printf("waiting: %s\n", HIWORD(GetQueueStatus(QS_PAINT)) & QS_PAINT ? "yes" : "no");
    pump("asked for");
    pump("not again");
    g_again = 3;
    RedrawWindow(w, nullptr, nullptr, RDW_INTERNALPAINT);
    pump("frame by frame");
    RedrawWindow(w, nullptr, nullptr, RDW_INTERNALPAINT);
    RedrawWindow(w, nullptr, nullptr, RDW_NOINTERNALPAINT);
    pump("taken back");
    RedrawWindow(none, nullptr, nullptr, RDW_INTERNALPAINT);
    pump("a window of no size");
    RedrawWindow(hidden, nullptr, nullptr, RDW_INTERNALPAINT);
    pump("a hidden one");
    RedrawWindow(w, nullptr, nullptr, RDW_INTERNALPAINT | RDW_UPDATENOW);
    printf("at once: %d\n", g_paints);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_INTERNALPAINT);
    pump("with something to paint");
    return 0;
}
