// Room for a stack that ntdll asks the kernel for (ProcessThreadStackAllocation): the answer is where it is, or an error. 32-bit
// programs get addresses of their own, however full those are.
#include <windows.h>
#include <winternl.h>

#include <cstdio>
#include <initializer_list>

struct Room {
    SIZE_T reserve, zero_bits;
    void* base;
};

static NTSTATUS ask(Room& r) { return NtSetInformationProcess(GetCurrentProcess(), ProcessThreadStackAllocation, &r, sizeof r); }

// Success with all of the room at a place that the program can have, or an error and no place.
static bool true_answer(SIZE_T size, bool& got) {
    Room r{size, 0, nullptr};
    got = ask(r) >= 0;
    if (!got) return !r.base;
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    MEMORY_BASIC_INFORMATION m{};
    const bool right = VirtualQuery(r.base, &m, sizeof m) && m.State == MEM_RESERVE && m.AllocationBase == r.base && m.RegionSize >= size &&
                       static_cast<char*>(r.base) + (size - 1) <= system.lpMaximumApplicationAddress;
    return VirtualFree(r.base, 0, MEM_RELEASE) && right;
}

// All addresses of a 32-bit program are taken, then 1 MB of them is free. Others have too many to take.
static bool right_when_full() {
#ifndef _WIN64
    constexpr SIZE_T kSize = 0x100000;
    static void* taken[4096];
    int n = 0;
    void* gap = VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS);
    for (SIZE_T size = 0x40000000; size >= 0x10000; size /= 2)
        while (n < 4096 && (taken[n] = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS))) ++n;
    Room before{kSize, 0, nullptr}, there{kSize, 0, nullptr}, after{kSize, 0, nullptr};
    const NTSTATUS full = ask(before);
    VirtualFree(gap, 0, MEM_RELEASE);
    const NTSTATUS free = ask(there), again = ask(after);
    while (n) VirtualFree(taken[--n], 0, MEM_RELEASE);
    return full < 0 && !before.base && free >= 0 && there.base == gap && again < 0 && !after.base;
#else
    return true;
#endif
}

int main() {
    void* seen[2];
    for (auto& at : seen) {
        Room r{0x100000, 0, nullptr};
        const NTSTATUS s = ask(r);
        MEMORY_BASIC_INFORMATION m{};
        VirtualQuery(r.base, &m, sizeof m);
        printf("%lx: a place %d, reserved %d, %lu KB, at its start %d\n", s, r.base != nullptr, m.State == MEM_RESERVE,
               static_cast<unsigned long>(m.RegionSize >> 10), m.AllocationBase == r.base);
        at = r.base;
    }
    printf("two places: %d\n", seen[0] != seen[1]);
    char* top = static_cast<char*>(seen[0]) + 0xFF000;
    printf("usable: %d\n", seen[0] && VirtualAlloc(top, 0x1000, MEM_COMMIT, PAGE_READWRITE) == top && (*top = 1));
    Room r{0x100000, 0, nullptr};
    printf("too short: %lx\n", NtSetInformationProcess(GetCurrentProcess(), ProcessThreadStackAllocation, &r, 4));
    bool got;
    for (SIZE_T size : {SIZE_T(1), SIZE_T(0x10001), SIZE_T(0x7FFE0000), SIZE_T(0x7FFFFFFF)}) {
        const bool right = true_answer(size, got);
        printf("%lx bytes: a true answer %d\n", static_cast<unsigned long>(size), right);
    }
    const bool right = true_answer(~SIZE_T(0), got);
    printf("more than there is: a true answer %d, room %d\n", right, got);
    printf("a full program: true answers %d\n", right_when_full());
}
