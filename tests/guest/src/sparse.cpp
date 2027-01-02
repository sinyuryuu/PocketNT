// Sparse files (FSCTL_SET_SPARSE, FSCTL_SET_ZERO_DATA), as Office's installer makes all of its files. The answers are those that Microsoft
// documents for the two codes ([MS-FSA] 2.1.5.10).
#include <windows.h>
#include <winioctl.h>

#include <cstdio>
#include <cstring>

static const wchar_t kFile[] = L"C:\\t\\sparse.bin";

static DWORD control(HANDLE h, DWORD code, void* in, DWORD size) {
    DWORD n = 0;
    return DeviceIoControl(h, code, in, size, nullptr, 0, &n, nullptr) ? 0 : GetLastError();
}
static DWORD zero(HANDLE h, LONGLONG from, LONGLONG to) {
    FILE_ZERO_DATA_INFORMATION z;
    z.FileOffset.QuadPart = from;
    z.BeyondFinalZero.QuadPart = to;
    return control(h, FSCTL_SET_ZERO_DATA, &z, sizeof z);
}
static void look(HANDLE h, const char* when) {
    BY_HANDLE_FILE_INFORMATION i{};
    GetFileInformationByHandle(h, &i);
    WIN32_FIND_DATAW d{};
    FindClose(FindFirstFileW(kFile, &d));
    printf("%s: sparse %d%d%d, hidden %d, size %lu\n", when, !!(i.dwFileAttributes & 0x200), !!(GetFileAttributesW(kFile) & 0x200),
           !!(d.dwFileAttributes & 0x200), !!(i.dwFileAttributes & 2), i.nFileSizeLow);
}
// Where zeros and other bytes meet.
static void edges(HANDLE h) {
    static char b[0x100000];
    DWORD n = 0;
    SetFilePointer(h, 0, nullptr, FILE_BEGIN);
    ReadFile(h, b, sizeof b, &n, nullptr);
    printf("read %lu:", n);
    for (DWORD i = 0; i < n; ++i)
        if (!i || !b[i] != !b[i - 1]) printf(" %s from %lu", b[i] ? "data" : "zeros", i);
    printf("\n");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    DeleteFileW(kFile);
    HANDLE h = CreateFileW(kFile, GENERIC_READ | GENERIC_WRITE, 7, nullptr, CREATE_NEW, 0, nullptr);
    static char x[20000];
    memset(x, 'x', sizeof x);
    DWORD n;
    WriteFile(h, x, sizeof x, &n, nullptr);
    look(h, "new");
    printf("set %lu\n", control(h, FSCTL_SET_SPARSE, nullptr, 0));
    look(h, "set");
    SetFileAttributesW(kFile, FILE_ATTRIBUTE_HIDDEN);
    look(h, "hidden");
    SetFilePointer(h, 300000, nullptr, FILE_BEGIN);
    WriteFile(h, x, 100, &n, nullptr);
    edges(h);
    printf("zeros %lu", zero(h, 5000, 15000));
    printf(", past the end %lu", zero(h, 300050, 900000));
    printf(", nothing %lu", zero(h, 100, 100));
    printf(", backwards %lu", zero(h, 200, 100));
    printf(", negative %lu\n", zero(h, -1, 100));
    edges(h);
    BOOLEAN off = FALSE, on = TRUE;
    printf("clear %lu\n", control(h, FSCTL_SET_SPARSE, &off, 1));
    look(h, "cleared");
    HANDLE r = CreateFileW(kFile, GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    printf("to read only: set %lu", control(r, FSCTL_SET_SPARSE, &on, 1));
    printf(", zeros %lu\n", zero(r, 0, 100));
    HANDLE a = CreateFileW(kFile, FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    printf("its attributes only: set %lu\n", control(a, FSCTL_SET_SPARSE, &on, 1));
    HANDLE d = CreateFileW(L"C:\\t", GENERIC_READ | GENERIC_WRITE, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    printf("a folder: set %lu\n", control(d, FSCTL_SET_SPARSE, &on, 1));
    printf("the volume is there, asked for a file %lu, a folder %lu\n", control(h, FSCTL_IS_VOLUME_MOUNTED, nullptr, 0), control(d, FSCTL_IS_VOLUME_MOUNTED, nullptr, 0));
    CloseHandle(h);
    CloseHandle(r);
    CloseHandle(a);
    CloseHandle(d);
    SetFileAttributesW(kFile, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(kFile);
}
