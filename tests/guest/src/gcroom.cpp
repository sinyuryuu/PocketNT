// An x64 program with DLLs of its own can reserve 256 GB in one piece, which .NET's garbage collector does as it starts. Where Android puts its libraries
// is another place each time, so many processes try it.
#include <windows.h>
#include <cstdio>

static int child() {
    // A DLL for x64: this program itself, under another name.
    if (!LoadLibraryExW(L"C:\\t\\gcroom-copy.dll", nullptr, DONT_RESOLVE_DLL_REFERENCES)) return 2;
    return VirtualAlloc(nullptr, 256ull << 30, MEM_RESERVE, PAGE_READWRITE) ? 0 : 1;
}

int main(int argc, char **) {
    if (argc > 1) return child();
    if (sizeof(void *) == 4) return printf("of 40 processes, without 256 GB: 0, failed: 0\n"), 0;  // no such room in 32 bits
    wchar_t self[MAX_PATH], line[MAX_PATH + 8];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!CopyFileW(self, L"C:\\t\\gcroom-copy.dll", FALSE)) return printf("no copy: %lu\n", GetLastError()), 1;
    wsprintfW(line, L"\"%s\" 1", self);
    int without = 0, failed = 0;
    for (int i = 0; i < 40; ++i) {
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION p{};
        DWORD code = 3;
        if (CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p)) {
            WaitForSingleObject(p.hProcess, 30000);
            GetExitCodeProcess(p.hProcess, &code);
            CloseHandle(p.hThread);
            CloseHandle(p.hProcess);
        }
        without += code == 1;
        failed += code > 1;
    }
    DeleteFileW(L"C:\\t\\gcroom-copy.dll");
    printf("of 40 processes, without 256 GB: %d, failed: %d\n", without, failed);
}
