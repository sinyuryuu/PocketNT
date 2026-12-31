// Layered children of a window without a bitmap of its own: each has its own picture, and they lie on each other in their order.
// The desktop is made like that since Windows 11 24H2, and programs with moving wallpapers put their window below the icons.
#include <windows.h>
#include <stdio.h>

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m != WM_PAINT) return DefWindowProcW(w, m, a, b);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(w, &p);
    RECT r;
    GetClientRect(w, &r);
    HBRUSH all = CreateSolidBrush(static_cast<COLORREF>(GetWindowLongPtrW(w, GWLP_USERDATA)));
    FillRect(dc, &r, all);
    DeleteObject(all);
    if (GetWindowLongPtrW(w, GWLP_ID) == 2) {  // the icons: one green square, the rest is let through
        RECT icon{10, 10, 40, 40};
        HBRUSH green = CreateSolidBrush(RGB(0, 200, 0));
        FillRect(dc, &icon, green);
        DeleteObject(green);
    }
    EndPaint(w, &p);
    return 0;
}

static HWND make(DWORD ex, DWORD style, HWND parent, int id, COLORREF colour) {
    HWND w = CreateWindowExW(ex, L"Layers", nullptr, style, parent ? 0 : 100, parent ? 0 : 100, 200, 100, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SetWindowLongPtrW(w, GWLP_USERDATA, static_cast<LONG_PTR>(colour));
    return w;
}

static void look(const char* what) {
    MSG m;
    for (int i = 0; i < 25; ++i, Sleep(20))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr);
    printf("%s: at the icon %06lx, beside it %06lx\n", what, GetPixel(screen, 120, 120), GetPixel(screen, 250, 150));
    ReleaseDC(nullptr, screen);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"Layers";
    RegisterClassW(&c);
    HWND below = make(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, WS_POPUP, nullptr, 0, RGB(0, 0, 0));
    HWND top = make(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, WS_POPUP, nullptr, 0, RGB(0, 0, 0));
    HWND icons = make(WS_EX_LAYERED, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, top, 2, RGB(255, 0, 255));
    SetLayeredWindowAttributes(icons, RGB(255, 0, 255), 255, LWA_COLORKEY | LWA_ALPHA);
    ShowWindow(below, SW_SHOWNA);
    ShowWindow(top, SW_SHOWNA);
    look("icons alone");
    HWND wall = make(WS_EX_LAYERED, WS_CHILD | WS_CLIPSIBLINGS, top, 1, RGB(0, 0, 220));
    SetLayeredWindowAttributes(wall, 0, 255, LWA_ALPHA);
    SetWindowPos(wall, icons, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    look("a wallpaper below them");
    SetWindowPos(wall, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    look("above them");
    SetWindowPos(wall, icons, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    look("below them again");
    DestroyWindow(wall);
    look("gone");

    // What a program draws into the window itself nobody sees, but the program can read it.
    HDC dc = GetDC(top);
    HBRUSH red = CreateSolidBrush(RGB(200, 0, 0)), black = CreateSolidBrush(0);
    RECT part{20, 20, 180, 80}, strip{0, 40, 200, 60}, all{0, 0, 200, 100}, dot{90, 45, 110, 55};
    FillRect(dc, &part, red);
    FillRect(dc, &strip, black);
    printf("red with a black strip: %06lx %06lx %06lx %06lx\n", GetPixel(dc, 100, 39), GetPixel(dc, 100, 40), GetPixel(dc, 100, 59), GetPixel(dc, 100, 60));
    FillRect(dc, &all, black);
    FillRect(dc, &dot, red);
    printf("black with a red dot: %06lx %06lx %06lx\n", GetPixel(dc, 100, 30), GetPixel(dc, 100, 50), GetPixel(dc, 100, 60));
    ReleaseDC(top, dc);
    look("and on the screen");
}
