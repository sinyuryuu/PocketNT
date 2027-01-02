// What belongs to a window that is always on top is on top, too: else a menu or a dialog of such a program would be behind it.
#include <windows.h>

#include <cstdio>

constexpr UINT kStay = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE, kShow = SWP_SHOWWINDOW | SWP_NOACTIVATE;

static HWND make(HWND owner, DWORD ex = 0, DWORD style = WS_POPUP) {
    return CreateWindowExW(ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", style, 100, 100, 60, 40, owner, nullptr, nullptr, nullptr);
}

static bool above(HWND a, HWND b) {
    for (HWND w = a; w; w = GetWindow(w, GW_HWNDNEXT))
        if (w == b) return true;
    return false;
}

static void tell(const char* what, HWND w, HWND owner) {
    printf("%s: %s, %s its owner\n", what, GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST ? "on top" : "not on top", above(w, owner) ? "above" : "below");
}

int main() {
    HWND owner = make(nullptr), before = make(owner);
    ShowWindow(owner, SW_SHOWNOACTIVATE);
    ShowWindow(before, SW_SHOWNOACTIVATE);
    SetWindowPos(owner, HWND_TOPMOST, 0, 0, 0, 0, kStay);
    tell("there before the owner went on top", before, owner);
    HWND made = make(owner);
    tell("made after that", made, owner);
    ShowWindow(made, SW_SHOWNOACTIVATE);
    tell("and shown", made, owner);
    HWND placed = make(owner);
    SetWindowPos(placed, HWND_TOP, 110, 110, 50, 50, kShow);
    tell("put in front", placed, owner);
    HWND shown = make(owner);
    SetWindowPos(shown, nullptr, 110, 110, 50, 50, kShow | SWP_NOZORDER);
    tell("shown where it is", shown, owner);
    HWND visible = make(owner, 0, WS_POPUP | WS_VISIBLE);
    tell("made visible", visible, owner);
    HWND deep = make(placed);
    ShowWindow(deep, SW_SHOWNOACTIVATE);
    tell("what belongs to one of them", deep, placed);
    HWND late = make(nullptr);
    SetWindowLongPtrW(late, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    ShowWindow(late, SW_SHOWNOACTIVATE);
    tell("given to the owner later", late, owner);
    SetWindowPos(owner, HWND_NOTOPMOST, 0, 0, 0, 0, kStay);
    printf("the owner is not on top any more\n");
    tell("there before", before, owner);
    tell("made after that", made, owner);
    SetWindowPos(made, HWND_TOPMOST, 0, 0, 0, 0, kStay);
    tell("put on top by itself", made, owner);
    printf("the owner: %s\n", GetWindowLongW(owner, GWL_EXSTYLE) & WS_EX_TOPMOST ? "on top" : "not on top");
}
