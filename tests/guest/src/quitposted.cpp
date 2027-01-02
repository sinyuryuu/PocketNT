// WM_QUIT that is posted to a window, as some programs do when it is destroyed: what the thread hears of it.
#define _WIN32_WINNT 0x0A00
#include <windows.h>

#include <cstdio>

static int g_step;
static HWND g_other;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DESTROY) {
        if (g_step == 1) printf("  posted in WM_DESTROY: %d\n", PostMessageW(w, WM_QUIT, 41, 42));
        if (g_step == 2) PostMessageW(w, WM_QUIT, 41, 0), PostMessageW(w, WM_QUIT, 43, 0);
        if (g_step == 3) PostQuitMessage(7), PostMessageW(w, WM_QUIT, 41, 0);
        if (g_step == 4) PostMessageW(w, WM_QUIT, 41, 0), PostQuitMessage(7);
        if (g_step == 5) PostMessageW(w, WM_APP, 1, 0), PostMessageW(w, WM_QUIT, 41, 0), PostMessageW(g_other, WM_APP + 1, 2, 0);
        if (g_step == 6) PostMessageW(w, WM_APP, 1, 0);
    }
    if (m == WM_NCDESTROY && g_step == 7) printf("  posted in WM_NCDESTROY: %d\n", PostMessageW(w, WM_QUIT, 41, 42));
    return DefWindowProcW(w, m, wp, lp);
}

// Everything that comes within a moment, and what the function says of it.
static void hear(HWND of = nullptr, UINT from = 0, UINT to = 0) {
    for (const DWORD end = GetTickCount() + 150; static_cast<int>(end - GetTickCount()) > 0; Sleep(5)) {
        for (MSG m; PeekMessageW(&m, of, from, to, PM_NOREMOVE);) {
            const DWORD state = GetQueueStatus(QS_ALLINPUT | QS_ALLPOSTMESSAGE);
            const BOOL more = GetMessageW(&m, of, from, to);
            if (m.message == WM_TIMER || m.message == WM_PAINT || m.message == 0x60) continue;
            printf("  message %x (%llx, %llx), GetMessage %d, for %s, status %lx\n", m.message, static_cast<unsigned long long>(m.wParam), static_cast<unsigned long long>(m.lParam), more,
                   !m.hwnd ? "the thread" : m.hwnd == g_other ? "the other window" : "the window", HIWORD(state) & (QS_POSTMESSAGE | QS_ALLPOSTMESSAGE));
        }
    }
}

static DWORD WINAPI step(void*) {
    HINSTANCE self = GetModuleHandleW(nullptr);
    g_other = CreateWindowExW(0, L"PntQuit", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, self, nullptr);
    HWND w = CreateWindowExW(0, L"PntQuit", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, self, nullptr);
    hear();
    const int after = g_step;
    if (g_step == 8) PostMessageW(w, WM_QUIT, 41, 42);
    if (g_step == 9) PostMessageW(w, WM_QUIT, 41, 42);
    if (g_step == 10) PostThreadMessageW(GetCurrentThreadId(), WM_QUIT, 41, 42);
    if (g_step == 11) {
        HWND child = CreateWindowExW(0, L"PntQuit", L"", WS_CHILD, 0, 0, 10, 10, w, nullptr, self, nullptr);
        PostMessageW(child, WM_QUIT, 41, 42);
    }
    if (after != 8) DestroyWindow(w);
    hear();
    if (g_step == 8) DestroyWindow(w);
    if (g_step == 6) printf("  posted to a window that is gone: %d\n", PostMessageW(w, WM_QUIT, 41, 42)), hear();
    return 0;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.hInstance = GetModuleHandleW(nullptr), c.lpszClassName = L"PntQuit";
    RegisterClassW(&c);
    static const char* const kWhat[] = {"", "in WM_DESTROY", "two of them", "after PostQuitMessage", "before PostQuitMessage", "among others", "another message", "in WM_NCDESTROY", "to a window that stays",
                                        "before the window is destroyed", "to the thread", "to a child of the window"};
    for (g_step = 1; g_step <= 11; ++g_step) {
        printf("%s:\n", kWhat[g_step]);
        HANDLE t = CreateThread(nullptr, 0, step, nullptr, 0, nullptr);
        if (WaitForSingleObject(t, 5000)) printf("  it does not end\n");
        CloseHandle(t);
    }
}
