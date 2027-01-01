// What the calls that ask about events, semaphores, mutexes and timers say, also where they are asked wrongly: the lines are Windows'.
#include <windows.h>
#include <winternl.h>

#include <cstdio>
#include <initializer_list>

using Query = NTSTATUS(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
static HMODULE nt = GetModuleHandleW(L"ntdll.dll");
static Query ask(const char* name) { return reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(nt, name))); }
alignas(16) static BYTE room[64];
static Query mutant = ask("NtQueryMutant");
static HANDLE m;

static void all(const char* name, HANDLE h, HANDLE cannot, HANDLE can, ULONG size) {
    Query q = ask(name);
    if (!q) return (void)printf("%s: none\n", name);
    ULONG n = 77;
    const NTSTATUS r = q(h, 0, room, size, &n);
    printf("%s: %08lx of %lu, short %08lx, long %08lx, class 2 %08lx, nowhere %08lx, odd %08lx, no handle %08lx, another object %08lx\n", name, r, n,
           q(h, 0, room, size - 4, nullptr), q(h, 0, room, size + 8, nullptr), q(h, 2, room, size, nullptr), q(h, 0, nullptr, size, nullptr),
           q(h, 0, room + 1, size, nullptr), q(nullptr, 0, room, size, nullptr), q(GetCurrentProcess(), 0, room, size, nullptr));
    printf("  may not ask %08lx, may only ask %08lx, no handle and short %08lx, odd %08lx, class 9 %08lx\n", q(cannot, 0, room, size, nullptr),
           q(can, 0, room, size, nullptr), q(nullptr, 0, room, 4, nullptr), q(nullptr, 0, room + 1, size, nullptr), q(nullptr, 9, room, 4, nullptr));
}

static void look(const char* what) {
    struct { LONG count; BYTE mine, abandoned, rest[2]; } s{};
    struct { HANDLE process, thread; } o{};
    mutant(m, 0, &s, 8, nullptr), mutant(m, 1, &o, sizeof o, nullptr);
    const ULONG_PTR p = reinterpret_cast<ULONG_PTR>(o.process), t = reinterpret_cast<ULONG_PTR>(o.thread);
    printf("%s: count %ld, %s, %s, its owner is %s\n", what, s.count, s.mine ? "mine" : "not mine", s.abandoned ? "abandoned" : "not abandoned",
           !p && !t ? "nobody" : p != GetCurrentProcessId() ? "another process" : t == GetCurrentThreadId() ? "this thread" : "another thread");
}

static DWORD WINAPI looks(void*) { return look("from another thread"), 0; }
static DWORD WINAPI takes(void*) { return WaitForSingleObject(m, 0); }
static void run(LPTHREAD_START_ROUTINE f) {
    HANDLE t = CreateThread(nullptr, 0, f, nullptr, 0, nullptr);
    WaitForSingleObject(t, 10000);
    Sleep(50);
}

int main() {
    CreateEventW(nullptr, TRUE, FALSE, L"oq event"), CreateSemaphoreW(nullptr, 1, 5, L"oq semaphore"), CreateMutexW(nullptr, FALSE, L"oq mutex"),
        CreateWaitableTimerW(nullptr, TRUE, L"oq timer");
    auto event = [](DWORD a) { return OpenEventW(a, FALSE, L"oq event"); };
    auto semaphore = [](DWORD a) { return OpenSemaphoreW(a, FALSE, L"oq semaphore"); };
    auto mutex = [](DWORD a) { return OpenMutexW(a, FALSE, L"oq mutex"); };
    auto timer = [](DWORD a) { return OpenWaitableTimerW(a, FALSE, L"oq timer"); };
    all("NtQueryEvent", event(EVENT_ALL_ACCESS), event(SYNCHRONIZE | 2), event(1), 8);
    all("NtQuerySemaphore", semaphore(SEMAPHORE_ALL_ACCESS), semaphore(SYNCHRONIZE | 2), semaphore(1), 8);
    all("NtQueryMutant", mutex(MUTANT_ALL_ACCESS), mutex(SYNCHRONIZE), mutex(1), 8);
    all("NtQueryTimer", timer(TIMER_ALL_ACCESS), timer(SYNCHRONIZE | 2), timer(1), 16);
    if (!mutant) return 1;
    for (const wchar_t* name : {static_cast<const wchar_t*>(nullptr), L"oq mutex 2"}) {
        printf("%s\n", name ? "a mutex with a name" : "a mutex without a name");
        m = CreateMutexW(nullptr, FALSE, name);
        look("free");
        WaitForSingleObject(m, 0), WaitForSingleObject(m, 0);
        look("taken twice");
        run(looks);
        ReleaseMutex(m), ReleaseMutex(m);
        run(takes);
        look("its thread has ended");
        printf("taken: %lu\n", WaitForSingleObject(m, 0));
        look("after that");
        ReleaseMutex(m);
        look("free again");
    }
    auto q = reinterpret_cast<NTSTATUS(NTAPI*)(ULONG, void*, ULONG, ULONG*)>(reinterpret_cast<void*>(GetProcAddress(nt, "NtQuerySystemInformation")));
    for (ULONG cls : {0xFDu, 3u}) {
        ULONG a = 77, b = 77, d = 77, size = cls == 3 ? 48 : 12;
        const NTSTATUS right = q(cls, room, size, &a), odd = q(cls, room + 1, size, &b), nowhere = q(cls, nullptr, size, &d);
        printf("system, class %lx: %08lx of %lu, odd %08lx of %lu, nowhere %08lx of %lu, nowhere and short %08lx\n", cls, right, a, odd, b, nowhere, d, q(cls, nullptr, 4, nullptr));
    }
}
