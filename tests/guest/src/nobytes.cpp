// A write of no bytes succeeds, wherever its data is said to be, and changes nothing. VS Code writes its empty settings so.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

int main() {
    const char *name = "c:\\t\\nobytes.txt";
    const void *places[] = {"", nullptr, reinterpret_cast<void *>(1), reinterpret_cast<void *>(-1), reinterpret_cast<void *>(0xffff800000000000)};
    for (DWORD access : {DWORD{GENERIC_WRITE}, DWORD{FILE_APPEND_DATA}, DWORD{GENERIC_READ}}) {
        HANDLE h = CreateFileA(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        WriteFile(h, "four", 4, &n, nullptr);
        CloseHandle(h);
        h = CreateFileA(name, access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        for (const void *p : places) {
            for (int way = 0; way < 3; ++way) {  // where the handle is, at the start, at the end
                OVERLAPPED o{};
                if (way == 2) o.Offset = o.OffsetHigh = 0xffffffff;
                n = 7;
                SetLastError(0);
                const BOOL ok = WriteFile(h, p, 0, &n, way ? &o : nullptr);
                printf("%d/%lu/%lu ", ok, n, GetLastError());
            }
        }
        printf("size %lu\n", GetFileSize(h, nullptr));
        CloseHandle(h);
    }
    DeleteFileA(name);
}
