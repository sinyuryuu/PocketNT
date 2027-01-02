// Which messages go to all windows: not those that only work while their sender waits, and not those that each window has for itself.
// On a desktop of its own, so that nobody else hears them.
#include <windows.h>
#include <stdio.h>

static UINT g_want;
static int g_heard;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (wp != 0x5A5A) return DefWindowProcW(w, m, wp, lp);
    if (m == g_want) ++g_heard;
    return 0;
}

int main() {
    HDESK desktop = CreateDesktopW(L"BroadcastTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        printf("no desktop: %lu\n", GetLastError());
        return 1;
    }
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"Broadcast";
    RegisterClassW(&c);
    for (int i = 0; i < 2; ++i) CreateWindowExW(0, L"Broadcast", L"", WS_OVERLAPPEDWINDOW, 0, 0, 90, 90, nullptr, nullptr, c.hInstance, nullptr);

    const struct {
        UINT message;
        const char* name;
    } kMessages[] = {{WM_SETTEXT, "WM_SETTEXT"}, {WM_SETTINGCHANGE, "WM_SETTINGCHANGE"}, {WM_ERASEBKGND, "WM_ERASEBKGND"}, {WM_SYSCOLORCHANGE, "WM_SYSCOLORCHANGE"},
                     {WM_DEVICECHANGE, "WM_DEVICECHANGE"}, {WM_USER, "WM_USER"}, {WM_APP + 1, "WM_APP+1"}, {0xBFFF, "0xBFFF"},
                     {RegisterWindowMessageW(L"PocketNT broadcast test"), "a registered one"}};
    for (const auto& m : kMessages) {
        g_want = m.message;
        printf("%s:", m.name);
        for (int way = 0; way < 3; ++way) {
            g_heard = 0;
            SetLastError(0);
            DWORD_PTR r;
            const BOOL ok = way == 0   ? PostMessageW(HWND_BROADCAST, m.message, 0x5A5A, 0)
                            : way == 1 ? SendNotifyMessageW(HWND_BROADCAST, m.message, 0x5A5A, 0)
                                       : SendMessageTimeoutW(HWND_BROADCAST, m.message, 0x5A5A, 0, SMTO_NORMAL, 1000, &r) != 0;
            const DWORD error = ok ? 0 : GetLastError();
            MSG q;
            while (PeekMessageW(&q, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&q);
            static const char* const kWays[] = {"post", "notify", "send"};
            printf("%s %s %d", way ? "," : "", kWays[way], ok);
            if (!ok) printf(" (error %lu)", error);
            printf(" heard %d", g_heard);
        }
        puts("");
    }
}
