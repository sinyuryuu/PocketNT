// WM_WINDOWPOSCHANGED comes for a change only. AnyDesk's window sets its size again when it gets one, which would never end.
// That size, place and Z order count is documented. That showing, hiding and a new frame do, too, is how it is here.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

static int g_changed;
static bool g_again;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_WINDOWPOSCHANGED && ++g_changed < 9 && g_again) SetWindowPos(w, nullptr, 0, 0, 300, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return DefWindowProcW(w, m, a, b);
}

static void place(const char* what, HWND w, int x, int y, int cx, int cy, UINT flags) {
    g_changed = 0;
    const BOOL ok = SetWindowPos(w, HWND_TOP, x, y, cx, cy, flags | SWP_NOACTIVATE);
    printf("  %s: %d, %d\n", what, ok, g_changed);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"PntUnmoved";
    RegisterClassW(&c);
    constexpr UINT size = SWP_NOMOVE | SWP_NOZORDER, move = SWP_NOSIZE | SWP_NOZORDER, neither = size | move;
    for (const bool visible : {false, true}) {
        const DWORD style = visible ? WS_POPUP | WS_VISIBLE : WS_POPUP;
        HWND w = CreateWindowW(c.lpszClassName, L"", style, 10, 20, 200, 100, nullptr, nullptr, nullptr, nullptr);
        HWND above = CreateWindowW(L"STATIC", L"", style, 10, 20, 200, 100, nullptr, nullptr, nullptr, nullptr);
        printf("%s\n", visible ? "visible" : "hidden");
        place("the same size", w, 0, 0, 200, 100, size);
        place("the same place", w, 10, 20, 0, 0, move);
        place("neither", w, 0, 0, 0, 0, neither);
        place("moved", w, 11, 20, 0, 0, move);
        place("sized", w, 0, 0, 201, 100, size);
        place("before the other window", w, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        place("a new frame", w, 0, 0, 0, 0, neither | SWP_FRAMECHANGED);
        for (const bool show : {!visible, visible})
            place(show ? "shown" : "hidden", w, 0, 0, 0, 0, neither | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        g_again = true;
        place("sized, and again when told", w, 0, 0, 300, 200, size);
        g_again = false;
        DestroyWindow(above);
        DestroyWindow(w);
    }
}
