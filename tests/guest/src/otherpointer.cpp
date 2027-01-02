// A window, and the arrow of the Mouse settings changed while the mouse is over it: for tests/android/pointer.c.
#include <windows.h>

static void choose(const wchar_t* file) {
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"Arrow", REG_EXPAND_SZ, file, (lstrlenW(file) + 1) * sizeof(wchar_t));
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
    const DWORD start = GetTickCount();
    while (GetTickCount() - start < 2000) {
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        Sleep(10);
    }
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.lpszClassName = L"other pointer";
    c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&c);
    CreateWindowW(c.lpszClassName, L"Other pointer", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 800, 600, nullptr, nullptr, nullptr, nullptr);
    choose(L"%SystemRoot%\\cursors\\aero_arrow.cur");  // what a new user has
    choose(L"%SystemRoot%\\cursors\\arrow_rl.cur");
    choose(L"%SystemRoot%\\cursors\\not there.cur");
    choose(L"%SystemRoot%\\cursors\\aero_arrow.cur");
}
