// ctxwhere: what a CONTEXT says about where its thread is, for who asks (CONTEXT_EXCEPTION_REQUEST) and who does not.
#include <windows.h>
#include <stdio.h>
static volatile LONG g_stop, g_self; static HANDLE g_event;
static DWORD WINAPI busy(void*) { while (!g_stop) for (volatile int i = 0; i < 1000; ++i) {} return 0; }
static DWORD WINAPI idle(void*) { WaitForSingleObject(g_event, INFINITE); return 0; }
static DWORD WINAPI sleeps(void*) { Sleep(INFINITE); return 0; }
static DWORD WINAPI itself(void*) { SuspendThread(GetCurrentThread()); return 0; }
static void say(const char* who, HANDLE t, DWORD ask) {
    alignas(16) CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = ask; SetLastError(0); const BOOL ok = GetThreadContext(t, &c);
    const DWORD f = c.ContextFlags; printf("%-26s %d, error %lu, same kinds %d:%s%s%s%s\n", who, ok, GetLastError(), (f & 0xffff) == (ask & 0xffff), f & 0x80000000 ? " reporting" : "", f & 0x40000000 ? " request" : "", f & 0x10000000 ? " service" : "", f & 0x08000000 ? " exception" : "");
}
int main() {
    setvbuf(stdout, 0, _IONBF, 0); g_event = CreateEventW(0, 1, 0, 0); const DWORD R = 0x40000000, F = CONTEXT_FULL;
    HANDLE b = CreateThread(0, 0, busy, 0, 0, 0), i = CreateThread(0, 0, idle, 0, 0, 0), s = CreateThread(0, 0, sleeps, 0, 0, 0), m = CreateThread(0, 0, itself, 0, 0, 0), n = CreateThread(0, 0, busy, 0, CREATE_SUSPENDED, 0); Sleep(200);
    say("computes, runs on", b, F | R);
    HANDLE all[] = {b, i, s}; for (HANDLE h : all) SuspendThread(h);
    say("computes", b, F | R); say("computes, not asked", b, F); say("computes, only control", b, CONTEXT_CONTROL | R);
    say("computes, service given", b, F | R | 0x10000000); say("computes, exception given", b, F | R | 0x08000000); say("computes, all given", b, F | 0xD8000000); say("computes, only reporting", b, F | 0x80000000); say("computes, only service", b, F | 0x10000000);
    say("waits", i, F | R); say("waits, not asked", i, F); say("waits, runs on", i, F | R); say("sleeps", s, F | R); say("suspended itself", m, F | R); say("did not start", n, F | R); say("the caller", GetCurrentThread(), F | R); say("the caller, not asked", GetCurrentThread(), F);
    for (HANDLE h : all) ResumeThread(h); ResumeThread(i) ; say("waits, resumed", i, F | R); fflush(stdout); TerminateProcess(GetCurrentProcess(), 0);
}
