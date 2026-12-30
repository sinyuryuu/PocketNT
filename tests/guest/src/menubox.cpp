// A message box opens while a menu is open, as from a timer of the program: the menu goes when the box comes (WM_CANCELMODE).
#include <windows.h>

#include <cstdio>

static bool popup_seen() {
    HWND popup = FindWindowW(L"#32768", nullptr);
    return popup && IsWindowVisible(popup);
}

// Looks at the box when it is there, then clicks its button.
static DWORD WINAPI look(void *) {
    HWND box = nullptr;
    for (int i = 0; i < 100 && !(box && IsWindowVisible(box)); ++i) Sleep(50), box = FindWindowW(L"#32770", L"menubox");
    Sleep(200);
    printf("with the box: box %d, menu %d\n", box && IsWindowVisible(box), popup_seen());
    LOGFONTW font{};
    NONCLIENTMETRICSW wanted{sizeof wanted};
    GetObjectW(reinterpret_cast<HFONT>(SendMessageW(box, WM_GETFONT, 0, 0)), sizeof font, &font);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof wanted, &wanted, 0);
    printf("its font: %ls, %s\n", font.lfFaceName, font.lfHeight == wanted.lfMessageFont.lfHeight ? "as large as it should be" : "of another size");
    PostMessageW(FindWindowExW(box, nullptr, L"Button", nullptr), BM_CLICK, 0, 0);
    return 0;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) {
        KillTimer(h, w);
        printf("before the box: menu %d\n", popup_seen());
        HANDLE looks = CreateThread(nullptr, 0, look, nullptr, 0, nullptr);
        printf("answer %d\n", MessageBoxW(h, L"While a menu is open", L"menubox", MB_OK));
        WaitForSingleObject(looks, 5000);
        CloseHandle(looks);
    }
    return DefWindowProcW(h, m, w, l);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc, cls.lpszClassName = L"menubox";
    RegisterClassW(&cls);
    HMENU bar = CreateMenu(), file = CreatePopupMenu();
    AppendMenuW(file, 0, 1, L"One");
    AppendMenuW(file, 0, 2, L"Two");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
    HWND w = CreateWindowExW(0, L"menubox", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, nullptr, bar, nullptr, nullptr);
    SetForegroundWindow(w);

    SetTimer(w, 1, 300, nullptr);
    printf("chosen %d\n", TrackPopupMenu(file, TPM_RETURNCMD, 100, 100, 0, w, nullptr));
    SetTimer(w, 1, 300, nullptr);
    SendMessageW(w, WM_SYSCOMMAND, SC_KEYMENU, 'F');  // from the menu bar
}
