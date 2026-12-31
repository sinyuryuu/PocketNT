// No touch screen and no pen: the count says so, also to a program that does not look at the answer.
#include <windows.h>

#include <cstdio>

int main() {
    UINT32 n = 0xCCCCCCCC;
    BOOL ok = GetPointerDevices(&n, nullptr);
    printf("pointer devices: %d, %u\n", ok != 0, n);
    POINTER_DEVICE_INFO some[2];
    n = 2;
    ok = GetPointerDevices(&n, some);
    printf("with room for two: %d, %u\n", ok != 0, n);
    printf("touches at once: %d\n", GetSystemMetrics(SM_MAXIMUMTOUCHES));
}
