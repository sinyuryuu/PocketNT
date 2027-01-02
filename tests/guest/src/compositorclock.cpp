// DCompositionWaitForCompositorClock: a program that draws its own pictures, as WinUI 3 (Windows App SDK) does, makes one each time it
// returns. It waits for the next picture, for one of some handles or for a time, whatever comes first.
#include <windows.h>

#include <cstdio>

static DWORD(WINAPI* g_wait)(UINT, const HANDLE*, DWORD);
static double now() {
    LARGE_INTEGER t, second;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&second);
    return t.QuadPart * 1000. / second.QuadPart;
}
static void wait(const char* what, UINT n, const HANDLE* h, DWORD ms) { printf("%s: %08lx\n", what, g_wait(n, h, ms)); }
static void CALLBACK call(ULONG_PTR) { puts("  (a queued call)"); }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_wait = reinterpret_cast<decltype(g_wait)>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"dcomp.dll"), "DCompositionWaitForCompositorClock")));
    if (!g_wait) return puts("no such function"), 1;
    HANDLE off = CreateEventW(nullptr, TRUE, FALSE, nullptr), on = CreateEventW(nullptr, TRUE, TRUE, nullptr), once = CreateEventW(nullptr, FALSE, TRUE, nullptr);
    const HANDLE three[] = {off, on, on}, nobody[] = {reinterpret_cast<HANDLE>(0x12340)};
    HANDLE many[33];
    for (HANDLE& h : many) h = off;
    wait("the next picture", 0, nullptr, INFINITE);
    wait("no time", 0, nullptr, 0);
    wait("a second", 0, nullptr, 1000);
    wait("one that is not set", 1, three, INFINITE);
    wait("the second is set", 2, three, INFINITE);
    wait("the last two, and no time", 3, three, 0);
    wait("one that resets itself", 1, &once, INFINITE);
    printf("  it is %s\n", WaitForSingleObject(once, 0) ? "used up" : "still set");
    wait("no handle", 1, nobody, INFINITE);
    QueueUserAPC(call, GetCurrentThread(), 0);
    wait("a queued call", 0, nullptr, INFINITE);
    wait("32 of them", 32, many, INFINITE);
    wait("33", 33, many, INFINITE);
    double t = now();
    for (int i = 0; i < 60; ++i) g_wait(0, nullptr, INFINITE);
    t = (now() - t) / 60;  // a remote desktop has 32 in a second
    printf("sixty pictures: %s\n", t < 3 ? "no wait" : t < 50 ? "as a screen has them" : "slow");
}
