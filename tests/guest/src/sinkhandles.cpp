// Input sinks of DirectComposition: a visual gets one by its handle, and then the input in it goes to the sink's window. What the command
// answers when that is no sink, or one that another visual has. WinUI 3 (Windows App SDK) gives its window one so. No documented function
// does that, so this says it to the kernel. It opens no window that is seen, and waits for no input.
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
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr), surface = nullptr;
    DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &surface);
    const HWND w = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    // For each of four kinds of input: what gets it (2: a window), and that.
    auto make = [](const char* what, HWND first, HWND second, HWND others) {
        struct Entry {
            DWORD_PTR kind, window;
            DWORD64 more[5];
        };
        struct {
            DWORD64 size;
            Entry all[4];
        } d = {sizeof d, {{2, HandleToULong(first)}, {2, HandleToULong(second)}, {2, HandleToULong(others)}, {2, HandleToULong(others)}}};
        for (Entry& e : d.all)
            if (e.window == 1) e = {};
        HANDLE h = nullptr;
        printf("%s: %08lx\n", what, service<LONG(NTAPI*)(void*, HANDLE*)>("NtCreateCompositionInputSink")(&d, &h));
        return h;
    };
    const HWND wrong = reinterpret_cast<HWND>(ULongToHandle(0x12344)), none = reinterpret_cast<HWND>(ULongToHandle(1));
    const HANDLE sink = make("a sink", w, w, w), other = make("a sink", w, w, w);
    make("  for nothing", none, none, none), make("  for the first alone", w, none, none), make("  for the second alone", none, w, none);
    make("  for no window", nullptr, nullptr, nullptr), make("  for a wrong one", wrong, wrong, wrong);
    make("  the first one is wrong", wrong, w, w), make("  the second one is wrong", w, wrong, w), make("  the others are wrong", w, w, wrong);
    Channel c, second;
    for (DWORD i = 1; i < 6; ++i) c.visual(i);
    second.visual(1);
    auto give = [](Channel& c, DWORD id, HANDLE h) {
        c.batch[0] = 22, c.batch[1] = id, c.handle(2, h);
        return c.say(16);
    };
    tell("one that is none", give(c, 1, ULongToHandle(0x12340)), c);
    tell("an event", give(c, 1, event), c);
    tell("a surface", give(c, 1, surface), c);
    tell("no handle", give(c, 1, nullptr), c);
    tell("for a visual that is not there", give(c, 9, sink), c);
    c.surface(8, nullptr);
    tell("for a surface", give(c, 8, sink), c);
    tell("a sink", give(c, 1, sink), c);
    tell("  once more", give(c, 1, sink), c);
    tell("  for another visual", give(c, 2, sink), c);
    tell("  in another channel", give(second, 1, sink), second);
    tell("  a wrong one in its place", give(c, 1, event), c);
    tell("  for another visual", give(c, 2, sink), c);
    tell("  another one in its place", give(c, 1, other), c);
    tell("  for another visual", give(c, 2, sink), c);
    tell("  taken away", give(c, 2, nullptr), c);
    tell("  for another visual", give(c, 3, sink), c);
    tell("the visual is dropped", c.drop(3), c);
    tell("  for another visual", give(c, 4, sink), c);
    c.child(5, 4), c.commit();
    tell("the visual is dropped, and is still a child", c.drop(4), c);
    tell("  for another visual", give(c, 2, sink), c);
    tell("a commit", c.commit(), c);
    tell("  for another visual", give(c, 2, sink), c);
    DestroyWindow(w);
    tell("its window is gone", give(c, 1, other), c);
}
