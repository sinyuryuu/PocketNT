// What a process is told of data execution prevention (ProcessExecuteFlags, GetProcessDEPPolicy). A 32-bit program that does not
// say NX_COMPAT is spared it: Windows runs its data, and calls its handlers of exceptions that are outside its images. dep86.cpp is
// the 32-bit half, which this runs as it is built and as a copy without NX_COMPAT.
#include <windows.h>
#include <cstdio>
#include <cstring>

using Query = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static DWORD run(const char* exe, const char* how) {
    char line[MAX_PATH + 16];
    snprintf(line, sizeof line, "\"%s\" %s", exe, how);
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return GetLastError();
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    return code;
}

// The handler is refused when the process ends with the access violation it was to handle, and nothing else printed.
static void flags(const char* exe, const char* label) {
    const DWORD code = run(exe, "flags");
    if (code == EXCEPTION_ACCESS_VIOLATION) printf("%s: a handler outside the images is refused\n", label);
    else if (code) printf("%s: ended with 0x%08lX\n", label, code);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // the children have it too: no window for their end
    auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess"));
    ULONG f = 0;
    DWORD dep = 0;
    BOOL permanent = FALSE;
    query(GetCurrentProcess(), 0x22, &f, sizeof f, nullptr);  // ProcessExecuteFlags
    GetProcessDEPPolicy(GetCurrentProcess(), &dep, &permanent);
    printf("this program: flags 0x%02lX, DEP %lu%s\n", f, dep, permanent ? ", permanent" : "");
    printf("the system: DEP policy %d\n", static_cast<int>(GetSystemDEPPolicy()));  // 2: OptIn

    char dir[MAX_PATH], with[MAX_PATH], without[MAX_PATH];
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    *strrchr(dir, '\\') = 0;
    snprintf(with, sizeof with, "%s\\dep86.exe", dir);
    snprintf(without, sizeof without, "%s\\dep86old.exe", dir);
    // The copy: IMAGE_DLLCHARACTERISTICS_NX_COMPAT cleared in its optional header.
    HANDLE in = CreateFileA(with, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return printf("no dep86.exe, error %lu\n", GetLastError()), 1;
    static BYTE image[4 << 20];
    DWORD size = 0;
    ReadFile(in, image, sizeof image, &size, nullptr);
    CloseHandle(in);
    *reinterpret_cast<WORD*>(image + *reinterpret_cast<LONG*>(image + 0x3C) + 24 + 70) &= ~0x100;
    HANDLE out = CreateFileA(without, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    WriteFile(out, image, size, &written, nullptr);
    CloseHandle(out);

    flags(with, "32-bit");
    run(with, "set");
    flags(without, "32-bit without NX_COMPAT");
    run(without, "set");
    DeleteFileA(without);
    return 0;
}
