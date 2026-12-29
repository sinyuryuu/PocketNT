// Looking for pipes by name, as programs do to see whether another one of theirs runs.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>

static void find(const char* what, const wchar_t* pattern) {
    WIN32_FIND_DATAW d;
    HANDLE f = FindFirstFileW(pattern, &d);
    if (f == INVALID_HANDLE_VALUE) {
        printf("%s: error %lu\n", what, GetLastError());
        return;
    }
    int n = 0;
    do {
        if (wcsstr(d.cFileName, L"PntNames")) printf("%s: %ls\n", what, d.cFileName), ++n;
    } while (FindNextFileW(f, &d));
    printf("%s: %d of ours, then error %lu\n", what, n, GetLastError());
    FindClose(f);
}

// What a pipe is called, by its handle.
static const wchar_t* called(HANDLE pipe) {
    static union {
        FILE_NAME_INFO i;
        char room[600];
    } u;
    memset(&u, 0, sizeof u);
    if (!GetFileInformationByHandleEx(pipe, FileNameInfo, &u, sizeof u - 2)) return L"(error)";
    u.i.FileName[u.i.FileNameLength / 2] = 0;
    return u.i.FileName;
}
// A server that got the first instance from its parent makes a second one of the same name, and tells itself through that to stop,
// as Crashpad does, the crash reporter of Chromium and Electron.
static void serve(HANDLE first) {
    wchar_t name[300] = L"\\\\.\\pipe";
    wcscat(name, called(first));
    printf("inherited: %ls\n", called(first));
    HANDLE second = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 2, 64, 64, 0, nullptr);
    HANDLE c = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD mode = PIPE_READMODE_MESSAGE, n = 0;
    BOOL set = SetNamedPipeHandleState(c, &mode, nullptr, nullptr), wrote = WriteFile(c, "stop", 4, &n, nullptr);
    char b[64] = {};
    BOOL read = FALSE;
    for (HANDLE h : {first, second})  // the client is at one of them
        if (DWORD there = 0; !read && PeekNamedPipe(h, nullptr, 0, nullptr, &there, nullptr) && there) read = ReadFile(h, b, sizeof b, &n, nullptr);
    printf("a second instance: %d, message mode %d, sent %d, received %d %s\n", second != INVALID_HANDLE_VALUE, set, wrote, read, b);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2) return serve((HANDLE)(ULONG_PTR)strtoull(argv[2], nullptr, 10)), 0;
    if (argc > 1) {  // another process
        find("another process", L"\\\\.\\pipe\\PntNames.One");
        return 0;
    }
    find("before", L"\\\\.\\pipe\\PntNames.One");
    HANDLE one = CreateNamedPipeW(L"\\\\.\\pipe\\PntNames.One", PIPE_ACCESS_DUPLEX, 0, 2, 64, 64, 0, nullptr);
    HANDLE again = CreateNamedPipeW(L"\\\\.\\pipe\\pntnames.ONE", PIPE_ACCESS_DUPLEX, 0, 2, 64, 64, 0, nullptr);
    HANDLE two = CreateNamedPipeW(L"\\\\.\\pipe\\PntNames\\Two", PIPE_ACCESS_DUPLEX, 0, 1, 64, 64, 0, nullptr);
    find("by name", L"\\\\.\\pipe\\PntNames.One");
    find("all", L"\\\\.\\pipe\\*");
    char self[MAX_PATH + 8];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    strcat(self, " x");
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessA(nullptr, self, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) WaitForSingleObject(pi.hProcess, 20000);
    CloseHandle(one);
    CloseHandle(two);
    find("one instance less", L"\\\\.\\pipe\\*");
    CloseHandle(again);
    find("closed", L"\\\\.\\pipe\\PntNames.One");

    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE first = CreateNamedPipeW(L"\\\\.\\pipe\\PntNames.Three", PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 2, 64, 64, 0, &sa);
    printf("own: %ls\n", called(first));
    sprintf(strrchr(self, ' '), " x %llu", (unsigned long long)(ULONG_PTR)first);
    if (CreateProcessA(nullptr, self, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) printf("child: %lx\n", WaitForSingleObject(pi.hProcess, 20000));
}
