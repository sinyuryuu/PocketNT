// Threads that are suspended and looked at from their first moment on, as garbage collectors, profilers and debuggers do, while
// others keep the processors busy. The process has to outlive it.
#include <windows.h>
#include <stdio.h>

#ifdef __x86_64__
#define PC_ Rip
#elif defined __i386__
#define PC_ Eip
#else
#define PC_ Pc
#endif

static volatile LONG g_stop, g_threads, g_seen;

static DWORD WINAPI busy(void *) {
    while (!g_stop)
        for (volatile int i = 0; i < 1000; i = i + 1) {}
    return 0;
}
static DWORD WINAPI brief(void *n) {
    for (volatile INT_PTR i = 0; i < reinterpret_cast<INT_PTR>(n); i = i + 1) {}
    return 0;
}
static DWORD WINAPI look(void *) {
    constexpr DWORD kOf = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    for (unsigned r = GetCurrentThreadId(); !g_stop;) {
        r = r * 1103515245 + 12345;
        HANDLE t = CreateThread(nullptr, 0, brief, reinterpret_cast<void *>(static_cast<INT_PTR>(r >> 16 & 0x3FFF)), 0, nullptr);
        if (!t) break;
        InterlockedIncrement(&g_threads);
        while (SuspendThread(t) != static_cast<DWORD>(-1)) {
            CONTEXT c;
            c.ContextFlags = CONTEXT_FULL;
            HMODULE m;
            if (GetThreadContext(t, &c) && GetModuleHandleExW(kOf, reinterpret_cast<LPCWSTR>(c.PC_), &m)) g_seen = 1;
            ResumeThread(t);
        }
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    return 0;
}

int main() {
    HANDLE t[16];
    for (int i = 0; i < 16; i++) t[i] = CreateThread(nullptr, 0, i < 12 ? busy : look, nullptr, 0, nullptr);
    Sleep(6000);
    g_stop = 1;
    printf("all came to their end: %d\n", WaitForMultipleObjects(16, t, TRUE, 20000) == WAIT_OBJECT_0);
    printf("some were made: %d, and looked at: %ld\n", g_threads > 20, g_seen);
}
