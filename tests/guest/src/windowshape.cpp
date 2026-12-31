// SetWindowRgn tells the window as SetWindowPos does with SWP_FRAMECHANGED, and asks anew how much of it the client area takes. A
// program that draws its own title bar and answers only then, as LINE does, had the usual one above its own.
#include <windows.h>

#include <cstdio>

static int g_asked, g_changing, g_changed;
static UINT g_flags;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCALCSIZE && w) {
        ++g_asked;
        return 0;  // all of it
    }
    if (m == WM_WINDOWPOSCHANGING) ++g_changing;
    if (m == WM_WINDOWPOSCHANGED) {
        ++g_changed;
        g_flags = reinterpret_cast<WINDOWPOS *>(l)->flags;
    }
    return DefWindowProcW(h, m, w, l);
}

static void say(HWND h, const char *what) {
    RECT r, c;
    GetWindowRect(h, &r);
    GetClientRect(h, &c);
    const bool all = c.right == r.right - r.left && c.bottom == r.bottom - r.top;
    printf("%s: asked %s, told %s%s%s, %s\n", what, g_asked ? "yes" : "no", g_changing && g_changed ? "yes" : "no",
           g_flags & SWP_FRAMECHANGED ? ", a new frame" : "", g_flags & SWP_NOREDRAW ? ", not to draw" : "", all ? "no title bar" : "a title bar");
    g_asked = g_changing = g_changed = 0;
    g_flags = 0;
}

int wmain() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"windowshape";
    RegisterClassW(&c);
    for (int shown = 0; shown < 2; ++shown) {
        HWND h = CreateWindowExW(0, c.lpszClassName, L"shape", WS_POPUP | WS_CAPTION | WS_SYSMENU | (shown ? WS_VISIBLE : 0), 20, 20, 300, 200, nullptr, nullptr, c.hInstance, nullptr);
        g_asked = g_changing = g_changed = 0;
        g_flags = 0;
        printf("%s\n", shown ? "shown" : "hidden");
        say(h, "  made");
        SetWindowRgn(h, CreateRectRgn(0, 0, 300, 200), TRUE);
        say(h, "  a shape");
        SetWindowRgn(h, CreateRectRgn(0, 0, 200, 200), FALSE);
        say(h, "  another, without drawing");
        SetWindowRgn(h, nullptr, TRUE);
        say(h, "  none");
        DestroyWindow(h);
    }
    return 0;
}
