// A file is overwritten with a shorter text, in the two ways that set its allocation size: nothing of the old text may stay.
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
static void allocate(LONGLONG size, DWORD access = GENERIC_WRITE) {
    HANDLE h = open(OPEN_EXISTING, access);
    const DWORD e = set(h, FileAllocationInfo, size) ? 0 : GetLastError();
    LARGE_INTEGER now{};
    GetFileSizeEx(h, &now);
    CloseHandle(h);
    printf("%lld: error %lu, size %lld\n", size, e, now.QuadPart);
}

int main() {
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
}
