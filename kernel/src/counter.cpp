#ifdef __aarch64__
#include "counter.hpp"

#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "log.hpp"

namespace pn {

static u64 g_frequency = 0;
static bool g_silent = false;

u64 counter_frequency() { return g_frequency; }

bool counter_silent() { return g_silent; }

// Against the clock.
static u64 measure() {
    struct Moment {
        u64 count, ns;
    };
    auto now = [] {
        Moment best{};
        for (u64 k = 0, least = ~0ull; k < 20; ++k) {  // the one that was interrupted least
            timespec t;
            u64 before, after;
            asm volatile("isb; mrs %0, cntvct_el0" : "=r"(before));
            clock_gettime(CLOCK_MONOTONIC_RAW, &t);
            asm volatile("isb; mrs %0, cntvct_el0" : "=r"(after));
            if (after - before >= least) continue;
            least = after - before;
            best = {before + least / 2, static_cast<u64>(t.tv_sec) * 1'000'000'000 + static_cast<u64>(t.tv_nsec)};
        }
        return best;
    };
    const Moment a = now();
    usleep(50'000);
    const Moment b = now();
    // Counters run at whole kHz.
    return static_cast<u64>(static_cast<double>(b.count - a.count) * 1e6 / static_cast<double>(b.ns - a.ns) + 0.5) * 1000;
}

struct First {
    Counter& session;
    bool& silent;
};

static void* ask_every_core(void* p) {
    auto& f = *static_cast<First*>(p);
    u64 hz = said_frequency();
    cpu_set_t all, one;
    if (sched_getaffinity(0, sizeof all, &all) != 0) CPU_ZERO(&all);
    for (int k = 0; k < CPU_SETSIZE; ++k) {
        if (!CPU_ISSET(k, &all)) continue;
        CPU_ZERO(&one);
        CPU_SET(k, &one);
        if (sched_setaffinity(0, sizeof one, &one) != 0) continue;
        if (const u64 v = said_frequency()) hz = v;
        else f.silent = true;
    }
    f.session.hz = hz ? hz : measure();
    return nullptr;
}

static void say_why_no_thread(int why) {
    fprintf(stderr, "no first thread: %s\n", strerror(why));
    // A thread needs room for its stack, and one more in the count of the user's.
    for (const size_t size : {size_t{1} << 16, size_t{1} << 20, size_t{1} << 23}) {
        void* p = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        fprintf(stderr, "room for %zu KB: %s, at %p\n", size >> 10, p == MAP_FAILED ? strerror(errno) : "yes", p);
        if (p != MAP_FAILED) munmap(p, size);
    }
    rlimit tasks{}, space{};
    getrlimit(RLIMIT_NPROC, &tasks);
    getrlimit(RLIMIT_AS, &space);
    fprintf(stderr, "limits: %llu threads, %llu bytes of addresses\n", static_cast<unsigned long long>(tasks.rlim_cur),
            static_cast<unsigned long long>(space.rlim_cur));
    if (FILE* m = fopen("/proc/self/maps", "re")) {
        char line[512];
        for (int k = 0; k < 200 && fgets(line, sizeof line, m); ++k) fprintf(stderr, "map: %s", line);
        fclose(m);
    }
}

void check_counter(Counter& session, bool first) {
    // A core that is off when the session begins, or not for this app, is found out by the first process that starts on it.
    bool silent = !said_frequency();
    if (first) {
        // On a thread of its own, since a thread that has once chosen its cores does not get back all that it had.
        First f{session, silent};
        pthread_t th;
        // The first thread of a session: on a phone that has none to give (#1461), its log says what is short.
        const bool none = getenv("POCKETNT_NO_FIRST_THREAD");  // for tests
        if (const int why = none ? EAGAIN : pthread_create(&th, nullptr, ask_every_core, &f)) {
            say_why_no_thread(why);
            cpu_set_t all;
            const bool known = sched_getaffinity(0, sizeof all, &all) == 0;
            ask_every_core(&f);
            if (known) sched_setaffinity(0, sizeof all, &all);
        } else {
            pthread_join(th, nullptr);
        }
    }
    if (silent && !session.silent.exchange(true))
        logf("[boot] not every core says how fast its counter is: %llu Hz", static_cast<unsigned long long>(session.hz));
    g_frequency = session.hz;
    g_silent = session.silent;
}

void replace_frequency_reads(u8* code, u64 bytes) {
    for (u64 at = 0; at + 4 <= bytes; at += 4) {
        u32 w;
        std::memcpy(&w, code + at, 4);
        if ((w & ~31u) != 0xD53BE000) continue;  // mrs xT, cntfrq_el0
        w = 0xD538E100 | (w & 31);               // mrs xT, cntkctl_el1
        std::memcpy(code + at, &w, 4);
    }
}

}  // namespace pn
#endif
