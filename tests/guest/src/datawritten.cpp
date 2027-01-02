// What VirtualProtect says a page of a program's data was, once the program has written to it.
#include <windows.h>
#include <cstdio>

alignas(4096) static volatile unsigned char data[2 * 4096] __attribute__((section(".pntown"))) = {17};

int main() {
    data[5] = 42;
    DWORD old = 0;
    auto* p = const_cast<unsigned char*>(data);
    BOOL ok = VirtualProtect(p, 4096, PAGE_READONLY, &old);
    std::printf("written, then read-only: %d, was %lx\n", ok, old);
    ok = VirtualProtect(p, 4096, old, &old);
    std::printf("back again: %d, was %lx\n", ok, old);
    data[6] = 43;
    std::printf("data: %d %d %d\n", data[0], data[5], data[6]);
}
