// A window cannot come to be inside itself, nor belong to itself: Windows refuses, and nothing has changed then.
#include <windows.h>
#include <stdio.h>

static HWND make(const wchar_t* name, DWORD style, HWND parent) {
    return CreateWindowExW(0, L"static", name, style, 10, 10, 200, 100, parent, nullptr, nullptr, nullptr);
}

static const wchar_t* name(HWND w) {
    static wchar_t s[4][32];
    static int i;
    wchar_t* t = s[i++ & 3];
    if (!w) return L"nobody";
    if (w == GetDesktopWindow()) return L"the desktop";
    GetWindowTextW(w, t, 32);
    return t;
}

static void put(HWND w, HWND into) {
    SetLastError(0);
    HWND old = SetParent(w, into);
    const DWORD e = GetLastError();
    printf("%ls into %ls: was in %ls, error %lu, now in %ls\n", name(w), name(into), name(old), e, name(GetAncestor(w, GA_PARENT)));
}

static void give(HWND w, HWND to) {
    SetLastError(0);
    HWND old = reinterpret_cast<HWND>(SetWindowLongPtrW(w, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(to)));
    const DWORD e = GetLastError();
    printf("%ls to %ls: was %ls's, error %lu, now %ls's\n", name(w), name(to), name(old), e, name(GetParent(w)));
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HWND a = make(L"A", WS_OVERLAPPEDWINDOW | WS_VISIBLE, nullptr), b = make(L"B", WS_POPUP | WS_VISIBLE, a), c = make(L"C", WS_POPUP | WS_VISIBLE, b);
    HWND one = make(L"one", WS_CHILD | WS_VISIBLE, a), two = make(L"two", WS_CHILD | WS_VISIBLE, one), other = make(L"other", WS_CHILD | WS_VISIBLE, a);
    put(one, one);
    put(one, two);
    put(a, two);
    put(two, other);
    put(other, one);
    give(a, a);
    give(a, c);
    give(a, two);
    give(c, a);
    give(two, one);  // for a child it is its parent
    give(one, two);
    // All of them still get about.
    SetWindowPos(c, HWND_TOP, 30, 30, 0, 0, SWP_NOSIZE);
    SetForegroundWindow(a);
    ShowWindow(a, SW_HIDE);
    ShowWindow(a, SW_SHOW);
    UpdateWindow(a);
    printf("destroyed: %d, left: %d %d %d\n", DestroyWindow(a), IsWindow(b), IsWindow(c), IsWindow(two));
}
