// A pipe's first instance is handed to a child, which makes a second one while its parent closes the first: both go on to serve clients
// again and again. Crash reporters (Crashpad) are started like that.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

static const wchar_t kName[] = L"\\\\.\\pipe\\PntHanded";
static LONG g_failed = 0;

static HANDLE instance(DWORD more, SECURITY_ATTRIBUTES* sa) {
    return CreateNamedPipeW(kName, PIPE_ACCESS_DUPLEX | more, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 2, 512, 512, 0, sa);
}

static DWORD WINAPI serve(void* pipe) {
    for (;;) {
        if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) return InterlockedIncrement(&g_failed);
        char b[8];
        DWORD n = 0;
        if (ReadFile(pipe, b, sizeof b, &n, nullptr) && b[0] == 'q') ExitProcess(g_failed);
        WriteFile(pipe, "yes", 4, &n, nullptr);
        FlushFileBuffers(pipe);
        DisconnectNamedPipe(pipe);
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 1) {
        Sleep(300);  // the parent has closed its own by now, and is a client
        HANDLE second = instance(0, nullptr);
        if (second == INVALID_HANDLE_VALUE) ++g_failed;
        else CreateThread(nullptr, 0, serve, second, 0, nullptr);
        serve(reinterpret_cast<HANDLE>(wcstoull(argv[1], nullptr, 16)));
        Sleep(5000);
        return g_failed;
    }
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE first = instance(FILE_FLAG_FIRST_PIPE_INSTANCE, &sa);
    wchar_t me[MAX_PATH], line[MAX_PATH + 40];
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    swprintf(line, MAX_PATH + 40, L"\"%ls\" %llx", me, reinterpret_cast<unsigned long long>(first));
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    printf("child: %d\n", CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi));
    CloseHandle(first);
    int served = 0;
    for (int i = 0; i < 12; ++i) {
        char b[8] = "";
        DWORD n;
        for (int k = 0; k < 40 && !CallNamedPipeW(kName, const_cast<char*>("ask"), 4, b, sizeof b, &n, 1000); ++k) Sleep(20);
        served += b[0] == 'y';
    }
    printf("served: %d of 12\n", served);
    char b[8];
    DWORD n, code = 99;
    CallNamedPipeW(kName, const_cast<char*>("q"), 2, b, sizeof b, &n, 1000);
    if (WaitForSingleObject(pi.hProcess, 3000)) TerminateProcess(pi.hProcess, 98);
    WaitForSingleObject(pi.hProcess, 3000);
    GetExitCodeProcess(pi.hProcess, &code);
    printf("failures of the child: %lu\n", code);
}
