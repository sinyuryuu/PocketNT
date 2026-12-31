#pragma once
// How fast the processor's counter runs (CNTVCT_EL0), which ntdll.dll reads by itself. The firmware has to say it in CNTFRQ_EL0. That of
// some phones does not, on all cores or on some: it is 0 there (Exynos 2100, probably Exynos 850), and ntdll.dll divides by it.
// So the kernel takes it from another core, or measures it where none says it, and Windows' code asks the kernel and not the processor.
#include <atomic>

#include "nt.hpp"

namespace pn {

struct Counter {  // in the session's memory
    std::atomic<u64> hz;
    std::atomic<bool> silent;  // there is a core that does not say it
};

#ifdef __x86_64__
inline void check_counter(Counter&, bool) {}
inline bool counter_silent() { return false; }
inline u64 counter_frequency() { return 0; }
#else
// At the start of each process, before it has an image. first: the session begins.
void check_counter(Counter& session, bool first);
bool counter_silent();
u64 counter_frequency();
inline u64 said_frequency() {  // by the core this runs on
    u64 v;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}
// Reads of CNTFRQ_EL0 become reads of a register that programs may not read, and trap_arm64.cpp gives the answer.
void replace_frequency_reads(u8* code, u64 bytes);
#endif

}  // namespace pn
