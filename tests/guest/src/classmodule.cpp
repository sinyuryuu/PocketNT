// A window class registered with an address inside a module is found with the module itself, as AnyDesk does it.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

int main() {
    const HINSTANCE module = GetModuleHandleW(nullptr), inside = reinterpret_cast<HINSTANCE>(reinterpret_cast<char*>(module) + 0x4000);
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = inside;
    c.lpszClassName = L"PntClassModule";
    printf("registered: %d\n", RegisterClassW(&c) != 0);
    for (HINSTANCE from : {inside, module}) {
        HWND w = CreateWindowW(c.lpszClassName, L"", WS_POPUP, 0, 0, 9, 9, nullptr, nullptr, from, nullptr);
        printf("window with %s: %d, error %lu\n", from == module ? "the module" : "the same address", w != nullptr, w ? 0 : GetLastError());
        if (w) DestroyWindow(w);
    }
    printf("unregistered: %d\n", UnregisterClassW(c.lpszClassName, inside));
}
