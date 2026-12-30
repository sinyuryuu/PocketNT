// MsgWaitForMultipleObjectsEx and a message that another thread sends: it ends the wait if the program asks for QS_SENDMESSAGE.
#include <windows.h>
#include <stdio.h>

static HWND g_window;
static int g_handled;
static HANDLE g_event;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) { return m == WM_APP ? ++g_handled : DefWindowProcW(w, m, wp, lp); }

static DWORD WINAPI other(void *what) {
    Sleep(200);
    switch (reinterpret_cast<INT_PTR>(what)) {
        case 1: return SendMessageW(g_window, WM_APP, 0, 0);
        case 2: return SendNotifyMessageW(g_window, WM_APP, 0, 0);
        case 3: return PostMessageW(g_window, WM_APP, 0, 0);
        case 4: return SetEvent(g_event);
    }
    return 0;
}

static void wait(const char *name, int what, DWORD handles, DWORD mask, DWORD flags) {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    g_handled = 0;
    HANDLE t = CreateThread(nullptr, 0, other, reinterpret_cast<void *>(static_cast<INT_PTR>(what)), 0, nullptr);
    const DWORD r = MsgWaitForMultipleObjectsEx(handles, &g_event, 2000, mask, flags);
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    printf("%s: %lu, handled %d\n", name, r, g_handled);
    fflush(stdout);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
}

int main() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"msgwait";
    RegisterClassW(&c);
    g_window = CreateWindowW(L"msgwait", L"", 0, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    wait("sent", 1, 1, QS_ALLINPUT, 0);
    wait("sent, no objects", 1, 0, QS_ALLINPUT, 0);
    wait("sent, as the shell waits", 1, 1, 0x1CFF, MWMO_ALERTABLE);
    wait("sent, for nothing else", 1, 1, QS_SENDMESSAGE, 0);
    wait("sent, whatever is there", 1, 1, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    wait("sent without an answer", 2, 1, QS_ALLINPUT, 0);
    wait("sent, waiting for keys", 1, 1, QS_KEY, 0);
    wait("posted", 3, 1, QS_ALLINPUT, 0);
    wait("the object", 4, 1, QS_ALLINPUT, 0);
    wait("nothing", 0, 1, QS_ALLINPUT, 0);
}
