// A handle for what is drawn in a channel of DirectComposition, for other programs and DWM. Windows' desktop makes one for the blurred
// wallpaper when there are effects, and ends itself when it is told that it has one and has none. No documented function does only this,
// so this says it to the kernel as dcomp.dll does.
#include <windows.h>

#include <cstdio>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }
template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

enum : DWORD { kVisual = 180, kSurface = 41 };                  // types of resources
enum : DWORD { kLeft = 1, kTop = 2, kContent = 11, kClip = 13, kOpacity = 26, kRoot = 52 };  // what a visual has


struct Channel {
    HANDLE h = nullptr;
    DWORD* batch = nullptr;
    Channel() {
        SIZE_T size = 0x1000;
        service<LONG(NTAPI*)(HANDLE*, SIZE_T*, DWORD**)>("NtDCompositionCreateChannel")(&h, &size, &batch);
    }
    LONG say(DWORD size) {
        DWORD done;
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

// What others may do with a handle, and nothing of its name
static void about(HANDLE h) {
    struct { ULONG attributes, access, rest[12]; } basic{};
    const auto query = reinterpret_cast<LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject")));
    const LONG s = query(h, 0, &basic, sizeof basic, nullptr);
    printf("  a handle: %08lx, access %lx\n", s, basic.access);
}

// Command 9: a handle for a resource, which is written over the two numbers.
static HANDLE handle_of(Channel& c, const char* what, DWORD id, DWORD a = 0x80000000, DWORD b = 3) {
    c.batch[0] = 9, c.batch[1] = id, c.batch[2] = a, c.batch[3] = b;
    const LONG s = c.say(16);
    const bool written = c.batch[2] != a || c.batch[3] != b;
    const HANDLE h = written ? ULongToHandle(c.batch[2]) : nullptr;
    printf("%s: %08lx, %s\n", what, s, written ? "a handle is there" : "nothing is there");
    if (h) about(h);
    return h;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    constexpr DWORD kResult = 186;  // where a visual is drawn to, for others
    Channel c;
    printf("one for others: %08lx\n", c.words(2, 1, kResult, 1));
    printf("one that is not: %08lx\n", c.words(2, 2, kResult, 0));
    c.visual(3);
    const HANDLE first = handle_of(c, "its handle", 1), second = handle_of(c, "once more, with other numbers", 1, 1, 0x80);
    handle_of(c, "of the one that is not for others", 2);
    handle_of(c, "of a visual", 3);
    handle_of(c, "of none", 9);
    const auto same = reinterpret_cast<LONG(NTAPI*)(HANDLE, HANDLE)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCompareObjects")));
    printf("both are the same object: %08lx\n", same(first, second));
    printf("deleted: %08lx\n", c.drop(1));
    c.commit();
    about(first);
    HANDLE copy = nullptr;
    printf("a copy: %d\n", DuplicateHandle(GetCurrentProcess(), first, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS));
}
