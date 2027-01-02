// A thread waits for an event and for messages at once, and both come at the same time: what it did not say that it got is still there.
#define _WIN32_WINNT 0x0A00
#include <windows.h>

#include <atomic>
#include <cstdio>

static std::atomic<int> g_round{0};
static HANDLE g_event, g_never;
static int g_rounds;

static DWORD WINAPI signals(void*) {
    unsigned seed = 1;
    for (int i = 1; i <= g_rounds; ++i) {
        while (g_round.load() < i) YieldProcessor();
        seed = seed * 1103515245 + 12345;
        for (volatile unsigned n = (seed >> 16) % 4000; n; n = n - 1) {}  // sooner or later
        SetEvent(g_event);
    }
    return 0;
}

// The event resets itself. Either the wait says that it was the event, or the event is signaled afterwards.
static void run(const char* what, int rounds, DWORD count, DWORD flags, DWORD ms) {
    g_round = 0, g_rounds = rounds;
    HANDLE thread = CreateThread(nullptr, 0, signals, nullptr, 0, nullptr);
    const HANDLE both[2] = {g_event, g_never};
    int lost = 0, odd = 0;
    for (int i = 1; i <= rounds; ++i) {
        g_round = i;
        const DWORD r = MsgWaitForMultipleObjectsEx(count, both, ms, QS_ALLINPUT, flags);
        if (r == WAIT_OBJECT_0) continue;
        if (r == WAIT_OBJECT_0 + count || r == WAIT_TIMEOUT || r == WAIT_IO_COMPLETION) {
            if (WaitForSingleObject(g_event, 3000)) ++lost, WaitForSingleObject(g_event, 0);
            if (lost > 3) { rounds = i; break; }
        } else ++odd;
    }
    if (lost > 3) g_round = 0x7FFFFFFF;
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    ResetEvent(g_event);
    printf("%s: %s, other answers %d\n", what, lost ? "SIGNALS ARE LOST" : "nothing is lost", odd);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr), g_never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);  // it stays there
    run("a message that is there", 40000, 1, MWMO_INPUTAVAILABLE, INFINITE);
    run("the same with two events", 40000, 2, MWMO_INPUTAVAILABLE, INFINITE);
    PeekMessageW(&m, nullptr, WM_APP, WM_APP, PM_REMOVE);
    run("no time to wait", 40000, 1, 0, 0);
    // An event that another process could have as well
    HANDLE before = g_event;
    g_event = CreateEventW(nullptr, FALSE, FALSE, L"PntLostSignal");
    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);
    run("an event with a name", 40000, 1, MWMO_INPUTAVAILABLE, INFINITE);
    CloseHandle(before);
}
