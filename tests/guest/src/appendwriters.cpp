// Several writers at the end of one file, as those of a log: whoever opened it, in whatever thread or process, no record is written over
// another. A handle with FILE_APPEND_DATA and no FILE_WRITE_DATA writes there whatever offset it is given, and so does any handle with
// the offset -1. Go, Rust and libuv append in the first way, Java in the second.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static const char *g_file = "c:\\t\\appendwriters.txt";
static constexpr int kRecords = 2000, kLength = 32;
static constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE;
static HANDLE g_go;

static HANDLE open(DWORD access, DWORD how = OPEN_EXISTING, DWORD flags = 0) {
    return CreateFileA(g_file, access, kShare, nullptr, how, flags, nullptr);
}
static void empty() { CloseHandle(open(GENERIC_WRITE, CREATE_ALWAYS)); }

// At `offset`, or where the handle is without one. True if all of it was written.
static bool write(HANDLE h, const char *text, DWORD n, const LONGLONG *offset = nullptr) {
    OVERLAPPED o{};
    if (offset) o.Offset = static_cast<DWORD>(*offset), o.OffsetHigh = static_cast<DWORD>(*offset >> 32);
    DWORD done = 0;
    return WriteFile(h, text, n, &done, offset ? &o : nullptr) && done == n;
}
static const LONGLONG kEnd = -1, kStart = 0;

// What one writer does: its records are "N 01234 ......\n", 32 bytes each.
enum Way { Append, End };
static void records(HANDLE h, int writer, Way way) {
    WaitForSingleObject(g_go, 30000);
    for (int i = 0; i < kRecords; ++i) {
        char text[kLength + 1];
        snprintf(text, sizeof text, "%d %05d %.*s\n", writer, i, kLength - 9, "........................");
        if (!write(h, text, kLength, way == End ? &kEnd : nullptr)) return (void)printf("a write failed: error %lu\n", GetLastError());
    }
}

static void check(const char *what, int writers) {
    HANDLE h = open(GENERIC_READ);
    const DWORD size = GetFileSize(h, nullptr), room = static_cast<DWORD>(writers * kRecords * kLength);
    char *all = static_cast<char *>(calloc(room + 1, 1));
    unsigned char *seen = static_cast<unsigned char *>(calloc(static_cast<size_t>(writers) * kRecords, 1));
    DWORD n = 0;
    ReadFile(h, all, room, &n, nullptr);
    CloseHandle(h);
    int good = 0;
    for (DWORD at = 0; at + kLength <= n; at += kLength) {
        const int w = all[at] - '0', i = atoi(all + at + 2);
        if (w < 0 || w >= writers || i < 0 || i >= kRecords || all[at + kLength - 1] != '\n') continue;
        good += !seen[w * kRecords + i]++;
    }
    printf("%s: %d of %d records, %lu of %lu bytes\n", what, good, writers * kRecords, size, room);
    free(seen);
    free(all);
}

struct Writer { HANDLE file; int number; Way way; };
static DWORD WINAPI thread(void *p) {
    const auto &w = *static_cast<Writer *>(p);
    records(w.file, w.number, w.way);
    return 0;
}

static constexpr int kThreads = 4;
static void threads(const char *what, const Way (&ways)[kThreads]) {
    empty();
    ResetEvent(g_go);
    Writer w[kThreads];
    HANDLE t[kThreads];
    for (int i = 0; i < kThreads; ++i) {
        w[i] = {open(ways[i] == Append ? FILE_APPEND_DATA : GENERIC_WRITE), i, ways[i]};
        t[i] = CreateThread(nullptr, 0, thread, &w[i], 0, nullptr);
    }
    SetEvent(g_go);
    if (WaitForMultipleObjects(kThreads, t, TRUE, 60000) != WAIT_OBJECT_0) puts("the threads do not end");
    for (int i = 0; i < kThreads; ++i) CloseHandle(t[i]), CloseHandle(w[i].file);
    check(what, kThreads);
}

static HANDLE ready(int child) {
    char name[32];
    snprintf(name, sizeof name, "appendwriters %d", child);
    return CreateEventA(nullptr, TRUE, FALSE, name);
}

// Three children and this process. The last child writes through the parent's own handle, which it inherited.
static void processes() {
    empty();
    ResetEvent(g_go);
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, nullptr, TRUE};
    HANDLE mine = CreateFileA(g_file, FILE_APPEND_DATA, kShare, &inherit, OPEN_EXISTING, 0, nullptr);
    char self[MAX_PATH];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    HANDLE child[3]{}, there[3];
    for (int i = 0; i < 3; ++i) {
        there[i] = ready(i + 1);
        char line[2 * MAX_PATH + 64];
        snprintf(line, sizeof line, "\"%s\" %s child %d %lu %lu", self, g_file, i + 1, static_cast<DWORD>(reinterpret_cast<UINT_PTR>(g_go)),
                 i == 2 ? static_cast<DWORD>(reinterpret_cast<UINT_PTR>(mine)) : 0);
        STARTUPINFOA si = {sizeof si};
        PROCESS_INFORMATION pi;
        if (!CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
            printf("no child: error %lu\n", GetLastError());
            for (HANDLE h : child)
                if (h) TerminateProcess(h, 1);
            return;
        }
        CloseHandle(pi.hThread);
        child[i] = pi.hProcess;
    }
    for (HANDLE h : there) WaitForSingleObject(h, 30000), CloseHandle(h);
    SetEvent(g_go);
    records(mine, 0, Append);
    if (WaitForMultipleObjects(3, child, TRUE, 60000) != WAIT_OBJECT_0) puts("the children do not end");
    for (HANDLE h : child) TerminateProcess(h, 1), CloseHandle(h);
    CloseHandle(mine);
    check("four processes", 4);
}
static int child(int number, HANDLE go, HANDLE file) {
    g_go = go;
    if (!file) file = open(number == 1 ? FILE_APPEND_DATA : GENERIC_WRITE);
    SetEvent(ready(number));
    records(file, number, number == 2 ? End : Append);
    return 0;
}

// What one handle does alone.
static void start(const char *text) {
    empty();
    HANDLE h = open(GENERIC_WRITE);
    write(h, text, static_cast<DWORD>(strlen(text)));
    CloseHandle(h);
}
static void show(const char *what) {
    HANDLE h = open(GENERIC_READ);
    char text[64] = "";
    DWORD n;
    ReadFile(h, text, sizeof text - 1, &n, nullptr);
    CloseHandle(h);
    printf("%s: %s\n", what, text);
}
static LONGLONG place(HANDLE h) {
    LARGE_INTEGER none{}, at{};
    SetFilePointerEx(h, none, &at, FILE_CURRENT);
    return at.QuadPart;
}

static void alone() {
    start("0123");
    HANDLE h = open(FILE_APPEND_DATA);
    write(h, "ab", 2);
    printf("the place after it: %lld\n", place(h));
    write(h, "cd", 2, &kStart);
    printf("... and after one at 0: %lld\n", place(h));
    SetFilePointer(h, 1, nullptr, FILE_BEGIN);
    write(h, "ef", 2);
    HANDLE copy = nullptr;
    DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
    CloseHandle(h);
    write(copy, "gh", 2, &kStart);
    CloseHandle(copy);
    show("append only");

    start("0123");
    h = open(FILE_APPEND_DATA | GENERIC_READ);
    char two[3] = "";
    DWORD n;
    ReadFile(h, two, 2, &n, nullptr);
    write(h, "ab", 2);
    printf("read %s, ", two);
    CloseHandle(h);
    show("then appended");

    start("0123");
    h = open(GENERIC_WRITE);
    write(h, "ab", 2, &kEnd);
    printf("the place after -1: %lld\n", place(h));
    write(h, "cd", 2);
    write(h, "X", 1, &kStart);
    write(h, "Y", 1);
    write(h, "ef", 2, &kEnd);
    CloseHandle(h);
    show("-1, and elsewhere");

    for (DWORD access : {DWORD(MAXIMUM_ALLOWED), DWORD(FILE_APPEND_DATA | FILE_WRITE_DATA)}) {
        start("0123");
        h = open(access);
        write(h, "X", 1);
        CloseHandle(h);
        show(access == MAXIMUM_ALLOWED ? "all that is allowed" : "append and write");
    }

    // Another handle makes the file shorter in between.
    start("0123");
    h = open(FILE_APPEND_DATA);
    HANDLE other = open(GENERIC_WRITE);
    write(h, "ab", 2);
    write(other, "cd", 2, &kEnd);
    SetFilePointer(other, 1, nullptr, FILE_BEGIN);
    SetEndOfFile(other);
    write(h, "ef", 2);
    write(other, "gh", 2, &kEnd);
    CloseHandle(other);
    CloseHandle(h);
    show("made shorter");

    // And one deletes it while it is open.
    start("0123");
    h = CreateFileA(g_file, GENERIC_READ | GENERIC_WRITE, kShare | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    DeleteFileA(g_file);
    const bool written = write(h, "ab", 2, &kEnd);
    printf("deleted: %d, %lu bytes\n", written, GetFileSize(h, nullptr));
    CloseHandle(h);
}

// A request that is waited for. True if it was done, in which case `n` is how much of it.
static bool finish(HANDLE h, BOOL ok, OVERLAPPED &o, DWORD &n) {
    return (ok || GetLastError() == ERROR_IO_PENDING) && GetOverlappedResult(h, &o, &n, TRUE);
}
static void overlapped() {
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    for (DWORD access : {DWORD(FILE_APPEND_DATA), DWORD(GENERIC_WRITE)}) {
        start("0123");
        HANDLE h = open(access, OPEN_EXISTING, FILE_FLAG_OVERLAPPED);
        OVERLAPPED o{};
        o.Offset = o.OffsetHigh = access == FILE_APPEND_DATA ? 0 : 0xFFFFFFFF;
        o.hEvent = event;
        DWORD n = 0;
        const bool ok = finish(h, WriteFile(h, "ab", 2, nullptr, &o), o, n);
        CloseHandle(h);
        printf("overlapped, %d, %lu bytes, ", ok, n);
        show(access == FILE_APPEND_DATA ? "append only" : "-1");
    }

    // Data in several pages. That needs a file without buffers, which cannot be opened to append only.
    char *page = static_cast<char *>(VirtualAlloc(nullptr, 3 * 4096, MEM_COMMIT, PAGE_READWRITE));
    for (int i = 0; i < 3; ++i) memset(page + i * 4096, 'a' + i, 4096);
    empty();
    HANDLE h = open(GENERIC_WRITE);
    write(h, page, 4096);
    CloseHandle(h);
    h = open(GENERIC_WRITE, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING);
    FILE_SEGMENT_ELEMENT parts[3]{};
    parts[0].Buffer = PtrToPtr64(&page[2 * 4096]);
    parts[1].Buffer = PtrToPtr64(&page[4096]);
    OVERLAPPED o{};
    o.Offset = o.OffsetHigh = 0xFFFFFFFF;
    o.hEvent = event;
    DWORD n = 0;
    const bool ok = finish(h, WriteFileGather(h, parts, 2 * 4096, nullptr, &o), o, n);
    CloseHandle(h);
    h = open(GENERIC_READ);
    const DWORD size = GetFileSize(h, nullptr);
    char first[4] = "";
    for (int i = 0; i < 3; ++i) {
        SetFilePointer(h, i * 4096, nullptr, FILE_BEGIN);
        ReadFile(h, first + i, 1, &n, nullptr);
    }
    CloseHandle(h);
    printf("pages at -1: %d, %lu bytes: %s\n", ok, size, first);
    VirtualFree(page, 0, MEM_RELEASE);
    CloseHandle(event);
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) g_file = argv[1];  // by hand, on another drive
    if (argc > 5)
        return child(atoi(argv[3]), reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(strtoul(argv[4], nullptr, 10))),
                     reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(strtoul(argv[5], nullptr, 10))));
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, nullptr, TRUE};
    g_go = CreateEventW(&inherit, TRUE, FALSE, nullptr);
    alone();
    overlapped();
    threads("four threads that append", {Append, Append, Append, Append});
    threads("four threads that write at -1", {End, End, End, End});
    threads("two of each", {Append, End, Append, End});
    processes();
    DeleteFileA(g_file);
}
