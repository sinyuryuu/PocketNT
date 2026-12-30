// What programs that scroll by themselves ask of a window's scroll bars; and the list of a window's properties.
#include <windows.h>
#include <stdio.h>

static void show(const char* what, HWND w, int bar) {
    SCROLLINFO i{sizeof i, SIF_ALL};
    const BOOL ok = GetScrollInfo(w, bar, &i);
    int from = -1, to = -1;
    GetScrollRange(w, bar, &from, &to);
    printf("%s: %d, %d..%d, page %u, at %d; %d..%d, at %d\n", what, ok, i.nMin, i.nMax, i.nPage, i.nPos, from, to, GetScrollPos(w, bar));
}

static BOOL CALLBACK each(HWND, LPWSTR name, HANDLE value, ULONG_PTR) {
    if (reinterpret_cast<ULONG_PTR>(name) >= 0x10000 && !wcsncmp(name, L"Pnt", 3)) printf("property %ls: %d\n", name, static_cast<int>(reinterpret_cast<LONG_PTR>(value)));
    return TRUE;
}

int main() {
    WNDCLASSW k{};
    k.lpfnWndProc = DefWindowProcW, k.lpszClassName = L"PntScrolls";
    RegisterClassW(&k);
    HWND w = CreateWindowExW(0, k.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 0, 0, 500, 400, 0, 0, 0, 0);
    HWND bars = CreateWindowExW(0, k.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL, 0, 0, 200, 200, w, 0, 0, 0);
    HWND none = CreateWindowExW(0, k.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 200, 0, 200, 200, w, 0, 0, 0);
    show("at first", bars, SB_VERT);
    show("without bars", none, SB_VERT);
    SCROLLINFO i{sizeof i, SIF_ALL, 0, 100, 10, 30};
    printf("set: %d\n", SetScrollInfo(bars, SB_VERT, &i, TRUE));
    show("down", bars, SB_VERT);
    show("across", bars, SB_HORZ);
    printf("moved from %d", SetScrollPos(bars, SB_VERT, 45, TRUE));
    printf(" to %d\n", GetScrollPos(bars, SB_VERT));
    i.nPos = 99;
    printf("no further than %d\n", SetScrollInfo(bars, SB_VERT, &i, TRUE));
    HWND list = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL, 0, 200, 200, 200, w, 0, 0, 0);
    SendMessageW(list, LB_SETITEMHEIGHT, 0, 20);
    for (int n = 0; n < 40; ++n) SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"entry"));
    SendMessageW(list, LB_SETTOPINDEX, 20, 0);
    show("a list", list, SB_VERT);
    SendMessageW(list, WM_VSCROLL, SB_LINEDOWN, 0);
    show("a line on", list, SB_VERT);
    SetPropW(w, L"PntOne", reinterpret_cast<HANDLE>(1));
    SetPropW(w, L"PntTwo", reinterpret_cast<HANDLE>(2));
    printf("properties listed: %d\n", EnumPropsExW(w, each, 0));
    return 0;
}
