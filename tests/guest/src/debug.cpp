// A debugger and the programs that it debugs: the events, exceptions, an end from outside, attaching and letting go.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <cstdio>
#include <cstring>

typedef LONG(NTAPI* DebugActive)(HANDLE, HANDLE);
typedef LONG(NTAPI* CreateDebug)(HANDLE*, ACCESS_MASK, void*, ULONG);
typedef LONG(NTAPI* Query)(HANDLE, ULONG, void*, ULONG, ULONG*);

static volatile LONG handled;
static LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != 0xE0000001) return EXCEPTION_CONTINUE_SEARCH;
    handled = 1;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static DWORD WINAPI nothing(void*) { return 5; }

// Exit code: 1 it knows that it is debugged, 2 its handler had the exception, 4 its thread ran.
static int child() {
    int code = IsDebuggerPresent() ? 1 : 0;
    AddVectoredExceptionHandler(1, on_exception);
    RaiseException(0xE0000001, 0, 0, nullptr);
    if (handled) code |= 2;
    DWORD got = 0;
    if (HANDLE t = CreateThread(nullptr, 0, nothing, nullptr, 0, nullptr)) {
        WaitForSingleObject(t, 10000);
        GetExitCodeThread(t, &got);
        CloseHandle(t);
    }
    return got == 5 ? code | 4 : code;
}

static bool start(const char* what, DWORD flags, PROCESS_INFORMATION& p) {
    char name[MAX_PATH], line[MAX_PATH + 32];
    GetModuleFileNameA(nullptr, name, sizeof name);
    snprintf(line, sizeof line, "\"%s\" %s", name, what);
    STARTUPINFOA si{sizeof si};
    return CreateProcessA(nullptr, line, nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &p);
}

struct Seen {
    int process = 0, dlls = 0, breaks = 0, raised = 0, threads = 0, ended_threads = 0, ended = 0;
    bool first = false;  // the process came before all else
    DWORD code = 0;
};

// Until the process ends, `breaks` breakpoints came, or nothing comes for 10 seconds.
static Seen follow(DWORD pid, int breaks) {
    Seen s;
    DEBUG_EVENT e;
    bool any = false;
    while (!s.ended && WaitForDebugEvent(&e, 10000)) {
        DWORD answer = DBG_CONTINUE;
        switch (e.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
            ++s.process;
            s.first = !any;
            if (e.u.CreateProcessInfo.hFile) CloseHandle(e.u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            ++s.dlls;
            if (e.u.LoadDll.hFile) CloseHandle(e.u.LoadDll.hFile);
            break;
        case CREATE_THREAD_DEBUG_EVENT: ++s.threads; break;
        case EXIT_THREAD_DEBUG_EVENT: ++s.ended_threads; break;
        case EXIT_PROCESS_DEBUG_EVENT:
            ++s.ended;
            s.code = e.u.ExitProcess.dwExitCode;
            break;
        case EXCEPTION_DEBUG_EVENT:
            if (e.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT) ++s.breaks;
            else {
                if (e.u.Exception.ExceptionRecord.ExceptionCode == 0xE0000001) ++s.raised;
                answer = DBG_EXCEPTION_NOT_HANDLED;
            }
            break;
        }
        any = true;
        ContinueDebugEvent(e.dwProcessId, e.dwThreadId, answer);
        if (breaks && s.breaks >= breaks) break;
    }
    return s;
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "child")) return child();
    if (argc > 1 && !strcmp(argv[1], "sleeps")) return Sleep(60000), 9;
    setvbuf(stdout, nullptr, _IONBF, 0);

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    HANDLE object = nullptr;
    LONG made = ((CreateDebug)GetProcAddress(nt, "NtCreateDebugObject"))(&object, 0x1F000F, nullptr, 0);
    LONG self = ((DebugActive)GetProcAddress(nt, "NtDebugActiveProcess"))(GetCurrentProcess(), object);
    printf("debug object: %lx, for itself %lx, debugged %d\n", made, self, IsDebuggerPresent());
    // Programs make one and look whether Windows counts it: 0 or more than they made means a debugger to them.
    HANDLE second = nullptr;
    DuplicateHandle(GetCurrentProcess(), object, GetCurrentProcess(), &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
    alignas(8) BYTE type[256] = {};
    LONG asked = ((Query)GetProcAddress(nt, "NtQueryObject"))(object, 2, type, sizeof type, nullptr);
    printf("its type %lx: %ls, %lu object, %lu handles\n", asked, *(const wchar_t**)(type + sizeof(void*)), *(ULONG*)(type + 2 * sizeof(void*)),
           *(ULONG*)(type + 2 * sizeof(void*) + 4));
    CloseHandle(second);
    CloseHandle(object);

    PROCESS_INFORMATION p{};
    if (!start("child", DEBUG_ONLY_THIS_PROCESS, p)) return printf("not started: %lu\n", GetLastError()), 1;
    BOOL there = FALSE;
    CheckRemoteDebuggerPresent(p.hProcess, &there);
    ULONG flags = 9;
    ((Query)GetProcAddress(nt, "NtQueryInformationProcess"))(p.hProcess, 0x1F, &flags, 4, nullptr);
    printf("a child: debugged %d, flags %lu\n", there, flags);
    Seen s = follow(p.dwProcessId, 0);
    printf("process %d, first %d, DLLs %d, breakpoint %d, exception %d, thread %d, its end %d, end %d with %lu\n", s.process, s.first, s.dlls > 0, s.breaks > 0,
           s.raised, s.threads > 0, s.ended_threads > 0, s.ended, s.code);

    if (!start("sleeps", DEBUG_ONLY_THIS_PROCESS, p)) return 1;
    s = follow(p.dwProcessId, 1);
    TerminateProcess(p.hProcess, 77);
    Seen end = follow(p.dwProcessId, 0);
    printf("ended from outside: breakpoint %d, end %d with %lu\n", s.breaks > 0, end.ended, end.code);

    if (!start("sleeps", 0, p)) return 1;
    Sleep(1000);
    BOOL on = DebugActiveProcess(p.dwProcessId);
    s = follow(p.dwProcessId, 1);
    CheckRemoteDebuggerPresent(p.hProcess, &there);
    printf("attached %d: process %d, first %d, DLLs %d, breakpoint %d, debugged %d\n", on, s.process, s.first, s.dlls > 0, s.breaks > 0, there);
    BOOL off = DebugActiveProcessStop(p.dwProcessId);
    CheckRemoteDebuggerPresent(p.hProcess, &there);
    printf("let go %d: debugged %d, runs %d\n", off, there, WaitForSingleObject(p.hProcess, 500) == WAIT_TIMEOUT);
    TerminateProcess(p.hProcess, 0);
    return 0;
}
