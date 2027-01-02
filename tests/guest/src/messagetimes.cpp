// The times that come with messages, hooks and events are GetTickCount's: programs subtract one from the other. With another clock
// the difference is as long as the phone has slept since it was started, so this finds something only on one that has.
#include <windows.h>

#include <cstdio>

namespace {

DWORD g_before;

void look(const char* what, DWORD time) {
    const bool right = static_cast<LONG>(time - g_before) >= -16 && static_cast<LONG>(GetTickCount() - time) >= 0;
    printf("%s: %s\n", what, right ? "GetTickCount's" : "another clock's");
}

void look_once(const char* what, DWORD time, bool& done) {
    if (!done) done = true, look(what, time);
}

LRESULT CALLBACK on_key(int code, WPARAM wp, LPARAM lp) {
    static bool done;
    if (code == HC_ACTION) look_once("keyboard hook", reinterpret_cast<KBDLLHOOKSTRUCT*>(lp)->time, done);
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK on_mouse(int code, WPARAM wp, LPARAM lp) {
    static bool done;
    if (code == HC_ACTION) look_once("mouse hook", reinterpret_cast<MSLLHOOKSTRUCT*>(lp)->time, done);
    return CallNextHookEx(nullptr, code, wp, lp);
}

void CALLBACK on_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD time) {
    static bool done;
    look_once("event", time, done);
}

void CALLBACK on_timer(HWND, UINT, UINT_PTR, DWORD time) {
    static bool done;
    look_once("timer's procedure", time, done);
}

// Looks at messages for some time, or until one like this comes.
bool wait(UINT message, MSG& m, DWORD ms = 1000) {
    for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(1))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (message && m.message == message) return true;
            DispatchMessageW(&m);
        }
    return false;
}

void expect(const char* what, UINT message) {
    MSG m;
    if (wait(message, m)) look(what, m.time);
    else printf("%s: did not come\n", what);
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"messagetimes";
    RegisterClassW(&c);
    MSG m;

    HWINEVENTHOOK events = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, on_event, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    g_before = GetTickCount();
    HWND w = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, nullptr, nullptr, c.hInstance, nullptr);
    wait(0, m, 300);
    UnhookWinEvent(events);

    g_before = GetTickCount();
    PostMessageW(w, WM_APP, 0, 0);
    expect("posted", WM_APP);
    look("GetMessageTime", GetMessageTime());
    g_before = GetTickCount();
    SetTimer(w, 1, 30, nullptr);
    expect("WM_TIMER", WM_TIMER);
    KillTimer(w, 1);
    g_before = GetTickCount();
    SetTimer(w, 2, 30, on_timer);
    wait(0, m, 150);
    KillTimer(w, 2);
    g_before = GetTickCount();
    InvalidateRect(w, nullptr, TRUE);
    expect("WM_PAINT", WM_PAINT);
    ValidateRect(w, nullptr);

    SetForegroundWindow(w);
    wait(0, m, 100);
    HHOOK keys = SetWindowsHookExW(WH_KEYBOARD_LL, on_key, c.hInstance, 0), mice = SetWindowsHookExW(WH_MOUSE_LL, on_mouse, c.hInstance, 0);
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = VK_F15;
    g_before = GetTickCount();
    SendInput(1, &in, sizeof in);
    expect("WM_KEYDOWN", WM_KEYDOWN);
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof in);
    wait(WM_KEYUP, m);
    POINT was;
    GetCursorPos(&was);
    in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    in.mi.dx = 200 * 65536 / GetSystemMetrics(SM_CXSCREEN) + 1;
    in.mi.dy = 180 * 65536 / GetSystemMetrics(SM_CYSCREEN) + 1;
    g_before = GetTickCount();
    SendInput(1, &in, sizeof in);
    expect("WM_MOUSEMOVE", WM_MOUSEMOVE);
    LASTINPUTINFO last{sizeof last};
    GetLastInputInfo(&last);
    look("GetLastInputInfo", last.dwTime);
    UnhookWindowsHookEx(keys);
    UnhookWindowsHookEx(mice);
    SetCursorPos(was.x, was.y);
    DestroyWindow(w);
    return 0;
}
