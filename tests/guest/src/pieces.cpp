// Memory that is committed, written to and given back in many small pieces, as browsers do it: nothing of it stays, so there is always room for more.
#include <windows.h>
#include <cstdio>
enum { kPieces = 40000, kSize = 40 * 1024, kEvery = 48 * 1024 };
static char* g_room;
static char* piece(int i) { return g_room + (SIZE_T)i * kEvery; }
static bool use(int i) {
    char* p = (char*)VirtualAlloc(piece(i), kSize, MEM_COMMIT, PAGE_READWRITE);
    if (!p || p[0] || p[kSize - 1]) return false;  // new pages are empty
    p[0] = p[kSize - 1] = 1;
    return true;
}
static bool back(int i) { return VirtualFree(piece(i), kSize, MEM_DECOMMIT); }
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
    // What was given back cannot be read, and what is next to it stays.
    use(0); use(1); back(0);
    printf("beside one that is in use: %s, %d\n", IsBadReadPtr(piece(0), 1) ? "no access" : "readable", piece(1)[0]);
}
