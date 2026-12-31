// What a stack does at a guard page, page by page: at one of the program's own above the TEB's stack limit it goes on as from the first
// one, or has come to its end. Only another thread gets an exception for the guard page itself. A program that asks for room to handle the
// end has it (SetThreadStackGuarantee), and a fiber's stack comes to an end as a thread's does.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <malloc.h>
static volatile DWORD g_code;
static LONG CALLBACK handler(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != STATUS_GUARD_PAGE_VIOLATION && code != STATUS_STACK_OVERFLOW) return EXCEPTION_CONTINUE_SEARCH;
    g_code = code;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static char* low() {
    MEMORY_BASIC_INFORMATION m;
    VirtualQuery(&m, &m, sizeof m);
    return (char*)m.AllocationBase;
}
static char* limit() { return (char*)((NT_TIB*)NtCurrentTeb())->StackLimit; }
static DWORD protection(char* p) {
    MEMORY_BASIC_INFORMATION m;
    return VirtualQuery(p, &m, sizeof m) && m.State == MEM_COMMIT ? m.Protect : 0;
}
static DWORD touch(char* p) {
    g_code = 0;
    *(volatile char*)p = 1;
    return g_code;
}
static DWORD WINAPI other(void* p) { return touch((char*)p); }
__attribute__((noinline)) static int deep(int n) {
    volatile char room[2000];
    room[0] = (char)n;
    return n ? deep(n - 1) + room[0] - (char)n + 1 : 0;
}
static DWORD WINAPI middle(void*) {
    char* p = low() + 0x40000;
    DWORD old;
    VirtualAlloc(p - 0x4000, 0x5000, MEM_COMMIT, PAGE_READWRITE);
    memset(p - 0x4000, 7, 0x5000);
    VirtualProtect(p, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
    DWORD code = touch(p);
    printf("in the middle: %lx, the limit is there %d, below", code, limit() == p);
    for (int i = 1; i <= 4; ++i) printf(" %lx", protection(p - i * 0x1000));
    code = touch(p - 0x1000 + 1);
    printf(", and on: %lx, what was there %d\n", code, p[-0x1000] == 7 && p[0xfff] == 7);
    return 0;
}
static DWORD WINAPI end(void*) {
    for (int at = 0x5000; at >= 0x2000; at -= 0x1000) {
        char* p = low() + at;
        DWORD old;
        VirtualAlloc(p, 0x1000, MEM_COMMIT, PAGE_READWRITE);
        VirtualProtect(p, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
        const DWORD code = touch(p);
        printf("%x bytes from the end: %lx\n", at, code);
    }
    return 0;
}
static DWORD WINAPI reset(void*) {
    const int first = _resetstkoflw();
    g_code = 0;
    const int n = deep(150);
    printf("_resetstkoflw %d, then calls %d deep: %lx\n", first != 0, n, g_code);
    return 0;
}
static DWORD WINAPI of_another(void*) {
    char* p = low() + 0x40000;
    DWORD old, code = 0;
    VirtualAlloc(p, 0x1000, MEM_COMMIT, PAGE_READWRITE);
    VirtualProtect(p, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
    HANDLE t = CreateThread(0, 0, other, p, 0, 0);
    WaitForSingleObject(t, INFINITE);
    GetExitCodeThread(t, &code);
    printf("in the stack of another thread: %lx\n", code);
    return 0;
}
__attribute__((noinline)) static int down(int n) {
    volatile char room[500];
    room[n % 500] = (char)n;
    return down(n + 1) + room[(n + 7) % 500];
}
static LONG left(EXCEPTION_POINTERS* e, char* lowest, DWORD* bytes) {
#if defined(__i386__)
    *bytes = (DWORD)((char*)e->ContextRecord->Esp - lowest);
#elif defined(__x86_64__)
    *bytes = (DWORD)((char*)e->ContextRecord->Rsp - lowest);
#else
    *bytes = (DWORD)((char*)e->ContextRecord->Sp - lowest);
#endif
    return EXCEPTION_EXECUTE_HANDLER;
}
#ifdef __i386__  // the compiler has no __try for it
static void* g_to[5];
static char* g_lowest;
static DWORD g_bytes;
static LONG CALLBACK caught(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode < 0x80000000) return EXCEPTION_CONTINUE_SEARCH;
    g_code = e->ExceptionRecord->ExceptionCode;
    left(e, g_lowest, &g_bytes);
    __builtin_longjmp(g_to, 1);
}
#endif
__attribute__((noinline)) static DWORD overflow(DWORD* bytes) {
#ifdef __i386__
    g_code = 0, g_lowest = low();
    void* h = AddVectoredExceptionHandler(1, caught);
    if (!__builtin_setjmp(g_to)) down(0);
    RemoveVectoredExceptionHandler(h);
    *bytes = g_bytes;
    return g_code;
#else
    char* lowest = low();
    __try {
        down(0);
    } __except (left(GetExceptionInformation(), lowest, bytes)) {
        return GetExceptionCode();
    }
    return 0;
#endif
}
static DWORD WINAPI guaranteed(void*) {
    ULONG room = 0x10000;
    DWORD bytes = 0;
    const BOOL ok = SetThreadStackGuarantee(&room);
    const DWORD code = overflow(&bytes);
    printf("64 KB asked for %d: %lx, they are there %d\n", ok, code, bytes >= 0x10000);
    return 0;
}
static void* g_back;
static void CALLBACK fiber(void*) {
    DWORD bytes;
    const DWORD first = overflow(&bytes);
    const int again = _resetstkoflw();
    printf("in a fiber: %lx, made anew %d, again: %lx\n", first, again != 0, overflow(&bytes));
    SwitchToFiber(g_back);
}
static DWORD WINAPI fibers(void*) {
    g_back = ConvertThreadToFiber(nullptr);
    char* const before = limit();
    void* f = CreateFiberEx(0, 0x40000, 0, fiber, nullptr);
    SwitchToFiber(f);
    printf("back in the thread, its limit as before %d\n", limit() == before);
    DeleteFiber(f);
    return 0;
}
int main() {
    LPTHREAD_START_ROUTINE all[] = {guaranteed, fibers, middle, end, reset, of_another};
    for (LPTHREAD_START_ROUTINE f : all) {
        if (f == middle) AddVectoredExceptionHandler(1, handler);
        HANDLE t = CreateThread(0, 1 << 20, f, 0, STACK_SIZE_PARAM_IS_A_RESERVATION, 0);
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
}
