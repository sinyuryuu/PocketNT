// Messages that the kernel sends to a window while the window is at the one before, 60 inside each other: 32-bit programs too have
// room for that on their 64-bit stack.
#include <windows.h>
#include <stdio.h>

static int depth;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_WINDOWPOSCHANGING && depth < 60) {
        ++depth;
        SetWindowPos(w, nullptr, depth, depth, 100 + depth, 100, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    return DefWindowProcW(w, m, a, b);
}

int main() {
    WNDCLASSW k{};
    k.lpfnWndProc = proc, k.lpszClassName = L"nesting";
    RegisterClassW(&k);
    HWND w = CreateWindowExW(0, L"nesting", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    for (int again = 0; again < 3; ++again) {
        depth = 0;
        SetWindowPos(w, nullptr, 200 + again, 1, 100, 100, SWP_NOZORDER | SWP_NOACTIVATE);
        printf("%d deep\n", depth);
    }
    DestroyWindow(w);
}
