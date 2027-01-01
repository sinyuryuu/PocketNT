// What a window hears when it is shown, minimized, opened, hidden and destroyed, and when the mouse is captured: the lines are Windows'.
// A minimized window is asked before it is opened and can say no; who destroys a window that can be seen hides it first.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

static char g_log[2048];
static bool g_on, g_refuse;
static HWND g_a, g_b;

static const char* name(HWND h) { return !h ? "none" : h == g_a ? "a" : h == g_b ? "b" : "another"; }

static void add(const char* f, ...) {
    va_list v;
    va_start(v, f);
    size_t n = strlen(g_log);
    if (n) g_log[n++] = ' ';
    vsnprintf(g_log + n, sizeof g_log - n, f, v);
    va_end(v);
}

static void place(const char* what, const WINDOWPOS& p, bool numbers) {
    char at[64] = "";
    if (numbers) snprintf(at, sizeof at, " %d,%d %dx%d", p.x, p.y, p.cx, p.cy);
    add("%s(%s%s%s%s%s%s)", what, p.flags & SWP_NOSIZE ? "" : "size ", p.flags & SWP_NOMOVE ? "" : "move ", p.flags & SWP_SHOWWINDOW ? "show " : "",
        p.flags & SWP_HIDEWINDOW ? "hide " : "", p.flags & 0x8000 ? "state" : "-", at);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_on) switch (m) {
            case WM_WINDOWPOSCHANGING: {
                const WINDOWPOS& p = *reinterpret_cast<WINDOWPOS*>(l);
                place("changing", p, p.flags & SWP_NOSIZE && p.flags & SWP_NOMOVE);  // the others depend on the screen
                break;
            }
            case WM_WINDOWPOSCHANGED: place("changed", *reinterpret_cast<WINDOWPOS*>(l), false); break;
            case WM_CAPTURECHANGED: add("capture(%s to %s)", name(h), name(reinterpret_cast<HWND>(l))); break;
            case WM_SIZE: add("size(%d)", static_cast<int>(w)); break;
            case WM_SHOWWINDOW: add("show(%d)", static_cast<int>(w)); break;
            case WM_ENABLE: add("enable(%d)", static_cast<int>(w)); break;
            case WM_CANCELMODE: add("cancel"); break;
            case WM_PARENTNOTIFY: add("parent"); break;
            case WM_DESTROY: add("destroy"); break;
            case WM_NCDESTROY: add("ncdestroy"); break;
            case WM_QUERYOPEN:
                add("open?");
                if (g_refuse) return 0;
        }
    return DefWindowProcW(h, m, w, l);
}

template <typename F>
static void look(const char* what, F f) {
    g_log[0] = 0;
    g_on = true;
    f();
    g_on = false;
    printf("  %s: %s\n", what, g_log);
}

static HWND make(DWORD style, HWND parent = nullptr) {
    return CreateWindowExW(0, L"windowstates", L"w", style, 30, 40, 400, 300, parent, nullptr, nullptr, nullptr);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"windowstates";
    RegisterClassW(&c);
    const DWORD top = WS_OVERLAPPEDWINDOW | WS_VISIBLE, child = WS_CHILD | WS_VISIBLE, owned = WS_POPUP | WS_VISIBLE;
    const UINT stay = SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE;

    HWND h = make(top);
    auto show = [&](const char* what, int cmd) {
        look(what, [&] { ShowWindow(h, cmd); });
        printf("    %s\n", IsIconic(h) ? "minimized" : IsZoomed(h) ? "maximized" : "normal");
    };
    puts("shown");
    show("maximize", SW_MAXIMIZE), show("again", SW_MAXIMIZE), show("minimize", SW_MINIMIZE), show("again", SW_MINIMIZE);
    g_refuse = true;
    show("restore, refused", SW_RESTORE), show("maximize, refused", SW_MAXIMIZE), show("normal, refused", SW_SHOWNORMAL), show("show", SW_SHOW);
    g_refuse = false;
    show("restore", SW_RESTORE), show("restore", SW_RESTORE), show("again", SW_RESTORE), show("hide", SW_HIDE), show("minimize", SW_MINIMIZE), show("restore", SW_RESTORE);
    look("shown already", [&] { SetWindowPos(h, nullptr, 0, 0, 0, 0, stay | SWP_SHOWWINDOW); });
    look("hidden", [&] { SetWindowPos(h, nullptr, 0, 0, 0, 0, stay | SWP_HIDEWINDOW); });
    look("hidden already", [&] { SetWindowPos(h, nullptr, 0, 0, 0, 0, stay | SWP_HIDEWINDOW); });

    puts("destroyed");
    look("hidden", [&] { DestroyWindow(h); });
    h = make(top);
    look("shown", [&] { DestroyWindow(h); });
    h = make(top);
    HWND k = make(child, h);
    look("a child", [&] { DestroyWindow(k); });
    k = make(WS_CHILD, h);
    look("a hidden child", [&] { DestroyWindow(k); });
    make(child, h);
    look("with a child", [&] { DestroyWindow(h); });
    h = make(top);
    make(owned, h);
    look("with one that it owns", [&] { DestroyWindow(h); });
    h = make(WS_OVERLAPPEDWINDOW);
    k = make(child, h);
    look("a child of a hidden one", [&] { DestroyWindow(k); });
    DestroyWindow(h);

    puts("captured");
    g_a = make(top), g_b = make(child, g_a);
    auto take = [&](const char* what, HWND to) { look(what, [&] { SetCapture(to); }); };
    take("a", g_a), take("a again", g_a), take("b", g_b);
    look("released", [] { ReleaseCapture(); });
    look("again", [] { ReleaseCapture(); });
    SetCapture(g_b);
    look("hidden", [] { ShowWindow(g_b, SW_HIDE); });
    printf("    %s has it\n", name(GetCapture()));
    ShowWindow(g_b, SW_SHOW);
    SetCapture(g_b);
    look("disabled", [] { EnableWindow(g_b, FALSE); });
    printf("    %s has it\n", name(GetCapture()));
    EnableWindow(g_b, TRUE);
    SetCapture(g_b);
    look("destroyed", [] { DestroyWindow(g_b); });
    printf("    %s has it\n", name(GetCapture()));
}
