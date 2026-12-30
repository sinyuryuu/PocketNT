// The scroll bars of a window that has the visual style: uxtheme and the common controls track the mouse there and draw the bars. What
// they tell the program for each part that is pressed, and whether the thumb is drawn where the position is, also when that
// position is set while they draw.
#include <windows.h>

#include <uxtheme.h>
#include <winternl.h>

#include <cstdio>
#include <string>

extern "C" NTSTATUS NTAPI NtOpenSection(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*);

static std::string g_got, g_last;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_VSCROLL || m == WM_HSCROLL) {
        static const char* const kNames[] = {"line up", "line down", "page up", "page down", "put", "track", "top", "bottom", "end"};
        const std::string now = kNames[LOWORD(wp) % 9];
        if (now != g_last) g_got += (g_got.empty() ? "" : ", ") + now;  // how often it repeats depends on the time
        g_last = now;
        const int bar = m == WM_VSCROLL ? SB_VERT : SB_HORZ;
        SCROLLINFO s{sizeof s, SIF_ALL};
        GetScrollInfo(w, bar, &s);
        switch (LOWORD(wp)) {
        case SB_LINEUP: s.nPos -= 10; break;
        case SB_LINEDOWN: s.nPos += 10; break;
        case SB_PAGEDOWN: s.nPos += 20; break;
        case SB_THUMBTRACK: s.nPos = s.nTrackPos; break;
        default: return 0;
        }
        s.fMask = SIF_POS;
        SetScrollInfo(w, bar, &s, TRUE);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void pump(int ms) {
    for (const DWORD end = GetTickCount() + ms; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

// The window's thread tracks meanwhile.
static DWORD WINAPI hand(void* p) {
    const POINT* a = static_cast<POINT*>(p);
    SetCursorPos(a[0].x, a[0].y);
    Sleep(50);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    Sleep(100);
    for (int i = 1; i <= 5; ++i, Sleep(30)) SetCursorPos(a[0].x + (a[1].x - a[0].x) * i / 5, a[0].y + (a[1].y - a[0].y) * i / 5);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    return 0;
}

static SCROLLBARINFO bar(HWND w, LONG which) {
    SCROLLBARINFO b{sizeof b};
    GetScrollBarInfo(w, which, &b);
    return b;
}

// The thumb is darker than what it moves on; both are taken from the bar itself.
static bool drawn_right(HWND w, LONG which) {
    const SCROLLBARINFO b = bar(w, which);
    const RECT& r = b.rcScrollBar;
    const bool down = which == OBJID_VSCROLL;
    const int length = down ? r.bottom - r.top : r.right - r.left, arrow = b.dxyLineButton;
    RECT o;
    GetWindowRect(w, &o);
    HDC dc = GetWindowDC(w);
    auto at = [&](int i) {
        return down ? GetPixel(dc, (r.left + r.right) / 2 - o.left, r.top + i - o.top) : GetPixel(dc, r.left + i - o.left, (r.top + r.bottom) / 2 - o.top);
    };
    const COLORREF thumb = at((b.xyThumbTop + b.xyThumbBottom) / 2);
    bool right = true;
    for (int i = arrow + 2; i < length - arrow - 2; ++i) {
        if (i >= b.xyThumbTop - 3 && i < b.xyThumbTop + 3) continue;
        if (i >= b.xyThumbBottom - 3 && i < b.xyThumbBottom + 3) continue;
        right = right && (at(i) == thumb) == (i >= b.xyThumbTop && i < b.xyThumbBottom);
    }
    ReleaseDC(w, dc);
    return right;
}

static void press(HWND w, const char* what, LONG which, int from, int by) {
    const SCROLLBARINFO b = bar(w, which);
    const RECT& r = b.rcScrollBar;
    const bool down = which == OBJID_VSCROLL;
    const int length = down ? r.bottom - r.top : r.right - r.left;
    if (from < 0) from += length;
    if (!from) from = (b.xyThumbTop + b.xyThumbBottom) / 2;
    POINT a[2];
    a[0] = down ? POINT{(r.left + r.right) / 2, r.top + from} : POINT{r.left + from, (r.top + r.bottom) / 2};
    a[1] = down ? POINT{a[0].x, a[0].y + by} : POINT{a[0].x + by, a[0].y};
    g_got.clear(), g_last.clear();
    HANDLE t = CreateThread(nullptr, 0, hand, a, 0, nullptr);
    pump(500);
    WaitForSingleObject(t, 5000);
    pump(50);
    SetCursorPos(10, 10);  // a bar with the pointer on it has other colours
    pump(300);
    printf("%s: %s; the thumb is drawn %s\n", what, g_got.empty() ? "nothing" : g_got.c_str(), drawn_right(w, which) ? "right" : "in another place");
}

int main() {
    // The style is loaded for the first program that has windows, or that looks for it.
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\Sessions\\1\\Windows\\ThemeSection");
    OBJECT_ATTRIBUTES oa{sizeof oa};
    oa.ObjectName = &name;
    HANDLE section = nullptr;
    NtOpenSection(&section, SECTION_MAP_READ, &oa);

    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"themedbars";
    c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&c);
    HWND w = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_HSCROLL, 100, 100, 500, 400, nullptr, nullptr,
                             nullptr, nullptr);
    SCROLLINFO s{sizeof s, SIF_ALL, 0, 99, 20, 30};
    SetScrollInfo(w, SB_VERT, &s, FALSE);
    SetScrollInfo(w, SB_HORZ, &s, FALSE);
    ShowWindow(w, SW_SHOW);
    pump(300);
    printf("the style is there: %d\n", IsThemeActive());
    press(w, "the arrow down", OBJID_VSCROLL, -8, 0);
    press(w, "the arrow up", OBJID_VSCROLL, 8, 0);
    press(w, "below the thumb", OBJID_VSCROLL, -30, 0);
    press(w, "the thumb", OBJID_VSCROLL, 0, 40);
    press(w, "the arrow to the right", OBJID_HSCROLL, -8, 0);
    press(w, "the thumb across", OBJID_HSCROLL, 0, 40);
    s.fMask = SIF_POS;
    s.nPos = 0;
    SetScrollInfo(w, SB_VERT, &s, TRUE);
    pump(100);
    printf("set to the start: the thumb is drawn %s\n", drawn_right(w, OBJID_VSCROLL) ? "right" : "in another place");
    DestroyWindow(w);
}
