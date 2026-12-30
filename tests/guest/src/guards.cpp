// Several threads come to one guard page at once: one of them gets the exception for it, and the others go on, as the page is open then.
#include <windows.h>
#include <cstdio>
enum { kThreads = 4, kRounds = 300 };
static volatile LONG g_guard, g_denied, g_ready, g_round, g_done;
static char* g_page;
static LONG CALLBACK handler(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == STATUS_GUARD_PAGE_VIOLATION) { InterlockedIncrement(&g_guard); return EXCEPTION_CONTINUE_EXECUTION; }
    if (code == STATUS_ACCESS_VIOLATION && (char*)e->ExceptionRecord->ExceptionInformation[1] == g_page) { InterlockedIncrement(&g_denied); return EXCEPTION_CONTINUE_EXECUTION; }
    return EXCEPTION_CONTINUE_SEARCH;
}
static DWORD WINAPI run(void* p) {
    for (LONG r = 1; r <= kRounds; ++r) {
        while (g_round != r) SwitchToThread();
        if ((r + (LONG)(INT_PTR)p) & 1) *(volatile char*)g_page = 1; else (void)*(volatile char*)g_page;
        InterlockedIncrement(&g_done);
    }
    return 0;
}
int main() {
    AddVectoredExceptionHandler(1, handler);
    g_page = (char*)VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    HANDLE t[kThreads];
    for (int i = 0; i < kThreads; ++i) t[i] = CreateThread(0, 0, run, (void*)(INT_PTR)i, 0, 0);
    for (LONG r = 1; r <= kRounds; ++r) {
        DWORD old; g_done = 0; VirtualProtect(g_page, 4096, PAGE_READWRITE | PAGE_GUARD, &old);
        g_round = r; while (g_done != kThreads) SwitchToThread();
    }
    WaitForMultipleObjects(kThreads, t, TRUE, 10000);
    printf("%d rounds: %ld guard exceptions, %ld access violations\n", kRounds, g_guard, g_denied);
}
