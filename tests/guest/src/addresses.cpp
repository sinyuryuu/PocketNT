// Code runs wherever a program can have it: each free page below 4 GB gets a function that returns where it is. In 32-bit programs
// one page was different, on each installation another one: the translator took it for its own.
#include <windows.h>

#include <cstdio>
#include <cstring>

int main() {
    unsigned long pages = 0, right = 0;
    for (ULONGLONG at = 0x10000; at < 0xFFFF0000; at += 0x10000) {
        void* there = reinterpret_cast<void*>(static_cast<ULONG_PTR>(at));
        BYTE* block = static_cast<BYTE*>(VirtualAlloc(there, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        if (!block) continue;  // something else is there
        for (BYTE* f = block + 0x800; f < block + 0x10000; f += 0x1000) {
            const DWORD self = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(f));
#ifdef __aarch64__
            const DWORD code[] = {0x52800000 | (self & 0xFFFF) << 5, 0x72A00000 | self >> 16 << 5, 0xD65F03C0};  // mov w0, self; ret
            memcpy(f, code, sizeof code);
            FlushInstructionCache(GetCurrentProcess(), f, sizeof code);
#else
            f[0] = 0xB8, memcpy(f + 1, &self, sizeof self), f[5] = 0xC3;  // mov eax, self; ret
#endif
            ++pages, right += reinterpret_cast<DWORD (*)()>(f)() == self;
        }
        VirtualFree(block, 0, MEM_RELEASE);
    }
    printf("more than 1 GB: %d, all of them right: %d\n", pages > 1 << 18, right == pages);
}
