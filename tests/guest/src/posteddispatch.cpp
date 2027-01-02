// Posted dispatch notification: processing at removal is distinct from scheduled idle.
#include <windows.h>
#include <stdio.h>

static unsigned calls, ordinary, nulls, action, nested, failed;
static WPARAM last_wp;
static LPARAM last_lp;
static DWORD last_send;
constexpr UINT kNotify = 0x60;
constexpr WPARAM kMarker = 0x80000000u;
constexpr WPARAM kPayload = static_cast<WPARAM>(0x11223344123456ull);
constexpr LPARAM kOther = 0x1020;
static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kNotify) {
        ++calls;
        last_wp = wp;
        last_lp = lp;
        last_send = InSendMessageEx(nullptr);
        if (action == 1) {
            PostMessageW(w, WM_APP, 0, 0);
            MSG nested_msg{};
            nested = PeekMessageW(&nested_msg, w, WM_APP, WM_APP, PM_REMOVE) && nested_msg.message == WM_APP;
        }
        if (action == 2) DestroyWindow(w);
        return 77;
    }
    if (msg == WM_APP) { ++ordinary; return 42; }
    if (msg == WM_NULL) { ++nulls; return 33; }
    return DefWindowProcW(w, msg, wp, lp);
}
static void check(const char* label, bool ok) {
    printf("%s: %d\n", label, ok);
    failed += !ok;
}
static HWND make() {
    return CreateWindowW(L"PocketNTPostedDispatchTest", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                         GetModuleHandleW(nullptr), nullptr);
}
int main() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = proc;
    cls.lpszClassName = L"PocketNTPostedDispatchTest";
    if (!RegisterClassW(&cls)) return 1;
    HWND w = make(), other = make();
    if (!w || !other) return 2;
    MSG m{};
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    auto matches = [&](WPARAM expected) {
        return m.hwnd == w && m.message == kNotify && m.wParam == expected && m.lParam == kOther;
    };

    if (!PostMessageW(w, kNotify, kPayload, kOther)) return 3;
    check("other hwnd filter", !PeekMessageW(&m, other, 0, 0, PM_REMOVE) && calls == 0);
    check("other message filter", !PeekMessageW(&m, w, WM_APP, WM_APP, PM_REMOVE) && calls == 0);
    check("no-remove", PeekMessageW(&m, w, kNotify, kNotify, PM_NOREMOVE) && matches(kPayload) && calls == 0);
    check("remove and callback", PeekMessageW(&m, w, kNotify, kNotify, PM_REMOVE) && matches(kPayload | kMarker) &&
                                 calls == 1 && last_wp == kPayload && last_lp == kOther && last_send == 0);
    check("marked DispatchMessage reaches window", DispatchMessageW(&m) == 77 && calls == 2 && last_wp == (kPayload | kMarker));

    if (!PostMessageW(w, WM_APP, 0, 0)) return 4;
    check("ordinary posted not dispatched early", PeekMessageW(&m, w, WM_APP, WM_APP, PM_REMOVE) &&
                                                  m.message == WM_APP && ordinary == 0);
    check("ordinary DispatchMessage", DispatchMessageW(&m) == 42 && ordinary == 1);
    const unsigned nulls_before = nulls;
    if (!PostMessageW(w, WM_NULL, 0, 0)) return 5;
    check("WM_NULL not dispatched early", PeekMessageW(&m, w, 0, 0, PM_REMOVE) &&
                                         m.message == WM_NULL && nulls == nulls_before);
    check("WM_NULL DispatchMessage", DispatchMessageW(&m) == 33 && nulls == nulls_before + 1);

    calls = 0;
    if (!PostMessageW(w, kNotify, kPayload | kMarker, kOther)) return 6;
    check("posted marker preserved", PeekMessageW(&m, w, kNotify, kNotify, PM_REMOVE) && matches(kPayload | kMarker) &&
                                    calls == 1 && last_wp == (kPayload | kMarker));
    check("already marked DispatchMessage", DispatchMessageW(&m) == 77 && calls == 2);

    calls = 0;
    if (!PostMessageW(w, kNotify, kPayload, kOther)) return 7;
    check("GetMessage callback", GetMessageW(&m, w, kNotify, kNotify) == 1 && matches(kPayload | kMarker) &&
                                 calls == 1 && last_wp == kPayload);
    check("GetMessage DispatchMessage", DispatchMessageW(&m) == 77 && calls == 2);

    calls = 0;
    action = 1;
    if (!PostMessageW(w, kNotify, kPayload, kOther)) return 8;
    check("reentrant callback", PeekMessageW(&m, w, kNotify, kNotify, PM_REMOVE) && matches(kPayload | kMarker) &&
                                calls == 1 && nested == 1);
    action = 0;

    calls = 0;
    if (!PostThreadMessageW(GetCurrentThreadId(), kNotify, kPayload, kOther)) return 9;
    check("thread message untouched", PeekMessageW(&m, nullptr, kNotify, kNotify, PM_REMOVE) && !m.hwnd &&
                                       m.message == kNotify && m.wParam == kPayload && m.lParam == kOther && calls == 0);
    check("thread DispatchMessage", DispatchMessageW(&m) == 0 && calls == 0);

    calls = 0;
    if (!PostMessageW(w, kNotify, kPayload, kOther)) return 10;
    check("PM_QS_POSTMESSAGE callback", PeekMessageW(&m, w, kNotify, kNotify, PM_REMOVE | PM_QS_POSTMESSAGE) &&
                                       matches(kPayload | kMarker) && calls == 1);
    check("PM_QS_POSTMESSAGE DispatchMessage", DispatchMessageW(&m) == 77 && calls == 2);

    calls = 0;
    action = 2;
    if (!PostMessageW(w, kNotify, kPayload, kOther)) return 11;
    check("destroying callback preserves removed message", PeekMessageW(&m, w, kNotify, kNotify, PM_REMOVE) &&
                                                            matches(kPayload | kMarker) && calls == 1 && !IsWindow(w));
    action = 0;
    DestroyWindow(other);
    return failed != 0;
}
