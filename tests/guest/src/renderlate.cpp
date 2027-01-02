// A program may offer a format and supply it only when somebody asks. Before its window goes it is asked for all that it still owes
// (WM_RENDERALLFORMATS), so that what was copied outlives the window. What it does not supply then is no longer in the clipboard.
// Nor can another window of its thread open the clipboard while one has it open: what is asked for would close it under that.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>

enum Answer { None, All, TextOnly, Lost, Goes, Walks, LeavesOpen };  // what a window does when it is asked for everything

static UINT g_own;     // a format of this program
static HWND g_other;   // a window that stays
static Answer g_answer;
static int g_asked, g_told;
static char g_order[128];
static bool g_busy;  // another thread or window has the clipboard, and keeps it

// Something else may look into the clipboard for a moment.
static bool open(HWND w) {
    for (int i = 0; !OpenClipboard(w); ++i, Sleep(20))
        if (g_busy || i == 50) return false;
    return true;
}

static void supply(UINT format, const wchar_t* text = L"late") {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 32);
    void* p = GlobalLock(g);
    memset(p, 0, 32);
    if (format == CF_UNICODETEXT) lstrcpyW(static_cast<wchar_t*>(p), text);
    else lstrcpyA(static_cast<char*>(p), "own, late");
    GlobalUnlock(g);
    SetClipboardData(format, g);
}

// All formats, one after another, as they are supplied or read meanwhile. One that is supplied keeps its place, and none is left out.
static void walk(void (*with)(UINT)) {
    printf("  one after another:");
    UINT f = 0;
    for (int i = 0; i < 20 && (f = EnumClipboardFormats(f)) != 0; ++i) {
        if (f == g_own) printf(" own");
        else printf(" %u", f);
        with(f);
    }
    printf("\n");
}

static void asked_for_all(HWND w) {
    ++g_asked;
    if (g_answer == None) return;
    if (g_answer == Lost) {  // another window takes the clipboard before this one answers
        open(g_other);
        EmptyClipboard();
        supply(CF_UNICODETEXT, L"new");
        CloseClipboard();
        return;
    }
    if (!open(w)) {
        if (g_answer != Goes) printf("  it cannot open the clipboard: error %lu\n", GetLastError());
        return;
    }
    printf("  still the owner: %d\n", GetClipboardOwner() == w);
    if (g_answer == Walks) {
        walk([](UINT f) { if (f == CF_UNICODETEXT || f == g_own) supply(f); });
    } else {
        supply(CF_UNICODETEXT);
        if (g_answer == All) supply(g_own);
    }
    if (g_answer != LeavesOpen) CloseClipboard();
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_RENDERFORMAT:
        supply(static_cast<UINT>(wp));
        return 0;
    case WM_RENDERALLFORMATS:
        lstrcatA(g_order, " WM_RENDERALLFORMATS");
        asked_for_all(w);
        return 0;
    case WM_DESTROYCLIPBOARD:
        if (g_answer == Goes && w != g_other) DestroyWindow(w);  // it was there for the clipboard only
        return 0;
    case WM_DESTROY:
        lstrcatA(g_order, GetClipboardOwner() == w ? " WM_DESTROY, as the owner," : " WM_DESTROY");
        break;
    case WM_NCDESTROY:
        lstrcatA(g_order, " WM_NCDESTROY");
        break;
    case WM_CLIPBOARDUPDATE:
        ++g_told;
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static HWND window(HWND parent = nullptr, DWORD style = WS_POPUP) {
    return CreateWindowExW(0, L"renderlate", L"", style, 0, 0, 9, 9, parent, nullptr, nullptr, nullptr);
}

static void pump() {
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

// w has both formats to give, or only its own one, but does not give them yet.
static void offer(HWND w, bool text = true) {
    open(w);
    EmptyClipboard();
    if (text) SetClipboardData(CF_UNICODETEXT, nullptr);
    SetClipboardData(g_own, nullptr);
    CloseClipboard();
    pump();
    g_asked = g_told = 0;
    g_order[0] = 0;
}

static void left(bool asked = true) {
    printf("  ");
    if (asked) printf("asked: %d times. ", g_asked);
    printf("There is");
    for (const UINT f : {1u, 7u, 13u, 16u})
        if (IsClipboardFormatAvailable(f)) printf(" %u", f);
    if (IsClipboardFormatAvailable(g_own)) printf(" own");
    printf(", %d in all\n", CountClipboardFormats());
    open(g_other);
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t* t = h ? static_cast<wchar_t*>(GlobalLock(h)) : L"none";
    printf("  the text: ");
    while (*t) putchar(static_cast<char>(*t++));
    if (h) GlobalUnlock(h);
    h = GetClipboardData(g_own);
    printf(", the own format: %s\n", h ? static_cast<char*>(GlobalLock(h)) : "none");
    if (h) GlobalUnlock(h);
    CloseClipboard();
    pump();
}

static DWORD WINAPI opens(void*) {
    const bool opened = open(nullptr);
    if (opened) CloseClipboard();
    return opened;
}
static void another_thread() {
    HANDLE t = CreateThread(nullptr, 0, opens, nullptr, 0, nullptr);
    DWORD opened = 9;
    if (WaitForSingleObject(t, 10000) == WAIT_OBJECT_0) GetExitCodeThread(t, &opened);
    printf("  another thread can open it: %lu\n", opened);
}

// It is open for the first, and the second wants it, in the same thread.
static void twice(const char* what, HWND first, HWND second, bool gone = false) {
    open(first);
    if (gone) DestroyWindow(first);
    const bool again = OpenClipboard(second);
    printf("  %s: %d, error %lu, closed %d", what, again, again ? 0 : GetLastError(), CloseClipboard() != 0);
    printf(" and once more %d\n", CloseClipboard() != 0);
}

static DWORD WINAPI ends_with_window(void*) {
    offer(window());
    return 0;
}

static HANDLE g_open, g_go;
static DWORD WINAPI keeps_it_open(void*) {
    open(nullptr);
    SetEvent(g_open);
    WaitForSingleObject(g_go, 10000);
    CloseClipboard();
    return 0;
}

int main(int n, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW k{};
    k.lpfnWndProc = proc;
    k.lpszClassName = L"renderlate";
    RegisterClassW(&k);
    g_own = RegisterClipboardFormatW(L"PocketNT renderlate");
    if (n > 1) {  // started by itself: it ends without destroying its window. If it is asked, it says so
        g_answer = All;
        offer(window());
        printf("  it has offered them\n");
        ExitProcess(0);
    }
    g_other = window();

    printf("it supplies everything\n");
    g_answer = All;
    HWND w = window();
    offer(w);
    DestroyWindow(w);
    printf("  the order:%s\n", g_order);
    printf("  an owner: %d\n", GetClipboardOwner() != nullptr);
    left();

    printf("only the text\n");
    g_answer = TextOnly;
    offer(w = window());
    DestroyWindow(w);
    left();

    printf("what it finds in the clipboard\n");
    g_answer = Walks;
    offer(w = window());
    DestroyWindow(w);
    left();

    printf("a text, and it had only offered its own format\n");
    g_answer = TextOnly;
    offer(w = window(), false);
    DestroyWindow(w);
    left();

    printf("nothing\n");
    g_answer = None;
    AddClipboardFormatListener(g_other);
    offer(w = window());
    DWORD before = GetClipboardSequenceNumber();
    DestroyWindow(w);
    const DWORD more = GetClipboardSequenceNumber() - before;
    for (int i = 0; i < 50 && !g_told; ++i, Sleep(20)) pump();
    printf("  the number: +%lu\n", more);
    printf("  a listener hears of it: %d\n", g_told != 0);
    RemoveClipboardFormatListener(g_other);
    left();

    printf("all was supplied before, and it is asked all the same\n");
    g_answer = All;
    offer(w = window());
    left();
    DestroyWindow(w);
    left();

    printf("another window has the clipboard\n");
    offer(w = window());
    offer(g_other);
    DestroyWindow(w);
    left();

    printf("another window takes it meanwhile\n");
    g_answer = Lost;
    offer(w = window());
    DestroyWindow(w);
    left();

    printf("a child goes with its parent\n");
    g_answer = All;
    w = window();
    offer(window(w, WS_CHILD));
    DestroyWindow(w);
    printf("  the order of both:%s\n", g_order);
    left();

    for (const HWND by : {g_other, HWND{}}) {
        printf(by ? "another window of the thread has the clipboard open\n" : "the thread has it open for no window\n");
        offer(w = window());
        open(by);
        g_busy = true;
        DestroyWindow(w);
        g_busy = false;
        printf("  that one goes on: %d", EmptyClipboard() != 0);
        supply(CF_UNICODETEXT, L"new");
        printf(" %d\n", CloseClipboard() != 0);
        left();
    }

    printf("a window goes when another one empties the clipboard\n");
    g_answer = Goes;
    offer(w = window());
    open(g_other);
    g_busy = true;
    printf("  that one goes on: %d", EmptyClipboard() != 0);
    g_busy = false;
    supply(CF_UNICODETEXT, L"new");
    printf(" %d\n", CloseClipboard() != 0);
    left(false);

    printf("a window goes with its owner\n");
    g_answer = All;
    w = window();
    offer(window(w));
    DestroyWindow(w);
    left();

    printf("another thread has the clipboard open\n");
    g_open = CreateEventW(nullptr, FALSE, FALSE, nullptr), g_go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    offer(w = window());
    HANDLE t = CreateThread(nullptr, 0, keeps_it_open, nullptr, 0, nullptr);
    WaitForSingleObject(g_open, 10000);
    g_busy = true;
    DestroyWindow(w);
    g_busy = false;
    SetEvent(g_go);
    WaitForSingleObject(t, 10000);
    left();

    printf("it leaves the clipboard open\n");
    g_answer = LeavesOpen;
    offer(w = window());
    DestroyWindow(w);
    another_thread();
    left();

    printf("the clipboard is open for a window that goes\n");
    g_answer = All;
    open(w = window());
    DestroyWindow(w);
    printf("  open for a window: %d\n", GetOpenClipboardWindow() != nullptr);
    another_thread();
    printf("  closed: %d\n", CloseClipboard() != 0);

    printf("a program reads what is late\n");
    offer(w = window());
    open(g_other);
    walk([](UINT f) { GetClipboardData(f); });
    CloseClipboard();
    DestroyWindow(w);

    printf("who may open it again in the same thread\n");
    w = window();
    twice("the same window", w, w);
    twice("another window", w, g_other);
    twice("a window, then none", w, nullptr);
    twice("none, then a window", nullptr, w);
    twice("none, then none", nullptr, nullptr);
    twice("a window that is gone, then another", w, g_other, true);
    twice("a window, then one that is gone", g_other, w);

    printf("its thread ends\n");
    t = CreateThread(nullptr, 0, ends_with_window, nullptr, 0, nullptr);
    WaitForSingleObject(t, 10000);
    left();

    printf("its process ends\n");
    wchar_t cmd[MAX_PATH + 8];
    GetModuleFileNameW(nullptr, cmd, MAX_PATH);
    lstrcatW(cmd, L" 2");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return printf("not started\n"), 1;
    printf("  ended: %d\n", WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0);
    left(false);
}
