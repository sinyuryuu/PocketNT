// The atomic instructions of ARMv8.1: what they compute, that they leave everything else alone, that they are atomic, and
// that a thread which is stopped at one, or faults there, is where its program says. Kernels for older processors do them in
// other ways (kernel/src/oldcpu.hpp). With a number as argument: how fast they are.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using u64 = uint64_t;
static volatile long g_sink;
static int g_wrong;

static void wrong(const char* what, int size, u64 got, u64 want) {
    if (++g_wrong < 20) printf("  %s of %d bytes: %llx, not %llx\n", what, size, (unsigned long long)got, (unsigned long long)want);
}

#ifdef __aarch64__
#define ARCH ".arch_extension lse\n .arch_extension rcpc\n"
struct Regs {
    u64 x[18];
    u64 flags;
};
// Runs one instruction with x0 to x17 from r, and leaves in r what they are then. x8 is the address in all of them.
#define RUN(name, text)                                                                                             \
    __attribute__((noinline)) static void name(Regs* r) {                                                           \
        Sleep(g_sink);                                                                                              \
        register Regs* p asm("x19") = r;                                                                            \
        asm volatile(ARCH                                                                                           \
                     "ldr x0, [x19, #144]\n msr nzcv, x0\n"                                                         \
                     "ldp x0, x1, [x19]\n ldp x2, x3, [x19, #16]\n ldp x4, x5, [x19, #32]\n ldp x6, x7, [x19, #48]\n" \
                     "ldp x8, x9, [x19, #64]\n ldp x10, x11, [x19, #80]\n ldp x12, x13, [x19, #96]\n"               \
                     "ldp x14, x15, [x19, #112]\n ldp x16, x17, [x19, #128]\n" text "\n"                            \
                     "stp x0, x1, [x19]\n stp x2, x3, [x19, #16]\n stp x4, x5, [x19, #32]\n stp x6, x7, [x19, #48]\n" \
                     "stp x8, x9, [x19, #64]\n stp x10, x11, [x19, #80]\n stp x12, x13, [x19, #96]\n"               \
                     "stp x14, x15, [x19, #112]\n stp x16, x17, [x19, #128]\n"                                      \
                     "mrs x0, nzcv\n str x0, [x19, #144]\n"                                                         \
                     : : "r"(p)                                                                                     \
                     : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", \
                       "x15", "x16", "x17", "cc", "memory");                                                        \
    }
#define SIZES(op, regs_w, regs_x)      \
    RUN(op##_1, #op "b " regs_w ", [x8]") \
    RUN(op##_2, #op "h " regs_w ", [x8]") \
    RUN(op##_4, #op " " regs_w ", [x8]")  \
    RUN(op##_8, #op " " regs_x ", [x8]")
SIZES(ldaddal, "w17, w16", "x17, x16")
SIZES(ldadd, "w3, w3", "x3, x3")
SIZES(ldclral, "w15, w0", "x15, x0")
SIZES(ldeora, "w17, w15", "x17, x15")
SIZES(ldsetl, "w1, w2", "x1, x2")
SIZES(swpal, "w16, w17", "x16, x17")
SIZES(ldsmaxal, "w1, w2", "x1, x2")
SIZES(lduminal, "w1, w2", "x1, x2")
SIZES(casal, "w16, w17", "x16, x17")
SIZES(cas, "w1, w2", "x1, x2")
RUN(staddl_8, "staddl x17, [x8]")
RUN(caspal_4, "caspal w16, w17, w14, w15, [x8]")
RUN(caspal_8, "caspal x16, x17, x14, x15, [x8]")
RUN(casp_8, "casp x2, x3, x4, x5, [x8]")
RUN(ldapr_8, "ldapr x17, [x8]")
RUN(ldapr_1, "ldaprb w17, [x8]")

enum Kind { ADD, CLR, EOR, SET, SWP, SMAX, UMIN, CAS };
struct One {
    const char* name;
    void (*run[4])(Regs*);
    int s, t;
    Kind kind;
};
#define ONE(op) #op, {op##_1, op##_2, op##_4, op##_8}
static const One kOnes[] = {
    {ONE(ldaddal), 17, 16, ADD}, {ONE(ldadd), 3, 3, ADD},      {ONE(ldclral), 15, 0, CLR}, {ONE(ldeora), 17, 15, EOR},
    {ONE(ldsetl), 1, 2, SET},    {ONE(swpal), 16, 17, SWP},    {ONE(ldsmaxal), 1, 2, SMAX}, {ONE(lduminal), 1, 2, UMIN},
    {ONE(casal), 16, 17, CAS},   {ONE(cas), 1, 2, CAS},
};

static u64 random64() {
    static u64 x = 0x9E3779B97F4A7C15;
    x ^= x << 13, x ^= x >> 7, x ^= x << 17;
    return x;
}
static void fill(Regs& r, void* at) {
    for (auto& x : r.x) x = random64();
    r.x[8] = (u64)at;
    r.flags = random64() & 0xF0000000;
}
static void same(const char* name, int size, const Regs& got, const Regs& want) {
    for (int i = 0; i < 18; ++i)
        if (got.x[i] != want.x[i]) wrong(name, size, got.x[i], want.x[i]);
    if (got.flags != want.flags) wrong("flags", size, got.flags, want.flags);
}

static void compute() {
    alignas(16) u64 memory[2];
    for (auto& o : kOnes)
        for (int k = 0; k < 4; ++k)
            for (int round = 0; round < 40; ++round) {
                const int size = 1 << k, bits = 8 * size;
                const u64 mask = bits == 64 ? ~0ull : (1ull << bits) - 1;
                Regs r;
                fill(r, memory);
                const u64 was = memory[0] = random64(), old = was & mask;
                if (o.kind == CAS && round % 2) r.x[o.s] = old | (random64() & ~mask);
                Regs want = r;
                const u64 s = r.x[o.s] & mask;
                const auto sign = [&](u64 v) { return (int64_t)(v << (64 - bits)); };
                u64 now = 0;
                switch (o.kind) {
                    case ADD: now = old + s; break;
                    case CLR: now = old & ~s; break;
                    case EOR: now = old ^ s; break;
                    case SET: now = old | s; break;
                    case SWP: now = s; break;
                    case SMAX: now = sign(old) > sign(s) ? old : s; break;
                    case UMIN: now = old < s ? old : s; break;
                    case CAS: now = old == s ? r.x[o.t] : old; break;
                }
                want.x[o.kind == CAS ? o.s : o.t] = old;
                o.run[k](&r);
                same(o.name, size, r, want);
                now = (now & mask) | (was & ~mask);
                if (memory[0] != now) wrong(o.name, size, memory[0], now);
            }
    for (int round = 0; round < 40; ++round) {
        Regs r;
        fill(r, memory);
        memory[0] = random64();
        Regs want = r;
        const u64 sum = memory[0] + r.x[17];
        staddl_8(&r);
        same("staddl", 8, r, want);
        if (memory[0] != sum) wrong("staddl", 8, memory[0], sum);
        want.x[17] = sum;
        ldapr_8(&r);
        same("ldapr", 8, r, want);
        want.x[17] = sum & 0xFF;
        ldapr_1(&r);
        same("ldapr", 1, r, want);

        struct { void (*run)(Regs*); int s, t; } pairs[] = {{caspal_8, 16, 14}, {casp_8, 2, 4}};
        for (auto& p : pairs) {
            fill(r, memory);
            const u64 a = memory[0] = random64(), b = memory[1] = random64();
            if (round % 4) r.x[p.s] = a;
            if (round % 2) r.x[p.s + 1] = b;
            const bool equal = r.x[p.s] == a && r.x[p.s + 1] == b;
            want = r;
            want.x[p.s] = a, want.x[p.s + 1] = b;
            p.run(&r);
            same("casp", 16, r, want);
            if (memory[0] != (equal ? r.x[p.t] : a) || memory[1] != (equal ? r.x[p.t + 1] : b)) wrong("casp", 16, memory[0], a);
        }
        fill(r, memory);
        uint32_t half[2];
        memory[0] = random64();
        memcpy(half, memory, 8);
        if (round % 2) r.x[16] = half[0] | 0x100000000, r.x[17] = half[1];
        want = r;
        const u64 now = round % 2 ? (r.x[14] & 0xFFFFFFFF) | r.x[15] << 32 : memory[0];
        want.x[16] = half[0], want.x[17] = half[1];
        caspal_4(&r);
        same("casp", 8, r, want);
        if (memory[0] != now) wrong("casp", 8, memory[0], now);
    }
}

static inline void add(u64* at, u64 v) { asm volatile(ARCH "ldaddal %0, xzr, [%1]" : : "r"(v), "r"(at) : "memory"); }
static inline u64 compare(u64* at, u64 expected, u64 v) {
    asm volatile(ARCH "casal %0, %1, [%2]" : "+r"(expected) : "r"(v), "r"(at) : "memory");
    return expected;
}
static inline bool compare2(u64* at, u64 a, u64 b, u64 c, u64 d) {
    register u64 x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c, x3 asm("x3") = d;
    asm volatile(ARCH "caspal x0, x1, x2, x3, [%4]" : "+r"(x0), "+r"(x1) : "r"(x2), "r"(x3), "r"(at) : "memory");
    return x0 == a && x1 == b;
}
#else
static void compute() {}
static inline void add(u64* at, u64 v) { __atomic_fetch_add(at, v, __ATOMIC_SEQ_CST); }
static inline u64 compare(u64* at, u64 expected, u64 v) { return InterlockedCompareExchange64((LONG64*)at, v, expected); }
static inline bool compare2(u64* at, u64 a, u64 b, u64 c, u64 d) {
    bool equal;
    asm volatile("lock cmpxchg16b %1" : "=@ccz"(equal), "+m"(*(__int128*)at), "+a"(a), "+d"(b) : "b"(c), "c"(d) : "memory");
    return equal;
}
#endif

static struct {
    alignas(64) u64 added, compared;
    alignas(64) u64 pair[2];
} g;

static DWORD WINAPI worker(void* arg) {
    Sleep(0);
    for (u64 i = (u64)arg; i--;) {
        add(&g.added, 1);
        for (u64 was = __atomic_load_n(&g.compared, __ATOMIC_RELAXED);;) {
            const u64 is = compare(&g.compared, was, was + 3);
            if (is == was) break;
            was = is;
        }
        for (;;) {  // both halves always belong together
            const u64 a = __atomic_load_n(&g.pair[0], __ATOMIC_ACQUIRE), b = __atomic_load_n(&g.pair[1], __ATOMIC_ACQUIRE);
            if (compare2(g.pair, a, b, a + 1, b + 2)) break;
        }
    }
    return 0;
}

static void together(u64 count, bool stop) {
    int outside = 0, stops = 0, rounds = 0;
    do {  // on a busy computer all four may be done before the first of them is stopped
        memset(&g, 0, sizeof g);
        HANDLE t[4];
        for (auto& h : t) h = CreateThread(nullptr, 0, worker, (void*)count, 0, nullptr);
        while (stop && WaitForMultipleObjects(4, t, TRUE, 0) == WAIT_TIMEOUT)
            for (auto h : t) {
                if (SuspendThread(h) == (DWORD)-1) continue;
                CONTEXT c;
                c.ContextFlags = CONTEXT_FULL;
                if (GetThreadContext(h, &c)) {
#ifdef __aarch64__
                    const void* at = (void*)c.Pc;
#else
                    const void* at = (void*)c.Rip;
#endif
                    HMODULE m = nullptr;
                    ++stops;
                    outside += !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &m);
                }
                ResumeThread(h);
            }
        WaitForMultipleObjects(4, t, TRUE, INFINITE);
        for (auto h : t) CloseHandle(h);
    } while (stop && !stops && ++rounds < 50);
    const u64 n = 4 * count;
    printf("%s: %s, %s, %s\n", stop ? "four threads that are stopped again and again" : "four threads", g.added == n ? "added" : "ADDED WRONG",
           g.compared == 3 * n ? "compared" : "COMPARED WRONG", g.pair[0] == n && g.pair[1] == 2 * n ? "in pairs" : "PAIRS WRONG");
    if (stop) printf("where they were: %s\n", outside ? "NOT IN THE PROGRAM" : stops ? "in the program" : "never stopped");
}

static void* g_page;
static int g_faults;
static bool g_named;
static LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    ++g_faults;
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)e->ExceptionRecord->ExceptionAddress, &m);
    g_named = m == GetModuleHandleW(nullptr) && e->ExceptionRecord->ExceptionInformation[1] == (ULONG_PTR)g_page;
    DWORD old;
    VirtualProtect(g_page, 4096, PAGE_READWRITE, &old);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void faults() {
    g_page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void* h = AddVectoredExceptionHandler(1, on_exception);
    for (DWORD protection : {PAGE_NOACCESS, PAGE_READONLY}) {
        DWORD old;
        *(u64*)g_page = 40;
        VirtualProtect(g_page, 4096, protection, &old);
        g_faults = 0, g_named = false;
        add((u64*)g_page, 2);
        printf("%s: %d fault, %s, then %llu\n", protection == PAGE_NOACCESS ? "no access" : "read only", g_faults,
               g_named ? "at its address in the program" : "SOMEWHERE ELSE", (unsigned long long)*(u64*)g_page);
    }
    RemoveVectoredExceptionHandler(h);
}

int main(int argc, char** argv) {
    if (argc > 1) {
        const u64 n = strtoull(argv[1], nullptr, 10);
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        Sleep(0);
        for (u64 i = 0; i < n; ++i) add(&g.added, 1);
        QueryPerformanceCounter(&b);
        printf("%.1f ns each in the program\n", (b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / n);
        SRWLOCK lock = SRWLOCK_INIT;
        QueryPerformanceCounter(&a);
        for (u64 i = 0; i < n; ++i) AcquireSRWLockExclusive(&lock), ReleaseSRWLockExclusive(&lock);
        QueryPerformanceCounter(&b);
        printf("%.1f ns for a lock of Windows\n", (b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / n);
        QueryPerformanceCounter(&a);
        for (u64 i = 0; i < n; ++i) HeapFree(GetProcessHeap(), 0, HeapAlloc(GetProcessHeap(), 0, 100));
        QueryPerformanceCounter(&b);
        printf("%.1f ns for memory from the heap\n", (b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / n);
        return 0;
    }
    compute();
    printf("one by one: %s\n", g_wrong ? "WRONG" : "right");
    together(20000, false);
    together(20000, true);
    faults();
    return 0;
}
