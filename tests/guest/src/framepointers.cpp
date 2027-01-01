// The pointer over each part of a window, as DefWindowProc sets it at WM_SETCURSOR: the edges of a window that can be sized have the arrows that say so.
// The expected lines are what Windows 11 answers.
#define UNICODE
#include <windows.h>
#include <cstdio>

static const struct { LPCWSTR id; const char* name; } kNames[] = {
    {IDC_ARROW, "arrow"}, {IDC_CROSS, "cross"}, {IDC_HAND, "hand"}, {IDC_SIZENWSE, "nwse"}, {IDC_SIZENESW, "nesw"}, {IDC_SIZEWE, "we"}, {IDC_SIZENS, "ns"}};

static const char* now() {
    const HCURSOR h = GetCursor();
    for (auto& n : kNames)
        if (LoadCursorW(nullptr, n.id) == h) return n.name;
    return h ? "another" : "none";
}

static void ask(HWND w, HWND about, int hit, UINT message = WM_MOUSEMOVE) {
    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
    const LRESULT r = DefWindowProcW(w, WM_SETCURSOR, reinterpret_cast<WPARAM>(about), MAKELPARAM(hit, message));
    printf(" %s/%d", now(), static_cast<int>(r));
}

static HWND make(DWORD style, HWND parent = nullptr, LPCWSTR cls = L"PntHand") {
    return CreateWindowExW(0, cls, L"", style, 50, 50, 300, 200, parent, nullptr, nullptr, nullptr);
}

static void parts(const char* what, HWND w, HWND about, UINT message = WM_MOUSEMOVE) {
    printf("%s:", what);
    for (int hit = -2; hit <= 21; ++hit) ask(w, about, hit, message);
    printf("\n");
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW, c.lpszClassName = L"PntHand", c.hCursor = LoadCursorW(nullptr, IDC_HAND);
    RegisterClassW(&c);
    c.lpszClassName = L"PntBare", c.hCursor = nullptr;
    RegisterClassW(&c);
    HWND big = make(WS_OVERLAPPEDWINDOW), fixed = make(WS_CAPTION | WS_SYSMENU), bare = make(WS_OVERLAPPEDWINDOW, nullptr, L"PntBare");
    parts("can be sized", big, big);
    parts("no pointer of its class", bare, bare);
    parts("cannot be sized", fixed, fixed);
    parts("a button goes down", big, big, WM_LBUTTONDOWN);
    parts("no mouse message", big, big, 0);
    parts("about no window", big, nullptr);
    parts("about another that cannot", big, fixed);
    parts("about another that can", fixed, big);
    static const DWORD kKinds[] = {WS_OVERLAPPED, WS_POPUP, WS_CHILD}, kMore[] = {0, WS_SYSMENU, WS_CAPTION, WS_CAPTION | WS_SYSMENU, WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX};
    static const DWORD kStates[] = {0, WS_THICKFRAME, WS_MAXIMIZE, WS_MAXIMIZE | WS_THICKFRAME, WS_MINIMIZE, WS_MINIMIZE | WS_THICKFRAME};
    for (DWORD k : kKinds)
        for (DWORD m : kMore) {
            printf("%08lx:", k | m);
            for (DWORD s : kStates) {
                HWND w = make(k | m | s, k == WS_CHILD ? big : nullptr);
                ask(w, w, HTLEFT);
                DestroyWindow(w);
            }
            printf("\n");
        }
}
