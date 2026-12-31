#pragma once
#include <ucontext.h>

#include "nt.hpp"

namespace pn {

#ifdef __x86_64__
inline void room_for_detours(u64, u64) {}
inline void room_behind(u64, u64) {}
#else

// The translator writes ARM64's ordered loads and stores for x64's memory order. Before ARMv8.4 they need aligned addresses, where x64
// does not, and each such access is a signal. Where it happens again and again, the instruction becomes a jump to a detour that
// does the same with a barrier and an ordinary access, which can be at any address.
//
// Tells of an unaligned access by the instruction at pc, which was done already.
void unaligned_again(u64 pc);
// Memory was reserved. If it is as much as the translator reserves for its code, room for detours is kept right behind it: later, the
// program's own memory is there, and nothing is free within reach of a jump.
void room_for_detours(u64 base, u64 size);
void room_behind(u64 base, u64 size);
// Whether another thread has put a detour at pc since this one's signal: then the instruction is to run again.
bool has_detour(u64 pc);
// The translator does some of x64's locked instructions, LOCK INC and ADD among them, with a load and a store that are
// exclusive, and these need aligned addresses too. Where the load stops at one that is not, it is done here, and a
// breakpoint stands in the place of its store until that is reached: not every processor stops an unaligned exclusive
// store itself. The store is then done here, and only if the memory still holds what was loaded.
bool run_unaligned_exclusive(ucontext_t* uc);
// Whether pc was such a breakpoint, or the store for which there was one.
bool run_stopped_store(ucontext_t* uc);
// Changes an instruction, whether its memory can be written or not.
void change_code(u64 at, u32 w);
// A signal can find a thread inside a detour. This brings it back to where the translator believes it to be: at the instruction, or
// behind it when its work is done. After a fault, the instruction is put back too: the translator may look at it.
void leave_detour(ucontext_t* uc, bool fault);

#endif

}  // namespace pn
