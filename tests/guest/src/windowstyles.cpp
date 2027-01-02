// WS_CLIPSIBLINGS: Windows gives it to each window that is no child, whatever the program asks for, and nobody takes it away from a window on
// the desktop. Programs compare the style of a window with one that they expect, and some find windows by it.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

static bool g_tell;

static DWORD style(HWND w) { return static_cast<DWORD>(GetWindowLongW(w, GWL_STYLE)); }

// What was asked for, and not what came of that
static void made(const char* where, HWND w, const CREATESTRUCTW* c) {
    printf("  %s: %08lx, %lx, has %08lx, %lx\n", where, static_cast<DWORD>(c->style), c->dwExStyle, style(w), static_cast<DWORD>(GetWindowLongW(w, GWL_EXSTYLE)));
}

static LRESULT CALLBACK hook(int code, WPARAM w, LPARAM l) {
    if (g_tell && code == HCBT_CREATEWND) made("a hook", reinterpret_cast<HWND>(w), reinterpret_cast<CBT_CREATEWNDW*>(l)->lpcs);
    return CallNextHookEx(nullptr, code, w, l);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (g_tell && m == WM_NCCREATE) made("WM_NCCREATE", w, reinterpret_cast<CREATESTRUCTW*>(b));
    if (g_tell && (m == WM_STYLECHANGING || m == WM_STYLECHANGED)) {
        const auto s = reinterpret_cast<STYLESTRUCT*>(b);
        printf("  %s: %08lx to %08lx, has %08lx\n", m == WM_STYLECHANGED ? "changed" : "changing", s->styleOld, s->styleNew, style(w));
    }
    return DefWindowProcW(w, m, a, b);
}

static HWND window(DWORD s, HWND parent = nullptr, const wchar_t* cls = L"windowstyles") { return CreateWindowExW(0, cls, L"", s, 0, 0, 20, 20, parent, nullptr, nullptr, nullptr); }

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"windowstyles";
    RegisterClassW(&c);
    const HWND top = window(WS_POPUP);
    for (DWORD s : {0ul, static_cast<DWORD>(WS_POPUP), static_cast<DWORD>(WS_POPUP | WS_CAPTION), static_cast<DWORD>(WS_CHILD), static_cast<DWORD>(WS_CHILD | WS_POPUP), static_cast<DWORD>(WS_CHILD | WS_CAPTION),
                    static_cast<DWORD>(WS_THICKFRAME), static_cast<DWORD>(WS_POPUP | WS_THICKFRAME)}) {
        const HWND w = window(s, (s & (WS_CHILD | WS_POPUP)) == WS_CHILD ? top : nullptr);
        printf("%08lx: %08lx", s, style(w));
        SetWindowLongW(w, GWL_STYLE, static_cast<LONG>(s)), printf(", given again %08lx", style(w));
        SetWindowLongW(w, GWL_STYLE, static_cast<LONG>(WS_POPUP)), printf(", WS_POPUP %08lx", style(w));
        SetWindowLongW(w, GWL_STYLE, WS_CHILD), printf(", WS_CHILD %08lx", style(w));
        SetWindowLongW(w, GWL_STYLE, 0), printf(", none %08lx\n", style(w));
        DestroyWindow(w);
    }
    SetWindowsHookExW(WH_CBT, hook, nullptr, GetCurrentThreadId());
    g_tell = true;
    for (DWORD s : {static_cast<DWORD>(WS_POPUP), 0ul, static_cast<DWORD>(WS_POPUP | WS_CAPTION), static_cast<DWORD>(WS_CHILD)}) printf("what the window hears of %08lx\n", s), SetWindowLongW(window(s, s == WS_CHILD ? top : nullptr), GWL_STYLE, static_cast<LONG>(s));
    g_tell = false;
    const HWND message = window(WS_POPUP, HWND_MESSAGE);
    printf("for messages only: %08lx", style(message));
    SetWindowLongW(message, GWL_STYLE, 0), printf(", none %08lx\n", style(message));
    const HWND child = window(WS_CHILD, top);
    SetParent(child, nullptr), printf("a child put on the desktop: %08lx", style(child));
    SetWindowLongW(child, GWL_STYLE, static_cast<LONG>(WS_POPUP)), printf(", WS_POPUP %08lx", style(child));
    SetParent(child, top), printf(", put back %08lx", style(child));
    SetWindowLongW(child, GWL_STYLE, WS_CHILD), printf(", WS_CHILD %08lx\n", style(child));
    printf("a dialog %08lx, the list of a combo box %08lx\n", style(window(WS_POPUP, nullptr, L"#32770")), style(window(WS_POPUP, nullptr, L"ComboLBox")));
}
