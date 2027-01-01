// A program may copy by naming the formats only. It gives the data when somebody asks for it, or when its window goes.
#include <windows.h>
#include <cstdio>
#include <initializer_list>

static HWND g_owner, g_reader;
static int g_told;
static char g_asked[200];

static void give(UINT format) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 32);
    lstrcpyW(static_cast<wchar_t*>(GlobalLock(g)), L"given late");
    GlobalUnlock(g);
    if (!SetClipboardData(format, g)) lstrcatA(g_asked, " (not taken)");
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLIPBOARDUPDATE) ++g_told;
    if (m == WM_RENDERFORMAT) {
        wsprintfA(g_asked + lstrlenA(g_asked), " for %u", static_cast<UINT>(wp));
        give(static_cast<UINT>(wp));
        return 0;
    }
    if (m == WM_RENDERALLFORMATS) {
        lstrcatA(g_asked, " for all");
        if (OpenClipboard(w)) {
            if (GetClipboardOwner() == w) give(CF_UNICODETEXT);
            CloseClipboard();
        }
        return 0;
    }
    if (m == WM_DESTROY && w == g_owner) lstrcatA(g_asked, ", then WM_DESTROY");
    return DefWindowProcW(w, m, wp, lp);
}

static HWND window() { return CreateWindowW(L"copylate", L"", WS_OVERLAPPED, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr); }

// The program that copies: 1 copies, 2 destroys its window, 3 ends its thread.
static DWORD WINAPI owner(void*) {
    g_owner = window();
    for (MSG m; GetMessageW(&m, nullptr, 0, 0);) {
        if (m.message == WM_APP) {
            OpenClipboard(g_owner);
            EmptyClipboard();
            for (UINT f : {static_cast<UINT>(CF_UNICODETEXT), 777u}) SetClipboardData(f, nullptr);
            CloseClipboard();
        }
        if (m.message == WM_APP + 1) DestroyWindow(g_owner), g_owner = window();
        if (m.message == WM_APP + 2) return 0;
        DispatchMessageW(&m);
    }
    return 0;
}

static void pump(HANDLE until = nullptr) {
    for (int i = 0; i < 30 && (!until || i < 1); ++i) {
        if (until) WaitForSingleObject(until, 5000);
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        if (!until) Sleep(5);
    }
}

static void say(const char* what) {
    pump();
    printf("%s: asked%s, told of %s\n", what, g_asked[0] ? g_asked : " for nothing", g_told ? "a change" : "none");
    g_asked[0] = 0, g_told = 0;
}

static void read(UINT format) {
    const DWORD before = GetClipboardSequenceNumber();
    wchar_t text[32] = L"nothing";
    if (!OpenClipboard(g_reader)) printf("not opened\n");
    if (HANDLE h = GetClipboardData(format)) lstrcpynW(text, static_cast<wchar_t*>(GlobalLock(h)), 32), GlobalUnlock(h);
    CloseClipboard();
    printf("%u has: %ls. The number is %s\n", format, text, GetClipboardSequenceNumber() == before ? "the same" : "another");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW k{};
    k.lpfnWndProc = proc;
    k.lpszClassName = L"copylate";
    RegisterClassW(&k);
    g_reader = window();
    AddClipboardFormatListener(g_reader);
    DWORD id;
    HANDLE thread = CreateThread(nullptr, 0, owner, nullptr, 0, &id);
    while (!g_owner) Sleep(5);
    pump();
    g_told = 0;

    PostThreadMessageW(id, WM_APP, 0, 0);
    pump();
    g_asked[0] = 0;  // where there is a desktop that somebody sees, its text is asked for at once
    say("copied");
    read(777);
    say("read");
    read(777);
    say("read again");

    PostThreadMessageW(id, WM_APP, 0, 0);
    pump();
    g_asked[0] = 0, g_told = 0;
    PostThreadMessageW(id, WM_APP + 1, 0, 0);
    say("the window goes");
    printf("text %d, 777 %d\n", IsClipboardFormatAvailable(CF_UNICODETEXT), IsClipboardFormatAvailable(777));
    read(CF_UNICODETEXT);

    PostThreadMessageW(id, WM_APP, 0, 0);
    pump();
    g_asked[0] = 0, g_told = 0;
    PostThreadMessageW(id, WM_APP + 2, 0, 0);
    WaitForSingleObject(thread, 5000);
    say("the thread ends");
    printf("777 %d\n", IsClipboardFormatAvailable(777));
}
