// What a file was opened for decides what its mapping may be made for. The libraries of many programs
// ask for each kind in turn, and take the best that they are given.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

int main() {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    GetTempFileNameW(dir, L"map", 0, path);
    HANDLE made = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    char page[4096] = "text";
    WriteFile(made, page, sizeof(page), &n, nullptr);
    CloseHandle(made);
    const struct { const char* name; DWORD access; } opened[] = {
        {"read", GENERIC_READ}, {"write", GENERIC_WRITE}, {"read, write", GENERIC_READ | GENERIC_WRITE},
        {"read, run", GENERIC_READ | GENERIC_EXECUTE}, {"run", GENERIC_EXECUTE}, {"all", GENERIC_ALL}, {"most", MAXIMUM_ALLOWED},
        {"attributes", FILE_READ_ATTRIBUTES}};
    const DWORD kinds[] = {PAGE_READONLY, PAGE_READWRITE, PAGE_WRITECOPY, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_WRITECOPY};
    for (const auto& o : opened) {
        HANDLE f = CreateFileW(path, o.access, 7, nullptr, OPEN_EXISTING, 0, nullptr);
        printf("opened to %s: %d\n", o.name, f != INVALID_HANDLE_VALUE);
        for (DWORD kind : kinds) {
            HANDLE m = CreateFileMappingW(f, nullptr, kind, 0, 0, nullptr);
            printf("  %02lx: %lu", kind, m ? 0 : GetLastError());
            if (m) CloseHandle(m);
            printf("\n");
        }
        CloseHandle(f);
    }
    DeleteFileW(path);
}
