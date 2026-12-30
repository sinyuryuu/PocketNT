// What a thread leaves behind when it ends, whichever way that is: nothing. Its stack and its TEB are free before anybody hears of its end.
#include <windows.h>
#include <winternl.h>
#include <stdio.h>

constexpr SIZE_T kStack = 16 << 20;  // so large that a 32-bit program has room for some 100 of them
static HANDLE g_never;
static volatile LONG g_running;

static DWORD WINAPI returns(void *) { return 0; }
static DWORD WINAPI exits(void *) {
    ExitThread(0);
}
static DWORD WINAPI waits(void *) {
    InterlockedIncrement(&g_running);
    return WaitForSingleObject(g_never, INFINITE);
}
static DWORD WINAPI spins(void *) {
    for (volatile int i = 0;; i = i + 1)
        if (i == 10000) InterlockedIncrement(&g_running);
}
__attribute__((noinline)) static int deep(int n) {
    volatile char use[4096];
    use[0] = static_cast<char>(n);
    if (!n) ExitThread(0);
    return deep(n - 1) + use[0];
}
static DWORD WINAPI exits_deep(void *) { return deep(1000); }

static void *g_teb, *g_stack;  // of the last thread made
static int g_freed;

static HANDLE make(LPTHREAD_START_ROUTINE f, bool begins = true, void *param = nullptr) {
    HANDLE t = CreateThread(nullptr, kStack, f, param, STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, nullptr);
    if (!t) return nullptr;
    struct { NTSTATUS status; NT_TIB *teb; HANDLE ids[2]; ULONG_PTR affinity; LONG priorities[2]; } basic{};
    NtQueryInformationThread(t, static_cast<THREADINFOCLASS>(0) /*ThreadBasicInformation*/, &basic, sizeof basic, nullptr);
    g_teb = basic.teb;
    g_stack = static_cast<char *>(basic.teb->StackBase) - 1;
    if (begins) ResumeThread(t);
    return t;
}

static bool in_use(void *at) {
    MEMORY_BASIC_INFORMATION m{};
    return VirtualQuery(at, &m, sizeof m) && m.State != MEM_FREE;
}

static int allocations() {
    int n = 0;
    MEMORY_BASIC_INFORMATION m;
    for (char *p = nullptr; VirtualQuery(p, &m, sizeof m) && static_cast<char *>(m.BaseAddress) >= p; p = static_cast<char *>(m.BaseAddress) + m.RegionSize)
        n += m.State != MEM_FREE && m.Type == MEM_PRIVATE && m.BaseAddress == m.AllocationBase;
    return n;
}

// Windows' translators for x86 and x64 keep something of a thread that another one has terminated: only its own room counts then.
template <typename F>
static void check(const char *name, bool all, F one) {
    constexpr int kTimes = 200;
    one();  // what the first one makes for all
    const int before = allocations();
    int made = 0;
    g_freed = 0;
    while (made < kTimes && one()) ++made;
    const DWORD error = made < kTimes ? GetLastError() : 0;
    const int left = allocations() - before;
    printf("%s: %d of %d, error %lu, stack and TEB free: %s", name, made, kTimes, error, g_freed > kTimes * 3 / 4 ? "yes" : "no");
    if (all) printf(", left behind: %s", left < kTimes / 4 ? "nothing" : "something of each");
    printf("\n");
}

static bool ended(HANDLE t) {
    if (!t) return false;
    const bool ok = WaitForSingleObject(t, 10000) == WAIT_OBJECT_0;
    g_freed += !in_use(g_teb) && !in_use(g_stack);
    CloseHandle(t);
    return ok;
}

static bool terminated(LPTHREAD_START_ROUTINE f, bool suspended) {
    const LONG running = g_running;
    HANDLE t = make(f);
    if (!t) return false;
    // Not at its first steps: the translator for x86 may hold its lock there, and that stays taken (docs/roadmap.md).
    while (g_running == running) Sleep(0);
    Sleep(2);
    if (suspended) SuspendThread(t);
    TerminateThread(t, 0);
    return ended(t);
}

// A thread that is suspended has its stack for as long as it is, even if it was about to end.
static volatile int g_turn;
static DWORD WINAPI shows(void *at) {
    volatile int i = 0;
    InterlockedExchangePointer(static_cast<void *volatile *>(at), const_cast<int *>(&i));
    while (i < g_turn * 1000) i = i + 1;  // so that it is suspended here, or on its way out
    return 0;
}
static int g_seen, g_lost;
static bool suspended_at_its_end() {
    void *volatile at = nullptr;
    g_turn = g_turn + 1;
    HANDLE t = make(shows, true, const_cast<void **>(&at));
    if (!t) return false;
    while (!at) YieldProcessor();
    if (SuspendThread(t) != DWORD(-1)) {
        if (WaitForSingleObject(t, 2) == WAIT_TIMEOUT) {
            ++g_seen;
            g_lost += !in_use(at);
        }
        ResumeThread(t);
    }
    return ended(t);
}

// A thread may go to another stack and free its first one, as Cygwin's do. What has come to that place since is not the thread's.
static void *g_first, *g_since;
static void on_other_stack() {
    VirtualFree(g_first, 0, MEM_RELEASE);
    g_since = VirtualAlloc(g_first, 1 << 16, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ExitThread(0);
}
static DWORD WINAPI swaps(void *) {
    MEMORY_BASIC_INFORMATION m;
    VirtualQuery(&m, &m, sizeof m);
    g_first = m.AllocationBase;
    char *stack = static_cast<char *>(VirtualAlloc(nullptr, kStack, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!stack) return 1;
    auto *teb = reinterpret_cast<NT_TIB *>(NtCurrentTeb());
    teb->StackBase = stack + kStack;
    teb->StackLimit = stack;
    *reinterpret_cast<void **>(reinterpret_cast<char *>(teb) + (sizeof(void *) == 8 ? 0x1478 : 0xE0C)) = stack;  // DeallocationStack
#if defined(__aarch64__)
    asm volatile("mov sp, %0\n blr %1" ::"r"(stack + kStack), "r"(on_other_stack));
#elif defined(__x86_64__)
    asm volatile("lea -32(%0), %%rsp\n call *%1" ::"r"(stack + kStack), "r"(on_other_stack));
#else
    teb->ExceptionList = reinterpret_cast<EXCEPTION_REGISTRATION_RECORD *>(-1);  // the others are on the first stack
    asm volatile("mov %0, %%esp\n call *%1" ::"r"(stack + kStack), "r"(on_other_stack));
#endif
    __builtin_unreachable();
}
static bool swapped() {
    g_since = nullptr;
    const bool ok = ended(make(swaps)) && g_since && in_use(g_since);
    if (ok) VirtualFree(g_since, 0, MEM_RELEASE);
    return ok;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    check("returns", true, [] { return ended(make(returns)); });
    check("ExitThread", true, [] { return ended(make(exits)); });
    check("ExitThread, deep in its stack", true, [] { return ended(make(exits_deep)); });
    check("terminated, waits", false, [] { return terminated(waits, false); });
    check("terminated, runs", false, [] { return terminated(spins, false); });
    check("terminated, suspended", false, [] { return terminated(spins, true); });
    check("terminated, never began", true, [] {  // none of its code runs, the translator's neither
        HANDLE t = make(returns, false);
        return t && TerminateThread(t, 0) && ended(t);
    });
    check("on another stack at its end", true, swapped);
    check("suspended at its end", true, suspended_at_its_end);
    // On a busy phone none of them may have been caught in time.
    for (const ULONGLONG end = GetTickCount64() + 20000; !g_seen && GetTickCount64() < end;) suspended_at_its_end();
    printf("  its stack was there: %s\n", !g_seen ? "none was caught" : g_lost ? "no" : "yes");

    // Of many at once, too, all the room is there again as soon as they have ended.
    int rounds = 0;
    for (; rounds < 10; ++rounds) {
        HANDLE all[MAXIMUM_WAIT_OBJECTS];
        int n = 0;
        while (n < MAXIMUM_WAIT_OBJECTS && (all[n] = make(returns))) ++n;
        if (n) WaitForMultipleObjects(n, all, TRUE, 10000);
        for (int i = 0; i < n; ++i) CloseHandle(all[i]);
        if (n < MAXIMUM_WAIT_OBJECTS) break;
    }
    printf("64 at once: %d of 10 times\n", rounds);

    // Its registers are gone with it, and who asks for them is told so.
    HANDLE t = make(returns);
    WaitForSingleObject(t, 10000);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    printf("registers after the end: %d\n", GetThreadContext(t, &c));
    CloseHandle(t);
    TerminateProcess(GetCurrentProcess(), 0);  // the usual end of a program may need another thread
}
