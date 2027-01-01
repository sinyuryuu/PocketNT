// System call registration and dispatch.
//
// Handlers register by their exported Nt* name. At startup the kernel reads the number in
// each Nt* stub exported by ntdll.dll (and later win32u.dll) to learn the
// service numbers of the Windows build it runs, so no build-specific number is hardcoded.
#pragma once
#include <atomic>
#include <cstring>
#include <string_view>

#include "image.hpp"
#include "thread.hpp"

namespace pn {

// The result goes to x0 whole: win32k services return 64-bit values (LRESULTs, handles).
using Handler = u64 (*)(Call&);

struct SyscallRegistration {
    SyscallRegistration(const char* name, Handler h);
};

// Binds every Nt* export of a loaded image that is a system call stub.
void bind_syscalls(u64 image_base, const char* image_name);

// Windows' DLLs call a service with svc #number, which the seccomp filter of trap.cpp turns into a signal. Where Linux does not pass
// every one to the filter, map_image() makes them hvc #number, which no program may use, so that it faults.
constexpr u32 kSvc = 0xD4000001, kHvc = 0xD4000002;
inline bool g_untrapped = false;
constexpr bool is_service_call(u32 insn) { return (insn & 0xFFE0001F) == kSvc || (insn & 0xFFE0001F) == kHvc; }
// Whether a function of theirs begins as one that calls a service, and which.
inline bool service_stub(u64 at, u32& number) {
#ifdef __x86_64__
    static constexpr u8 kStart[] = {0x4C, 0x8B, 0xD1, 0xB8};  // mov r10, rcx; mov eax, number
    if (std::memcmp(gp<void>(at), kStart, sizeof kStart) != 0) return false;
    std::memcpy(&number, gp<void>(at + 4), 4);
    if (number >> 16 == 1) number &= 0xFFFF;  // two have this bit (keep_from_linux in image.cpp)
    return number < 0x2000;
#else
    const u32 insn = *gp<u32>(at);
    number = insn >> 5 & 0xFFFF;
    return is_service_call(insn);
#endif
}
void dispatch_syscall(u32 ssn, Call& c);
void log_recent_syscalls(u32 count);  // the last ones, kept at -v and above
const char* syscall_name(u32 ssn);
u32 syscall_number(std::string_view name);  // of ntdll.dll

#define NTSYS(Name)                                                     \
    static ::pn::u64 sys_##Name(::pn::Call& c);                         \
    static ::pn::SyscallRegistration reg_##Name(#Name, sys_##Name);     \
    static ::pn::u64 sys_##Name([[maybe_unused]] ::pn::Call& c)

// Guest pointer helpers used by handlers.
template <typename T>
inline T* out_ptr(u64 p) { return p ? reinterpret_cast<T*>(p) : nullptr; }
inline void put_iosb(u64 iosb, NTSTATUS s, u64 info) {
    if (!iosb) return;
    auto* io = reinterpret_cast<IoStatusBlock*>(iosb);
    io->Status = s;
    io->Information = info;
}
// Whether a structure is one that wow64.dll or wow64win.dll made for the call, on the 64-bit stack, or the program's own.
inline bool programs_own(u64 p) { return g_wow && !(t_self && p >= t_self->stack_alloc && p < t_self->stack_base); }

// A handle, an address or a size for the caller, whose 32-bit variable may be what the pointer is to.
inline void put_word(u64 p, u64 v) {
    if (programs_own(p)) *gp<u32>(p) = static_cast<u32>(v);
    else *gp<u64>(p) = v;
}
inline u64 get_word(u64 p) { return programs_own(p) ? *gp<u32>(p) : *gp<u64>(p); }

// The status block of a request whose call returns before it is done. That of a 32-bit program's call is wow64.dll's, and gone
// by then: it begins with the address of the program's own, which has two fields of 32 bits.
struct LateStatus {
    u64 at = 0;
    bool narrow = false;
    void pend() {
        if (!g_wow || !at) return;
        at = *reinterpret_cast<const u32*>(at);
        narrow = true;
    }
    // The same for a request that is done when its call returns, if others may hear of it before: whoever takes the packet may use the
    // block for something else at once. wow64.dll copies its own over the program's only if it is not as it was.
    void direct() {
        if (!narrow && own()) pend();
    }
    // The program's own, also when the call is not over yet: what a routine is given, by which programs find their request. To be asked
    // for before put(), which writes over the address.
    u64 own() const { return g_wow && at && !narrow ? *reinterpret_cast<const u32*>(at) : at; }
    void put(NTSTATUS s, u64 info) const {
        if (!at) return;
        if (narrow) reinterpret_cast<u32*>(at)[1] = static_cast<u32>(info);
        else reinterpret_cast<u64*>(at)[1] = info;
        std::atomic_thread_fence(std::memory_order_release);
        *reinterpret_cast<u32*>(at) = static_cast<u32>(s);  // last: it is what programs watch
    }
};
// The full NT path named by an OBJECT_ATTRIBUTES, with RootDirectory resolved.
NTSTATUS object_path(u64 attrs, std::u16string& out);
// The same for an object that is made: with an empty name it has none, whatever directory is given.
NTSTATUS new_object_path(u64 attrs, std::u16string& out);
void ensure_namespace();  // the kernel's own directories and objects (nt/system.cpp)
// Looks at objects as NtWaitForMultipleObjects does, without waiting: st::TIMEOUT when not signaled.
bool resolve_wait_objects(const u64* handles, u32 n, std::vector<std::shared_ptr<Object>>& out);
// A wait for one of these objects by a thread that waits for messages at the same time. It has its place among those who wait for them,
// and hears of it at `seq`.
struct MessageWait {
    MessageWait(Call& c, const std::vector<std::shared_ptr<Object>>& objects, std::atomic<u32>* seq);
    ~MessageWait();
    NTSTATUS poll(Call& c, bool alertable);  // TIMEOUT: it goes on
    NTSTATUS end(NTSTATUS other);            // it ends with this, unless it has got an object by now
    Waiter waiter;
};
NTSTATUS poll_objects(Call& c, const std::vector<std::shared_ptr<Object>>& objs, bool all, bool alertable);
// Waits for one of them, or for a queued call (APC). The timeout is as NT has it: negative, in 100 ns.
NTSTATUS wait_any(Call& c, const std::vector<std::shared_ptr<Object>>& objs, i64 timeout, bool exact = false);
// Creates the CSR shared section and API port in the object namespace.
void csr_init();

// What the calls that ask about an object look at, in Windows' order: the place for the answer, the class, the length, and only then
// the handle, which has to be one that may ask (EVENT_QUERY_STATE and the others are all 1). sizes: the length of each class.
template <typename T>
std::shared_ptr<T> asked_about(Call& c, ObjType type, std::initializer_list<u32> sizes, NTSTATUS& s) {
    const u32 cls = c.arg32(1), len = c.arg32(3);
    s = len && !c.arg(2)                  ? st::ACCESS_VIOLATION
        : len && c.arg(2) & 3             ? st::DATATYPE_MISALIGNMENT
        : cls >= sizes.size()             ? st::INVALID_INFO_CLASS
        : len != sizes.begin()[cls]       ? st::INFO_LENGTH_MISMATCH
                                          : st::SUCCESS;
    if (!nt_success(s)) return nullptr;
    auto o = ref_as<T>(c.arg(0), type, s);
    constexpr u32 kMayAsk = 1 | 0x80000000 /*GENERIC_READ*/ | 0x10000000 /*GENERIC_ALL*/ | 0x02000000 /*MAXIMUM_ALLOWED*/;
    if (c.arg(0) == kCurrentProcess || c.arg(0) == kCurrentThread) s = st::OBJECT_TYPE_MISMATCH;
    if (HandleEntry e; o && handles().entry(c.arg(0), e) && !(e.access & kMayAsk)) s = st::ACCESS_DENIED, o = nullptr;
    return o;
}

}  // namespace pn
