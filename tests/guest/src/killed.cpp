// Threads that another one terminates wherever they are, most of the time in the translator, as all their code is new. What it has locked
// must be free again: new code runs after each of them, and the program ends.
#include <windows.h>
#include <stdio.h>
#include <string.h>

using Fn = int (*)();
constexpr int kSize = 64, kFunctions = 1 << 14;

static unsigned char *page() { return static_cast<unsigned char *>(VirtualAlloc(nullptr, kSize * kFunctions, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)); }

// A function that returns its number.
static Fn fresh(unsigned char *at, int number) {
#if defined(__aarch64__)
    const unsigned code[] = {0x52800000u | (number & 0xFFFF) << 5, 0xD65F03C0};  // mov w0, number; ret
#else
    const unsigned char code[] = {0xB8, static_cast<unsigned char>(number), static_cast<unsigned char>(number >> 8), 0, 0, 0xC3};  // mov eax, number; ret
#endif
    memcpy(at, code, sizeof code);
    return reinterpret_cast<Fn>(at);
}

// Both count their calls.
static DWORD WINAPI computes(void *calls) {
    for (;;) {
        unsigned char *p = page();
        if (!p) return 1;
        for (int i = 0; i < kFunctions; ++i) fresh(p + i * kSize, i);
        FlushInstructionCache(GetCurrentProcess(), p, kSize * kFunctions);
        for (int i = 0; i < kFunctions; ++i) {
            if (reinterpret_cast<Fn>(p + i * kSize)() != i) return 2;
            InterlockedIncrement(static_cast<volatile LONG *>(calls));
        }
        VirtualFree(p, 0, MEM_RELEASE);
    }
}

static DWORD WINAPI spins(void *calls) {
    for (;;) InterlockedIncrement(static_cast<volatile LONG *>(calls));
}

static HANDLE start(LPTHREAD_START_ROUTINE routine, volatile LONG *calls) {
    *calls = 0;
    HANDLE t = CreateThread(nullptr, 1 << 20, routine, const_cast<LONG *>(calls), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    while (t && *calls < 50) Sleep(0);  // not while it starts: it may have the loader's lock then, on Windows, too
    return t;
}

static int terminate(LPTHREAD_START_ROUTINE routine, int times) {
    unsigned char *mine = page();
    int well = 0;
    for (int i = 0; i < times; ++i) {
        volatile LONG calls;
        HANDLE t = start(routine, &calls);
        for (volatile int k = 0; k < i % 50 * 2000; k = k + 1) {}
        HANDLE only = OpenThread(THREAD_TERMINATE, FALSE, GetThreadId(t));  // no other right
        TerminateThread(i & 1 ? only : t, 7);
        CloseHandle(only);
        DWORD code = 0;
        WaitForSingleObject(t, INFINITE);
        GetExitCodeThread(t, &code);
        CloseHandle(t);
        Fn f = fresh(mine + i * kSize, i);
        FlushInstructionCache(GetCurrentProcess(), mine + i * kSize, kSize);
        well += code == 7 && f() == i;
    }
    VirtualFree(mine, 0, MEM_RELEASE);
    return well;
}

static void kill_threads() {
    printf("with new code all the time: %d of 200\n", terminate(computes, 200));
    printf("in the same loop all the time: %d of 200\n", terminate(spins, 200));
    static volatile LONG calls[2];  // to the end of the process
    for (volatile LONG &c : calls) start(computes, &c);
    printf("beside two others: %d of 200\n", terminate(computes, 200));
    const LONG seen[] = {calls[0], calls[1]};
    Sleep(500);
    printf("the others go on: %s\n", calls[0] != seen[0] && calls[1] != seen[1] ? "yes" : "no");
}

// The threads are in a second process, which this one ends if it hangs.
int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) return kill_threads(), 0;
    char self[MAX_PATH], line[MAX_PATH + 8];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    snprintf(line, sizeof line, "\"%s\" run", self);
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return 1;
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        printf("it hangs, stopped after 60 seconds\n");
        return 1;
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    printf("it ends with %lx\n", code);
}
