// The two buttons at the side of a mouse, which lead back and forward: what a window, its parent, a hook and GetKeyState are told of them,
// and what DefWindowProc makes of them.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

static HWND g_top, g_child;

static LRESULT CALLBACK hook(int code, WPARAM w, LPARAM l) {
    auto& m = *reinterpret_cast<MSLLHOOKSTRUCT*>(l);
    if (code == HC_ACTION && w != WM_MOUSEMOVE) printf("hook: %llx, button %d\n", static_cast<unsigned long long>(w), HIWORD(m.mouseData));
    return CallNextHookEx(nullptr, code, w, l);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const char* who = h == g_child ? "child" : "parent";
    switch (m) {
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
        printf("%s: %x, button %d, keys %x, at %d,%d; state %d %d\n", who, m, GET_XBUTTON_WPARAM(w), GET_KEYSTATE_WPARAM(w), LOWORD(l), HIWORD(l),
               GetKeyState(VK_XBUTTON1) < 0, GetKeyState(VK_XBUTTON2) < 0);
        break;
    case WM_NCXBUTTONDOWN: case WM_NCXBUTTONUP:
        printf("%s: %x, button %d, part %d\n", who, m, GET_XBUTTON_WPARAM(w), GET_NCHITTEST_WPARAM(w));
        break;
    case WM_APPCOMMAND:
        printf("%s: command %d, device %x, keys %x, from the %s\n", who, GET_APPCOMMAND_LPARAM(l), GET_DEVICE_LPARAM(l), GET_KEYSTATE_LPARAM(l),
               reinterpret_cast<HWND>(w) == g_child ? "child" : "parent");
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

static void look() {
    MSG m;
    for (const DWORD end = GetTickCount() + 200; GetTickCount() < end; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

static void mouse(DWORD flags, DWORD data, LONG x = 0, LONG y = 0) {
    INPUT i{};
    i.mi.dwFlags = flags, i.mi.mouseData = data;
    if (flags & MOUSEEVENTF_ABSOLUTE) i.mi.dx = (x * 65536 + 32768) / GetSystemMetrics(SM_CXSCREEN), i.mi.dy = (y * 65536 + 32768) / GetSystemMetrics(SM_CYSCREEN);
    SendInput(1, &i, sizeof i);
    look();
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.lpszClassName = L"sidebuttons";
    RegisterClassW(&c);
    g_top = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_CAPTION, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
    g_child = CreateWindowW(c.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, g_top, nullptr, nullptr, nullptr);
    for (WORD which : {XBUTTON1, XBUTTON2})
        for (HWND h : {g_child, g_top}) printf("WM_XBUTTONUP by hand: %lld\n", static_cast<long long>(SendMessageW(h, WM_XBUTTONUP, MAKEWPARAM(0, which), 0)));
    printf("WM_NCXBUTTONUP by hand: %lld\n", static_cast<long long>(SendMessageW(g_top, WM_NCXBUTTONUP, MAKEWPARAM(HTCAPTION, XBUTTON1), 0)));
    if (argc > 1) return 0;  // where nobody is signed in

    printf("buttons: %d\n", GetSystemMetrics(SM_CMOUSEBUTTONS));
    ShowWindow(g_top, SW_SHOW);
    look();
    POINT p{20, 30};
    ClientToScreen(g_child, &p);
    mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0, p.x, p.y);
    mouse(MOUSEEVENTF_XDOWN, XBUTTON1);
    mouse(MOUSEEVENTF_XUP, XBUTTON1);
    HHOOK k = SetWindowsHookExW(WH_MOUSE_LL, hook, GetModuleHandleW(nullptr), 0);
    mouse(MOUSEEVENTF_XDOWN, XBUTTON2);
    mouse(MOUSEEVENTF_XUP, XBUTTON2);
    mouse(MOUSEEVENTF_XDOWN, XBUTTON2);  // twice
    mouse(MOUSEEVENTF_XUP, XBUTTON2);
    UnhookWindowsHookEx(k);
    RECT r;
    GetWindowRect(g_top, &r);
    mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0, r.left + 100, r.top + 12);
    mouse(MOUSEEVENTF_XDOWN, XBUTTON1);
    mouse(MOUSEEVENTF_XUP, XBUTTON1);
    return 0;
}
