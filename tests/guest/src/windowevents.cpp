#include <windows.h>
#include <cstdio>

static HWND target;
static unsigned seen;
static void CALLBACK record(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) {
    if (target != hwnd || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (event == EVENT_OBJECT_SHOW) seen |= 1;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) seen |= 2;
    if (event == EVENT_OBJECT_HIDE) seen |= 4;
}

static unsigned drain() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    unsigned result = seen;
    seen = 0;
    return result;
}

int main() {
    target = CreateWindowW(L"STATIC", L"", WS_POPUP, 10, 10, 80, 80, nullptr, nullptr, nullptr, nullptr);
    auto hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr, record,
                                GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
    if (!target || !hook) return 1;
    ShowWindow(target, SW_SHOWNOACTIVATE);
    bool shown = drain() & 1;
    SetWindowPos(target, nullptr, 30, 20, 110, 90, SWP_NOACTIVATE | SWP_NOZORDER);
    bool moved = drain() == 2;
    SetWindowPos(target, nullptr, 30, 20, 110, 90, SWP_NOACTIVATE | SWP_NOZORDER);
    bool unchanged = drain() == 0;
    ShowWindow(target, SW_HIDE);
    bool hidden = drain() & 4;
    UnhookWinEvent(hook);
    DestroyWindow(target);
    std::printf("show: %d\nmove and resize: %d\nunchanged: %d\nhide: %d\n", shown, moved, unchanged, hidden);
    return shown && moved && unchanged && hidden ? 0 : 2;
}
