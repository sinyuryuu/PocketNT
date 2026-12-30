// Windows within a window, made in each of the ways there are, by an ANSI program as those of Visual Basic 6 are.
#include <windows.h>

#include <cstdio>

static HWND client;
static LPARAM given;

static LRESULT CALLBACK frame(HWND w, UINT m, WPARAM a, LPARAM b) { return DefFrameProcA(w, client, m, a, b); }

static LRESULT CALLBACK child(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTA*>(b);
        given = static_cast<MDICREATESTRUCTA*>(create->lpCreateParams)->lParam;
    }
    return DefMDIChildProcA(w, m, a, b);
}

// A client window of the program's own gets the message as it was sent.
static WNDPROC before;
static LRESULT CALLBACK watch(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_MDICREATE) {
        auto* mdi = reinterpret_cast<MDICREATESTRUCTA*>(b);
        printf("(asked for %s of class %s at %d,%d, %ld) ", mdi->szTitle, mdi->szClass, mdi->x, mdi->y, static_cast<long>(mdi->lParam));
    }
    return CallWindowProcA(before, w, m, a, b);
}

static void show(const char* how, HWND w) {
    char text[80] = "";
    RECT r{};
    if (w) GetWindowTextA(w, text, sizeof text), GetWindowRect(w, &r);
    printf("%s: %s, \"%s\", given %ld, %ldx%ld, %s\n", how, w ? "made" : "not made", text, static_cast<long>(given), r.right - r.left, r.bottom - r.top,
           w && reinterpret_cast<HWND>(SendMessageA(client, WM_MDIGETACTIVE, 0, 0)) == w ? "active" : "not active");
    given = 0;
}

int main() {
    HINSTANCE me = GetModuleHandleA(nullptr);
    WNDCLASSA f{0, frame, 0, 0, me, nullptr, nullptr, nullptr, nullptr, "Frame"}, c{0, child, 0, 0, me, nullptr, nullptr, nullptr, nullptr, "Child"};
    RegisterClassA(&f), RegisterClassA(&c);
    HWND top = CreateWindowExA(0, "Frame", "frame", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE, 0, 0, 800, 600, nullptr, nullptr, me, nullptr);
    CLIENTCREATESTRUCT how{nullptr, 1000};
    client = CreateWindowExA(0, "MDICLIENT", nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_VISIBLE, 0, 0, 780, 560, top, nullptr, me, &how);
    show("CreateWindowEx", CreateWindowExA(WS_EX_MDICHILD, "Child", "one", WS_VISIBLE | WS_CHILD | WS_OVERLAPPEDWINDOW, 0, 0, 300, 200, client, nullptr, me, reinterpret_cast<void*>(11)));
    MDICREATESTRUCTA m{"Child", "two", me, 20, 20, 320, 210, 0, 12};
    show("WM_MDICREATE", reinterpret_cast<HWND>(SendMessageA(client, WM_MDICREATE, 0, reinterpret_cast<LPARAM>(&m))));
    MDICREATESTRUCTW wide{L"Child", L"three", me, 20, 20, 330, 220, 0, 13};
    show("the same in Unicode", reinterpret_cast<HWND>(SendMessageW(client, WM_MDICREATE, 0, reinterpret_cast<LPARAM>(&wide))));
    before = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(client, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(watch)));
    wide.szTitle = L"four", wide.lParam = 14;
    show("Unicode to an ANSI procedure", reinterpret_cast<HWND>(SendMessageW(client, WM_MDICREATE, 0, reinterpret_cast<LPARAM>(&wide))));
    show("CreateMDIWindow", CreateMDIWindowA("Child", "five", 0, 0, 0, 340, 230, client, me, 15));
}
