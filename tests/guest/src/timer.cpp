// The processor's counter: ntdll.dll asks the processor itself how fast it is, and divides by that. Some phones answer 0, on all cores or
// on some. So as many threads as keep all cores busy ask, and fight for locks, which is where ntdll.dll does it.
#include <windows.h>
#include <stdio.h>

static LONGLONG g_frequency;
static LONG g_wrong, g_sums[2];

#ifdef __aarch64__
static LONGLONG counter() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
#endif

static void ask() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    bool same = f.QuadPart == g_frequency;
#ifdef __aarch64__
    LONGLONG said, count, before = counter();
    asm volatile("mrs %0, cntfrq_el0" : "=r"(said));
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(count));
    same = same && said == g_frequency && before <= count && count <= counter();
#endif
    if (!same) InterlockedIncrement(&g_wrong);
}

static CRITICAL_SECTION g_section;
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_never = CONDITION_VARIABLE_INIT;
static void work(LONG& sum) {
    for (volatile int k = 0; k < 200; k = k + 1) {}
    ++sum;
}
static DWORD WINAPI fight(void*) {
    for (int i = 0; i < 3000; ++i) {
        ask();
        EnterCriticalSection(&g_section);
        work(g_sums[0]);
        LeaveCriticalSection(&g_section);
        AcquireSRWLockExclusive(&g_lock);
        work(g_sums[1]);
        if (i % 500 == 0) SleepConditionVariableSRW(&g_never, &g_lock, 1, 0);
        ReleaseSRWLockExclusive(&g_lock);
    }
    return 0;
}

int main() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_frequency = f.QuadPart;
    InitializeCriticalSectionAndSpinCount(&g_section, 4000);
    HANDLE h[32];
    for (auto& x : h) x = CreateThread(nullptr, 0, fight, nullptr, 0, nullptr);
    WaitForMultipleObjects(32, h, TRUE, INFINITE);
    printf("the processor and Windows %s on the counter\n", g_wrong ? "do not agree" : "agree");
    printf("the locks %s\n", g_sums[0] == 32 * 3000 && g_sums[1] == 32 * 3000 ? "hold" : "do not hold");
}
