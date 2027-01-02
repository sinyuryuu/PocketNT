// A file is overwritten with a shorter text, in the two ways that set its allocation size: nothing of the old text may stay.
// And a file that is mapped is not cut, whichever way it is tried: whoever reads the view would find nothing behind it.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

static const wchar_t kFile[] = L"c:\\t\\shorter.txt";

static HANDLE open(DWORD how, DWORD access = GENERIC_WRITE) {
    return CreateFileW(kFile, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, how, 0, nullptr);
}
static void write(HANDLE h, const char *text) {
    DWORD n;
    WriteFile(h, text, lstrlenA(text), &n, nullptr);
}
static BOOL set(HANDLE h, FILE_INFO_BY_HANDLE_CLASS what, LONGLONG size) {
    return SetFileInformationByHandle(h, what, &size, sizeof size);
}

static void overwrite(const char *what, DWORD how, bool allocate) {
    HANDLE h = open(CREATE_ALWAYS);
    write(h, "a long first text");
    CloseHandle(h);
    h = open(how);
    if (allocate) set(h, FileAllocationInfo, 0);
    write(h, "short");
    CloseHandle(h);
    char text[32] = "";
    DWORD n;
    h = open(OPEN_EXISTING, GENERIC_READ);
    ReadFile(h, text, sizeof text - 1, &n, nullptr);
    CloseHandle(h);
    printf("%s: %s\n", what, text);
}

static void make() {
    HANDLE h = open(CREATE_ALWAYS);
    set(h, FileEndOfFileInfo, 10000);
    CloseHandle(h);
}
static void allocate(LONGLONG size, DWORD access = GENERIC_WRITE, FILE_INFO_BY_HANDLE_CLASS what = FileAllocationInfo) {
    HANDLE h = open(OPEN_EXISTING, access);
    const DWORD e = set(h, what, size) ? 0 : GetLastError();
    LARGE_INTEGER now{};
    GetFileSizeEx(h, &now);
    CloseHandle(h);
    printf("%lld: error %lu, size %lld\n", size, e, now.QuadPart);
}

static void end(LONGLONG size, DWORD access = GENERIC_WRITE) { allocate(size, access, FileEndOfFileInfo); }
static void again(const char *what, DWORD how) {
    HANDLE h = open(how);
    const DWORD e = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (!e) CloseHandle(h);
    h = open(OPEN_EXISTING, GENERIC_READ);
    LARGE_INTEGER now;
    now.QuadPart = -1;
    GetFileSizeEx(h, &now);
    CloseHandle(h);
    printf("%s: error %lu, size %lld\n", what, e, now.QuadPart);
}
// The file's mapping of `size` bytes, 0 for all of it.
static HANDLE mapping(DWORD size) {
    HANDLE h = open(OPEN_EXISTING, GENERIC_READ);
    HANDLE map = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, size, nullptr);
    CloseHandle(h);
    return map;
}

// Whoever waited for a program's end can write its file anew, however it ended.
static void ended(const char *what, const wchar_t *how) {
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, L"shorter-ready");
    int refused = 0;
    for (int i = 0; i < 20; ++i) {
        make();
        wchar_t line[64] = L"c:\\t\\shorter.exe ";
        lstrcatW(line, how);
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return void(puts("no program"));
        if (WaitForSingleObject(ready, 10000)) return void(puts("it has no mapping"));
        if (*how == 's') TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, INFINITE);
        HANDLE h = open(CREATE_ALWAYS);
        refused += h == INVALID_HANDLE_VALUE;
        CloseHandle(h), CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    }
    CloseHandle(ready);
    printf("%s: refused %d times of 20\n", what, refused);
}

static void ends() {
    puts("end of a file of 10000 bytes set to");
    for (LONGLONG size : {20000, 10000, 9999, 0, -1}) {
        make();
        end(size);
    }
    puts("without the right to write data");
    make();
    end(0, FILE_APPEND_DATA);
    make();
    end(0, GENERIC_READ);
    HANDLE all = open(OPEN_EXISTING, GENERIC_READ | GENERIC_WRITE), reads = nullptr;
    DuplicateHandle(GetCurrentProcess(), all, GetCurrentProcess(), &reads, GENERIC_READ, FALSE, 0);
    printf("a copy of a handle, for reading: error %lu\n", set(reads, FileEndOfFileInfo, 0) ? 0 : GetLastError());
    CloseHandle(reads), CloseHandle(all);

    puts("mapped");
    make();
    HANDLE h = open(OPEN_EXISTING);
    SetFilePointer(h, 9999, nullptr, FILE_BEGIN);
    write(h, "x");
    CloseHandle(h);
    HANDLE map = mapping(0);
    const char *view = static_cast<const char *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(map);
    for (LONGLONG size : {10000, 9999, 4096, 0}) end(size);
    again("CREATE_ALWAYS", CREATE_ALWAYS);
    again("TRUNCATE_EXISTING", TRUNCATE_EXISTING);
    h = open(OPEN_EXISTING);
    SetFilePointer(h, 100, nullptr, FILE_BEGIN);
    const DWORD e = SetEndOfFile(h) ? 0 : GetLastError();
    printf("SetEndOfFile: error %lu, size %lu\n", e, GetFileSize(h, nullptr));
    CloseHandle(h);
    end(20000);
    printf("the view's last byte: %s\n", view[9999] == 'x' ? "still there" : "lost");
    UnmapViewOfFile(view);
    puts("not mapped any more");
    end(5000);
    again("CREATE_ALWAYS", CREATE_ALWAYS);

    puts("a mapping without a view");
    make();
    map = mapping(0);
    end(5000);
    CloseHandle(map);

    puts("the program that had the mapping");
    ended("has ended", L"leaves");
    ended("was ended", L"stays");

    puts("only the first 4096 bytes mapped");
    make();
    map = mapping(4096);
    view = static_cast<const char *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(map);
    for (LONGLONG size : {8192, 4096, 4095}) end(size);
    UnmapViewOfFile(view);

    puts("only the first 5000 bytes mapped");
    make();
    map = mapping(5000);
    view = static_cast<const char *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(map);
    for (LONGLONG size : {8192, 8191, 5000, 4999}) end(size);
    UnmapViewOfFile(view);

    puts("mapped, and longer since");
    make();
    map = mapping(0);
    view = static_cast<const char *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(map);
    for (LONGLONG size : {20000, 15000, 10000, 9999}) end(size);
    puts("mapped, and refused for another reason, too");
    end(-1);
    end(0, FILE_APPEND_DATA);
    UnmapViewOfFile(view);
    DeleteFileW(kFile);
}

int main(int argc, char **argv) {
    if (argc > 1) {  // one of those programs: it never closes its mapping
        if (!MapViewOfFile(mapping(0), FILE_MAP_READ, 0, 0, 0)) return 1;
        SetEvent(OpenEventW(EVENT_MODIFY_STATE, FALSE, L"shorter-ready"));
        if (*argv[1] == 's') Sleep(INFINITE);
        return 0;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    overwrite("TRUNCATE_EXISTING", TRUNCATE_EXISTING, false);  // Notepad++, PowerShell's Set-Content
    overwrite("allocation of 0", OPEN_ALWAYS, true);           // programs made with Rust

    puts("allocation of a file of 10000 bytes set to");
    for (LONGLONG size : {20000, 9999, 5000, 4096, 0, -1}) {
        make();
        allocate(size);
    }
    puts("without the right to write data");
    make();
    allocate(0, FILE_APPEND_DATA);

    puts("mapped");
    HANDLE h = open(OPEN_EXISTING, GENERIC_READ);
    HANDLE map = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(map);
    CloseHandle(h);
    for (LONGLONG size : {20000, 9999, 0}) allocate(size);
    UnmapViewOfFile(view);
    puts("not mapped any more");
    allocate(0);
    DeleteFileW(kFile);

    puts("a mapping longer than its file of 100 bytes");
    for (DWORD protect : {DWORD(PAGE_READONLY), DWORD(PAGE_WRITECOPY), DWORD(PAGE_READWRITE)}) {
        HANDLE h = open(CREATE_ALWAYS);
        set(h, FileEndOfFileInfo, 100);
        CloseHandle(h);
        h = open(OPEN_EXISTING, protect == PAGE_READWRITE ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ);
        HANDLE m = CreateFileMappingW(h, nullptr, protect, 0, 0x4000, nullptr);
        const DWORD e = m ? 0 : GetLastError();
        LARGE_INTEGER now{};
        GetFileSizeEx(h, &now);
        printf("%lx: error %lu, size %lld\n", protect, e, now.QuadPart);
        CloseHandle(m), CloseHandle(h);
    }
    ends();
}
