// What depends on the processor: where registers are in a signal's context and in Windows' CONTEXT, and what trap.cpp asks of
// trap_arm64.cpp or trap_x64.cpp, of which one is compiled.
//
// The kernel is for the processor it is built for, and so is the Windows it runs. On ARM64 the programs for x64 and x86 go
// through Windows' own translators; on x64 both run as they are.
#pragma once
#include <signal.h>
#include <ucontext.h>

#include <initializer_list>
#include <string>

#include "nt.hpp"

namespace pn {

struct Call;
struct Thread;

#ifdef __x86_64__
constexpr bool kX64 = true;
constexpr u16 kMachine = 0x8664;  // IMAGE_FILE_MACHINE_AMD64
constexpr u16 kProcessorArchitecture = 9;
inline u64& greg(ucontext_t* uc, int r) { return reinterpret_cast<u64&>(uc->uc_mcontext.gregs[r]); }
inline u64& uc_pc(ucontext_t* uc) { return greg(uc, REG_RIP); }
inline u64& uc_sp(ucontext_t* uc) { return greg(uc, REG_RSP); }
inline u64& uc_frame(ucontext_t* uc) { return greg(uc, REG_RBP); }
inline u64& uc_result(ucontext_t* uc) { return greg(uc, REG_RAX); }
inline u64& ctx_pc(Context& c) { return c.Rip; }
inline u64& ctx_sp(Context& c) { return c.Rsp; }
inline u64& ctx_result(Context& c) { return c.Rax; }
#else
constexpr bool kX64 = false;
constexpr u16 kMachine = 0xAA64;  // IMAGE_FILE_MACHINE_ARM64
constexpr u16 kProcessorArchitecture = 12;
inline u64& uc_pc(ucontext_t* uc) { return reinterpret_cast<u64&>(uc->uc_mcontext.pc); }
inline u64& uc_sp(ucontext_t* uc) { return reinterpret_cast<u64&>(uc->uc_mcontext.sp); }
inline u64& uc_frame(ucontext_t* uc) { return reinterpret_cast<u64&>(uc->uc_mcontext.regs[29]); }
inline u64& uc_result(ucontext_t* uc) { return reinterpret_cast<u64&>(uc->uc_mcontext.regs[0]); }
inline u64& ctx_pc(Context& c) { return c.Pc; }
inline u64& ctx_sp(Context& c) { return c.Sp; }
inline u64& ctx_result(Context& c) { return c.X[0]; }
#endif

// The return addresses from here outwards, as far as frame pointers lead.
std::string cpu_callers(ucontext_t* uc, int most);

// A thread's registers when it begins: at RtlUserThreadStart(start, param).
void cpu_first_context(Context& c, const Thread& th);
// What `from` has of a context, as its flags say, over the same in `to`.
void merge_context(const Context& from, Context& to);

// CONTEXTs in a program's memory. They can be longer than Context where the processor has more registers.
void read_context(ucontext_t* uc, u64 from);                     // the thread goes on with it
void write_context(ucontext_t* uc, u64 to, u32 flags, u64 result);  // the thread's own, once its call has returned `result`

// ---- between trap.cpp and the processor's part of it ----

enum class StackGrowth;  // vm.hpp
struct Fault {
    int sig, code;
    u64 at;  // the address that could not be accessed
    bool write, execute;
    StackGrowth grown;
    bool guarded;  // it was a guard page, which it is no more
};

// Before anything of the kernel runs in a signal's handler.
#ifdef __x86_64__
#define ENTER_HOST() do {} while (0)
#else
// Windows keeps the TEB in x18. The kernel is built with x18 reserved, but libc may be built with a shadow call stack that uses it,
// so host code entered from Windows code gets its own x18 area. The signal return restores the Windows value.
u64* host_x18();
#define ENTER_HOST()                                                 \
    do {                                                             \
        u64* scs_ = host_x18();                                      \
        asm volatile("mov x18, %0" ::"r"(scs_) : "memory");          \
    } while (0)
#endif

bool host_pc(u64 pc);  // code of the kernel's, or Linux's

// Signals' handlers. In a process of a 32-bit program each begins with a piece of assembly on x64 (enter_x64.S).
void handle_signal(int sig, void (*handler)(int, siginfo_t*, void*), int flags);
void cpu_runs_x86();                          // this process does; before the program's first instruction
void cpu_signal_stack(void* stack);           // what the piece of assembly finds at its top
bool cpu_lost_segment(int sig, ucontext_t* uc);  // a fault only because FS or GS had lost its base: it has it again
// The registers of a thread that is in its 32-bit code, as a CONTEXT of x86 (its parts that ContextFlags names, for the second).
bool cpu_x86_context(Thread& th, u8* context);
bool cpu_set_x86_context(Thread& th, const u8* context);
constexpr size_t kAltStack = 512 * 1024, kAltStackTop = 64;  // a signal stack, aligned to its size, and what is kept at its top

void cpu_thread_init(Thread& th);                 // before it runs Windows' code
void cpu_describe(int sig, const siginfo_t* si, ucontext_t* uc, Fault& f);  // at, write and execute
bool cpu_service_fault(int sig, ucontext_t* uc);  // a system call that arrives as a fault: uc is then as after a call
bool cpu_service(ucontext_t* uc, u32& number);    // the number of the service that is called
bool cpu_pass_over(ucontext_t* uc);               // the kernel's instruction is not to be done: see pass_over()
void cpu_leave_patches(ucontext_t* uc, bool fault);  // the program is nowhere it does not know of
bool cpu_translated_write(ucontext_t* uc, u64 at);   // a write to a page that was write-protected for the translator: done
void cpu_exception(ucontext_t* uc, Fault& f);        // the program's own fault
void cpu_before_return(ucontext_t* uc);              // to the program, at the end of a call
void cpu_after_stop(ucontext_t* uc);                 // and of a stop
void dump_registers(ucontext_t* uc);

// While the kernel does the work of an instruction for the program, a fault is the program's: this does not return then.
bool cpu_standing();
bool cpu_stand_fault(const siginfo_t* si, int sig, u64 at);

// Makes the stack for KiUserCallbackDispatcher; returns the stack pointer, or 0.
u64 cpu_callback_stack(Call& c, u32 api, const void* in, u32 len);
[[noreturn]] void cpu_enter_callback(Call& c, u64 sp);
[[noreturn]] void cpu_enter_function(Call& c, u64 fn, std::initializer_list<u64> args);
[[noreturn]] void cpu_enter_thread(Thread& th, const Context& first);

// A thread in code that only a translator can stop.
u32* doorbell(const Thread& th);
bool translating(const Thread& th, ucontext_t* uc);
bool cpu_going_to_translator(ucontext_t* uc);

int set_signal_stack_old(const stack_t& ss);  // on a Linux without SS_AUTODISARM
bool cpu_misses_calls();                      // seccomp's filter does not see every system call
extern volatile u64 g_probe;                  // where its test makes a system call; 0 once it was seen

}  // namespace pn
