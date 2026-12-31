// A program with a question open, for scripts/test_app.sh: it writes to C:\Windows\Temp\dialogview.txt, twice a second, whether the
// dialog is inside its window. In a window of its own that is all that shows it.
#include <windows.h>

static void tell(HWND w) {
    HWND box = FindWindowW(nullptr, L"Question");
    if (!box) return;
    RECT in, r;
    GetClientRect(w, &in);
    MapWindowPoints(w, nullptr, reinterpret_cast<POINT*>(&in), 2);
    GetWindowRect(box, &r);
    char text[96];
    const int n = wsprintfA(text, "%s, %dx%d in %dx%d\n", r.left >= in.left && r.top >= in.top && r.right <= in.right && r.bottom <= in.bottom ? "seen" : "outside",
                            int(r.right - r.left), int(r.bottom - r.top), int(in.right - in.left), int(in.bottom - in.top));
    HANDLE f = CreateFileW(L"C:\\Windows\\Temp\\dialogview.txt", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD done;
    WriteFile(f, text, DWORD(n), &done, nullptr);
    CloseHandle(f);
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_APP: MessageBoxW(w, L"Is this seen?", L"Question", MB_OKCANCEL); return 0;
    case WM_TIMER: tell(w); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE i, HINSTANCE, LPSTR, int) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = i;
    c.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    c.lpszClassName = L"dialogview";
    RegisterClassW(&c);
    HWND w = CreateWindowExW(0, c.lpszClassName, L"Dialog", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, 0, CW_USEDEFAULT, 0, nullptr, nullptr, i, nullptr);
    SetTimer(w, 1, 500, nullptr);
    PostMessageW(w, WM_APP, 0, 0);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
}
