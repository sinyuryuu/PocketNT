// A program that comes to the end of its stack gets an exception, can handle it, and can do so again after _resetstkoflw: in its first
// thread and in others. So does one that protects the last pages itself, as Java does.
#include <windows.h>
#include <malloc.h>
#include <stdio.h>

static volatile int deep;

__attribute__((noinline)) static int down(int n) {
    volatile char room[500];
    room[n % 500] = static_cast<char>(n);
    deep = n;
    return down(n + 1) + room[(n + 7) % 500];
}

#ifdef __i386__  // the compiler has no __try for it
static void* back[5];
static DWORD code;

static LONG WINAPI caught(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode < 0x80000000) return EXCEPTION_CONTINUE_SEARCH;
    code = e->ExceptionRecord->ExceptionCode;
    __builtin_longjmp(back, 1);
}
#endif

__attribute__((noinline)) static DWORD fall() {
#ifdef __i386__
    code = 0;
    void* handler = AddVectoredExceptionHandler(1, caught);
    if (!__builtin_setjmp(back)) down(0);
    RemoveVectoredExceptionHandler(handler);
    return code;
#else
    __try {
        down(0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
    return 0;
#endif
}

static DWORD WINAPI thread(void* own) {
    if (own) {
        MEMORY_BASIC_INFORMATION m;
        VirtualQuery(&m, &m, sizeof m);
        char* lowest = static_cast<char*>(m.AllocationBase);
        VirtualAlloc(lowest, 3 * 4096, MEM_COMMIT, PAGE_READWRITE);
        DWORD before;
        VirtualProtect(lowest, 3 * 4096, PAGE_READWRITE | PAGE_GUARD, &before);
    }
    const DWORD code = fall();
    printf("  %08lx, %s\n", code, deep > 100 ? "deep down" : "at once");
    if (own) return 0;
    printf("  made anew: %s\n", _resetstkoflw() ? "yes" : "no");
    deep = 0;
    printf("  again: %08lx, %s\n", fall(), deep > 100 ? "deep down" : "at once");
    return 0;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    puts("the first thread"), thread(nullptr);
    puts("another"), WaitForSingleObject(CreateThread(nullptr, 0, thread, nullptr, 0, nullptr), INFINITE);
    puts("one with pages of its own at the end"), WaitForSingleObject(CreateThread(nullptr, 256 << 10, thread, const_cast<int*>(&deep), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr), INFINITE);
}
