// Data beside code that runs, written by several threads at the same moment. Windows' translator has a page with code that it has
// translated watched, and the first write there opens it. The others, stopped just before that, must not end the program (#416).
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>

static const int kThreads = 4, kRounds = 3000;
static std::atomic<int> g_round{0}, g_done{0};
static volatile int* g_data;

static DWORD WINAPI write(void* which) {
    const int me = static_cast<int>(reinterpret_cast<INT_PTR>(which));
    for (int n = 1; n <= kRounds; ++n) {
        while (g_round.load(std::memory_order_acquire) < n) YieldProcessor();
        g_data[me * 16] = g_data[me * 16] + n;
        g_done.fetch_add(1, std::memory_order_release);
    }
    return 0;
}

int main() {
#ifdef __aarch64__
    static const unsigned char kCode[] = {0x40, 0x05, 0x80, 0x52, 0xC0, 0x03, 0x5F, 0xD6};  // mov w0, 42; ret
#else
    static const unsigned char kCode[] = {0xB8, 42, 0, 0, 0, 0xC3};  // mov eax, 42; ret
#endif
    auto* page = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    memcpy(page, kCode, sizeof kCode);
    FlushInstructionCache(GetCurrentProcess(), page, sizeof kCode);
    auto* code = reinterpret_cast<int (*)()>(page);
    g_data = reinterpret_cast<volatile int*>(page + 2048);
    HANDLE threads[kThreads];
    for (int i = 0; i < kThreads; ++i) threads[i] = CreateThread(nullptr, 0, write, reinterpret_cast<void*>(static_cast<INT_PTR>(i)), 0, nullptr);
    int wrong = 0;
    for (int n = 1; n <= kRounds; ++n) {
        wrong += code() != 42;  // it is translated here, and the page is watched
        g_done = 0;
        g_round.store(n, std::memory_order_release);
        while (g_done.load(std::memory_order_acquire) < kThreads) YieldProcessor();
    }
    WaitForMultipleObjects(kThreads, threads, TRUE, INFINITE);
    int whole = 0;
    for (int i = 0; i < kThreads; ++i) whole += g_data[i * 16] == kRounds * (kRounds + 1) / 2;
    printf("%d threads of %d wrote everything, %d wrong results of the code\n", whole, kThreads, wrong);
}
