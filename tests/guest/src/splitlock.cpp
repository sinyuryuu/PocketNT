// x64's locked instructions at addresses that are not aligned, which ARM64's exclusive and atomic ones do not take. The
// translator does INC and ADD with a load and a store that are exclusive. Always built for x64.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>

alignas(64) static unsigned char data[256];
static const int kRounds = 200;

__attribute__((noinline)) static void inc(void *p) { asm volatile("lock incl (%0)" ::"r"(p) : "memory", "cc"); }
__attribute__((noinline)) static void add(void *p) { asm volatile("lock addl $3, (%0)" ::"r"(p) : "memory", "cc"); }
__attribute__((noinline)) static void inc16(void *p) { asm volatile("lock incw (%0)" ::"r"(p) : "memory", "cc"); }
__attribute__((noinline)) static void inc64(void *p) { asm volatile("lock incq (%0)" ::"r"(p) : "memory", "cc"); }

static unsigned long long value(int at, int bytes) {
    unsigned long long v = 0;
    memcpy(&v, data + at, bytes);
    return v;
}

static DWORD WINAPI count(void *p) {
    for (int i = 0; i < kRounds; ++i) inc(p);
    return 0;
}

// Four threads that count at the same time, each where `at` says.
static void together(const char *name, const int (&at)[4]) {
    memset(data, 0, sizeof data);
    HANDLE threads[4];
    for (int i = 0; i < 4; ++i) threads[i] = CreateThread(nullptr, 0, count, data + at[i], 0, nullptr);
    WaitForMultipleObjects(4, threads, TRUE, INFINITE);
    printf("four threads, %s: %llu %llu %llu %llu\n", name, value(at[0], 4), value(at[1], 4), value(at[2], 4), value(at[3], 4));
    fflush(stdout);
}

int main() {
    const struct {
        const char *name;
        void (*op)(void *);
        int bytes;
    } ops[] = {{"inc", inc, 4}, {"add", add, 4}, {"inc of 16 bits", inc16, 2}, {"inc of 64 bits", inc64, 8}};
    for (const auto &o : ops) {
        printf("%s:", o.name);
        for (int at : {0, 3, 61}) {  // aligned, within 16 bytes, across them
            memset(data, 0, sizeof data);
            for (int i = 0; i < 20; ++i) o.op(data + at);
            printf(" %llu", value(at, o.bytes));
        }
        printf("\n");
        fflush(stdout);
    }
    together("one place", {3, 3, 3, 3});
    together("across 16 bytes", {61, 61, 61, 61});
    together("one aligned place and one not", {0, 61, 0, 61});
    return 0;
}
