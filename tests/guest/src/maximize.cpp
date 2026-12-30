// SC_MAXIMIZE sent to a hidden window: it is shown, unless it has the style already, as Chrome's has before it is ready.
#include <windows.h>

#include <cstdio>

static const char* yes(bool b) { return b ? "yes" : "no"; }

static void maximize(DWORD style) {
    HWND w = CreateWindowExW(0, L"static", L"maximize", WS_OVERLAPPEDWINDOW | style, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    SendMessageW(w, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    printf("hidden%s, SC_MAXIMIZE: visible %s, maximized %s\n", style ? " and maximized" : "", yes(IsWindowVisible(w)), yes(IsZoomed(w)));
    DestroyWindow(w);
}

// Maximized without a caption a window covers the taskbar, and no longer once it has got one.
static void caption_later() {
    HWND w = CreateWindowExW(0, L"static", L"later", WS_POPUP | WS_SYSMENU, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    RECT r, like;
    ShowWindow(w, SW_MAXIMIZE);
    GetWindowRect(w, &r);
    printf("without a caption: %s\n", r.left == 0 && r.top == 0 && r.right == GetSystemMetrics(SM_CXSCREEN) && r.bottom == GetSystemMetrics(SM_CYSCREEN) ? "the whole screen" : "less");
    SetWindowLongW(w, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MAXIMIZE);
    SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    GetWindowRect(w, &r);
    HWND other = CreateWindowExW(0, L"static", L"other", WS_OVERLAPPEDWINDOW, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(other, SW_MAXIMIZE);
    GetWindowRect(other, &like);
    printf("with one since: %s\n", EqualRect(&r, &like) ? "as others" : "elsewhere");
    DestroyWindow(other);
    DestroyWindow(w);
}

// A program that draws its own frame has no caption, but is no popup and can be maximized: it stays above the taskbar.
static void own_frame() {
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) - 40}, before, r;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &before, 0);
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, 0);
    const DWORD styles[] = {WS_OVERLAPPED | WS_MINIMIZEBOX | WS_MAXIMIZEBOX, WS_OVERLAPPED, WS_POPUP | WS_MAXIMIZEBOX};
    for (DWORD style : styles) {
        HWND w = CreateWindowExW(0, L"static", L"own", style, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
        SetWindowLongW(w, GWL_STYLE, style);
        ShowWindow(w, SW_MAXIMIZE);
        GetWindowRect(w, &r);
        printf("style %08lx: %ld below the work area\n", style, r.bottom - work.bottom);
        DestroyWindow(w);
    }
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &before, 0);
}

// Made maximized, it fills the screen, also while it is hidden: who shows it later only says "show". And it knows where it was to be.
static void made(DWORD shown) {
    HWND w = CreateWindowExW(0, L"static", L"made", WS_OVERLAPPEDWINDOW | WS_MAXIMIZE | shown, 50, 60, 400, 300, nullptr, nullptr, nullptr, nullptr);
    HWND other = CreateWindowExW(0, L"static", L"other", WS_OVERLAPPEDWINDOW, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    RECT r, like;
    ShowWindow(other, SW_MAXIMIZE);
    GetWindowRect(other, &like);
    GetWindowRect(w, &r);
    const bool at_once = EqualRect(&r, &like);
    ShowWindow(w, SW_SHOW);
    GetWindowRect(w, &r);
    printf("made maximized%s: as others %s, when shown %s", shown ? " and visible" : "", yes(at_once), yes(EqualRect(&r, &like)));
    ShowWindow(w, SW_RESTORE);
    GetWindowRect(w, &r);
    printf(", restored to %ld,%ld %ldx%ld\n", r.left, r.top, r.right - r.left, r.bottom - r.top);
    DestroyWindow(other);
    DestroyWindow(w);
}

int main() {
    maximize(0);
    maximize(WS_MAXIMIZE);
    caption_later();
    own_frame();
    made(0);
    made(WS_VISIBLE);
}
