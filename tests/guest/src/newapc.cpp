// APCs for a thread that has just been made. "If an application queues an APC before the thread begins running, the thread begins by calling
// the APC function" (Microsoft's page of QueueUserAPC), and then its own routine, with its own parameter.
#include <windows.h>
#include <stdio.h>

struct Seen {
    char order[16];
    volatile LONG n;
};
static Seen g_seen;
static void note(char c) { g_seen.order[InterlockedIncrement(&g_seen.n) - 1] = c; }

static void WINAPI apc(ULONG_PTR which) { note(static_cast<char>(which)); }
static DWORD WINAPI routine(void *param) {
    note(param == &g_seen ? 'R' : '?');
    return 5;
}
static volatile LONGLONG g_begun;
static volatile LONG g_ran;
static LONGLONG now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
static void WINAPI counts(ULONG_PTR param) { g_ran += param == 0x1234567; }
static DWORD WINAPI begins(void *) {
    g_begun = now();
    while (!g_ran) SleepEx(1, TRUE);
    return 5;
}

static DWORD ended(HANDLE t) {
    DWORD code = 0;
    if (WaitForSingleObject(t, 10000) != WAIT_OBJECT_0) return 1;
    GetExitCodeThread(t, &code);
    CloseHandle(t);
    return code;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    for (int apcs = 0; apcs < 4; ++apcs) {
        g_seen = {};
        HANDLE t = CreateThread(nullptr, 0, routine, &g_seen, CREATE_SUSPENDED, nullptr);
        for (int i = 0; i < apcs; ++i) QueueUserAPC(apc, t, 'a' + i);
        ResumeThread(t);
        const DWORD code = ended(t);
        printf("%d before it begins: %s, ended with %lu\n", apcs, g_seen.order, code);
    }

    // While it begins: one call each, at every moment of the time that this takes.
    constexpr int kTimes = 1000;
    LONGLONG takes = 0;
    int well = 0;
    for (int i = -20; i < kTimes; ++i) {
        g_ran = 0;
        const LONGLONG made = now();
        HANDLE t = CreateThread(nullptr, 1 << 20, begins, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        while (i >= 0 && now() - made < takes / 20 * 2 * i / kTimes) {}
        if (i < 0) Sleep(5);
        QueueUserAPC(counts, t, 0x1234567);
        const bool ok = ended(t) == 5 && g_ran == 1;
        if (i < 0) takes += g_begun - made;
        else well += ok;
    }
    printf("while it begins: %d of %d\n", well, kTimes);
    TerminateProcess(GetCurrentProcess(), 0);
}
