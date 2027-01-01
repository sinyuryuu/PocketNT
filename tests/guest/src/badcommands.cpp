// What the commands of DirectComposition answer when something is not there: a handle that is none or is for something else, a resource
// that nobody made. dcomp.dll ends such a program or gives the error on, and so it has to be one. No documented function gives the
// commands, so this says them to the kernel as dcomp.dll does. It opens no window.
#include <windows.h>

#include <dcomp.h>

#include <cstdio>
#include <initializer_list>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }
template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

enum : DWORD { kVisual = 180, kSurface = 41 };                  // types of resources
enum : DWORD { kLeft = 1, kContent = 11, kClip = 13, kRoot = 52 };  // what a visual has

struct Channel {
    HANDLE h = nullptr;
    DWORD* batch = nullptr;
    Channel() {
        SIZE_T size = 0x1000;
        service<LONG(NTAPI*)(HANDLE*, SIZE_T*, DWORD**)>("NtDCompositionCreateChannel")(&h, &size, &batch);
    }
    DWORD done = 0;
    LONG say(DWORD size) {
        BOOLEAN gone;
        return service<LONG(NTAPI*)(HANDLE, DWORD, DWORD*, BOOLEAN*)>("NtDCompositionProcessChannelBatchBuffer")(h, size, &done, &gone);
    }
    // A handle has 64 bits in a command, in those of 32-bit programs, too.
    void handle(DWORD at, HANDLE h) { batch[at] = HandleToULong(h), batch[at + 1] = 0; }
    LONG words(DWORD a, DWORD b, DWORD c = 0, DWORD d = 0, DWORD e = 0, DWORD size = 16) { return batch[0] = a, batch[1] = b, batch[2] = c, batch[3] = d, batch[4] = e, say(size); }
    LONG visual(DWORD id) { return words(2, id, kVisual); }
    LONG drop(DWORD id) { return words(4, id, 0, 0, 0, 8); }
    LONG refer(DWORD id, DWORD what, DWORD other) { return words(16, id, what, other); }
    LONG child(DWORD id, DWORD other) { return words(20, id, other, 1, 0, 20); }
    LONG number(DWORD id, DWORD what, float v) { return words(12, id, what, *reinterpret_cast<DWORD*>(&v)); }
    LONG open(DWORD id, HANDLE of, DWORD type, DWORD place) { return batch[0] = 3, batch[1] = id, handle(2, of), batch[4] = type, batch[5] = place, say(24); }
    LONG clip(DWORD id, float l, float t, float r, float b) {
        batch[0] = 15, batch[1] = id, batch[2] = kClip, batch[3] = 16;
        const float v[4] = {l, t, r, b};
        CopyMemory(batch + 4, v, 16);
        return say(32);
    }
    void surface(DWORD id, HANDLE of) {
        words(2, id, kSurface);
        batch[0] = 13, batch[1] = id, batch[2] = batch[3] = 0, handle(4, of);
        say(24);
    }
    LONG commit() {
        DWORD id, more;
        const LONG s = service<LONG(NTAPI*)(HANDLE, DWORD*, DWORD*, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR)>("NtDCompositionCommitChannel")(h, &id, &more, 0, 0, 0, 0, 0);
        if (s) printf("(commit %08lx) ", s);
        return s;
    }
    LONG release() {
        DWORD64 gone = 0;
        return service<LONG(NTAPI*)(HANDLE, DWORD64*)>("NtDCompositionReleaseAllResources")(h, &gone);
    }
    LONG destroy() { return service<LONG(NTAPI*)(HANDLE)>("NtDCompositionDestroyChannel")(h); }
};

static void tell(const char* what, LONG s, const Channel& c) { printf("%s: %08lx, %lu done\n", what, s, c.done); }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr), shared = nullptr, surface = nullptr;
    service<LONG(NTAPI*)(DWORD, HANDLE*)>("NtDCompositionCreateSharedResourceHandle")(kVisual, &shared);
    DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &surface);
    const HANDLE none = ULongToHandle(0x12340);
    {
        puts("to open what is shared");
        Channel c;
        DWORD id = 10;
        const struct { const char* name; HANDLE h; } all[] = {{"no handle", nullptr}, {"none", none}, {"an event", event}, {"a surface", surface}};
        for (auto& i : all)
            for (DWORD place : {0u, 1u}) {
                tell(i.name, c.open(++id, i.h, kVisual, place), c);
                tell("  and no root for it", c.refer(id, kRoot, 0), c);
            }
        tell("a visual", c.open(++id, shared, kVisual, 0), c);
        tell("  and no root for it", c.refer(id, kRoot, 0), c);
        tell("the visual once more", c.open(++id, shared, kVisual, 0), c);
        tell("  and no root for it", c.refer(id, kRoot, 0), c);
    }
    {
        puts("what a surface is for");
        Channel c;
        const struct { const char* name; HANDLE h; } all[] = {{"no handle", nullptr}, {"none", none}, {"an event", event}, {"a visual", shared}, {"a surface", surface}};
        DWORD id = 0;
        for (auto& i : all) {
            c.words(2, ++id, kSurface);
            c.batch[0] = 13, c.batch[1] = id, c.batch[2] = c.batch[3] = 0, c.handle(4, i.h);
            tell(i.name, c.say(24), c);
        }
    }
    {
        puts("a resource that is not there");
        Channel c;
        c.visual(1), c.visual(2);
        tell("a whole number", c.words(11, 9, kLeft, 0, 0, 24), c);
        tell("a number", c.number(9, kLeft, 1), c);
        tell("a handle", c.words(13, 9, 0, 0, 0, 24), c);
        tell("some bytes", c.clip(9, 0, 0, 1, 1), c);
        tell("a reference", c.refer(9, kContent, 0), c);
        tell("a list", c.words(17, 9, 1, 0), c);
        tell("a movement", c.words(18, 9, kLeft, 0), c);
        tell("a child", c.child(9, 1), c);
        tell("no children", c.words(23, 9, 0, 0, 0, 12), c);
        tell("to drop it", c.drop(9), c);
        tell("  twice", c.drop(9), c);
        puts("another one that is not there");
        tell("a reference to it", c.refer(1, kContent, 9), c);
        tell("a movement by it", c.words(18, 1, kLeft, 9), c);
        tell("a child", c.child(1, 9), c);
        tell("a child, in front of it", c.words(20, 1, 2, 1, 9, 20), c);
        tell("to take a child away", c.words(23, 1, 9, 0, 0, 12), c);
        tell("  one that is not a child", c.words(23, 1, 2, 0, 0, 12), c);
        tell("itself as a child", c.child(1, 1), c);
        puts("numbers that are taken");
        tell("the same once more", c.visual(1), c);
        tell("nothing", c.visual(0), c);
        c.batch[0] = 4, c.batch[1] = 2, c.batch[2] = 2, c.batch[3] = 2, c.batch[4] = kVisual, c.batch[5] = 0;
        tell("dropped and made in one batch", c.say(24), c);
        tell("the first again", c.number(1, kLeft, 1), c);
        tell("a commit", c.commit(), c);
    }
    {
        puts("one parent for each");
        Channel c;
        for (DWORD i = 1; i < 9; ++i) c.visual(i);
        auto add = [&](DWORD parent, DWORD child) { return c.words(20, parent, child, 0, 0, 20); };
        auto take = [&](DWORD parent, DWORD child) { return c.words(23, parent, child, 0, 0, 12); };
        tell("a child", add(1, 2), c);
        tell("  once more", add(1, 2), c);
        tell("  for another", add(3, 2), c);
        tell("  taken from the other", take(3, 2), c);
        tell("  taken away", take(1, 2), c);
        tell("  twice", take(1, 2), c);
        tell("  for another now", add(3, 2), c);
        tell("behind one that is no child", c.words(20, 1, 4, 1, 5, 20), c);
        tell("itself", add(4, 4), c);
        tell("  taken away", take(4, 4), c);
        tell("the parent is dropped", c.drop(3), c);
        tell("  for another", add(1, 2), c);
        tell("all are taken away", take(1, 0), c);
        tell("  for another", add(6, 2), c);
        tell("the child is dropped", c.drop(2), c);
        tell("  taken away", take(6, 2), c);
        tell("a commit", c.commit(), c);
    }
    {
        puts("a list, of a group of transforms");
        constexpr DWORD kGroup = 173;
        Channel c;
        for (DWORD i = 1; i < 4; ++i) c.words(2, i, kGroup);
        auto list = [&](DWORD n, DWORD one, DWORD other) {
            DWORD* b = c.batch;
            b[0] = 17, b[1] = 1, b[2] = 1, b[3] = n, b[4] = one, b[5] = other;
            return c.say(16 + n * 4);
        };
        tell("of two", list(2, 2, 3), c);
        tell("of none", list(0, 0, 0), c);
        tell("one is not there", list(2, 2, 9), c);
        tell("one is nothing", list(2, 0, 2), c);
    }
    {
        puts("three commands, of which the second one fails");
        Channel c;
        c.visual(1);
        DWORD* b = c.batch;
        b[0] = 2, b[1] = 2, b[2] = kVisual, b[3] = 0, b[4] = 12, b[5] = 9, b[6] = kLeft, b[7] = 0, b[8] = 2, b[9] = 3, b[10] = kVisual, b[11] = 0;
        tell("together", c.say(48), c);
        tell("the first has been done", c.number(2, kLeft, 1), c);
        tell("the third has not", c.number(3, kLeft, 1), c);
        tell("a commit", c.commit(), c);
    }
}
