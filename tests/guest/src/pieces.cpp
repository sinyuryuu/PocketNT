// Memory that is committed, written to and given back in many small pieces, as browsers do it: nothing of it stays, so there is always room for more.
#include <windows.h>
#include <cstdio>
#ifdef _WIN64
enum { kPieces = 40000, kSize = 40 * 1024, kEvery = 48 * 1024 };
#else  // all of them have to fit into 2 GB, beside the program
enum { kPieces = 40000, kSize = 8 * 1024, kEvery = 12 * 1024 };
#endif
static char* g_room;
static char* piece(int i) { return g_room + (SIZE_T)i * kEvery; }
static bool use(int i) {
    char* p = (char*)VirtualAlloc(piece(i), kSize, MEM_COMMIT, PAGE_READWRITE);
    if (!p || p[0] || p[kSize - 1]) return false;  // new pages are empty
    p[0] = p[kSize - 1] = 1;
    return true;
}
static bool back(int i) { return VirtualFree(piece(i), kSize, MEM_DECOMMIT); }
static bool closed(int i) {  // the gap behind it, for the program and for the system
    char c; SIZE_T n;
    return IsBadReadPtr(piece(i) + kSize, 1) && !ReadProcessMemory(GetCurrentProcess(), piece(i) + kEvery - 1, &c, 1, &n);
}
int main() {
    g_room = (char*)VirtualAlloc(0, (SIZE_T)kPieces * kEvery, MEM_RESERVE, PAGE_READWRITE);
    int n = 0;
    while (n < kPieces && use(n) && back(n)) ++n;
    printf("one after the other: %d of %d\n", n, kPieces);
    if (n < kPieces) return 1;
    // Several at a time, given back in another order.
    int bad = 0;
    for (int from = 0; from < kPieces; from += 1000) {
        for (int i = 0; i < 1000; ++i) bad += !use(from + i);
        for (int i = 0; i < 1000; ++i) bad += !back(from + i * 7 % 1000);
    }
    MEMORY_BASIC_INFORMATION m;
    VirtualQuery(g_room, &m, sizeof m);
    printf("a thousand at a time: %d failed, then %s\n", bad, m.State == MEM_RESERVE && m.RegionSize == (SIZE_T)kPieces * kEvery ? "one reserved range" : "not one range");
    // Many in use, taken in another order. Each keeps what is in it, and the gaps between them stay closed.
    enum { kMany = 20000 };
    int none = 0, lost = 0, open = 0, full = 0;
    for (int i = 0; i < kMany; ++i) { const int k = i ^ 5; if (use(k)) *(int*)(piece(k) + 8) = k; else ++none; }
    for (int i = 0; i < kMany; ++i) lost += *(int*)(piece(i) + 8) != i, open += !closed(i);
    printf("%d in use: %d failed, %d lost, %d gaps open\n", kMany, none, lost, open);
    // Every other one goes, and comes back with its gap.
    for (int i = 0; i < kMany; i += 2) back(i);
    for (int i = 0; i < kMany; i += 2) {
        full += !closed(i) || !IsBadReadPtr(piece(i), 1);
        char* p = (char*)VirtualAlloc(piece(i), kEvery, MEM_COMMIT, PAGE_READWRITE);
        for (int k = 0; p && k < kEvery; k += 4096) full += p[k] != 0;
        if (p) p[kEvery - 1] = 1; else ++full;
        lost += *(int*)(piece(i + 1) + 8) != i + 1 || !closed(i + 1);
    }
    printf("half of them given back and taken again: %d not empty, %d lost\n", full, lost);
    VirtualFree(g_room, 0, MEM_RELEASE);
    g_room = (char*)VirtualAlloc(0, (SIZE_T)kPieces * kEvery, MEM_RESERVE, PAGE_READWRITE);
    // What was given back cannot be read, and what is next to it stays.
    use(0); use(1); back(0);
    printf("beside one that is in use: %s, %d\n", IsBadReadPtr(piece(0), 1) ? "no access" : "readable", piece(1)[0]);
}
