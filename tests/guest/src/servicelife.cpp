// A service's whole life: created, started, stopped, deleted while somebody still has a handle, and made again. Windows keeps a deleted
// service until the last handle is closed and its process has ended (documentation of DeleteService); a handle ends with its process, too.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

static wchar_t kName[] = L"PntLifeSvc";
static SERVICE_STATUS_HANDLE g_status;
static HANDLE g_stop;
static wchar_t g_self[MAX_PATH];

static void report(DWORD state) {
    SERVICE_STATUS s{SERVICE_WIN32_OWN_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0u, 0, 0, 0, 0};
    SetServiceStatus(g_status, &s);
}

static DWORD WINAPI control(DWORD code, DWORD, void*, void*) {
    if (code == SERVICE_CONTROL_STOP) SetEvent(g_stop);
    return 0;
}

static void WINAPI service_main(DWORD, wchar_t**) {
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_status = RegisterServiceCtrlHandlerExW(kName, control, nullptr);
    report(SERVICE_RUNNING);
    WaitForSingleObject(g_stop, 60000);
    report(SERVICE_STOPPED);
}

static SC_HANDLE g_scm;

static bool reaches(SC_HANDLE s, DWORD state) {
    for (int i = 0; i < 200; ++i, Sleep(50)) {
        SERVICE_STATUS now;
        if (QueryServiceStatus(s, &now) && now.dwCurrentState == state) return true;
    }
    return false;
}

// 0, or the error of the first step that failed.
static DWORD make(SC_HANDLE& s) {
    wchar_t path[MAX_PATH + 16];
    swprintf(path, MAX_PATH + 16, L"%ls service", g_self);
    s = CreateServiceW(g_scm, kName, L"PocketNT test", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                       path, nullptr, nullptr, nullptr, nullptr, nullptr);
    return s ? 0 : GetLastError();
}
static DWORD start(SC_HANDLE s) {
    if (!StartServiceW(s, 0, nullptr)) return GetLastError();
    return reaches(s, SERVICE_RUNNING) ? 0 : 1;
}
static DWORD stop(SC_HANDLE s) {
    SERVICE_STATUS now;
    if (!ControlService(s, SERVICE_CONTROL_STOP, &now)) return GetLastError();
    return reaches(s, SERVICE_STOPPED) ? 0 : 1;
}
static void make_and_start(SC_HANDLE& s) {
    printf("make %lu", make(s));
    printf(", start %lu", start(s));
}
static DWORD erase(SC_HANDLE s) { return DeleteService(s) ? 0 : GetLastError(); }

static DWORD opens() {
    SC_HANDLE s = OpenServiceW(g_scm, kName, SERVICE_ALL_ACCESS);
    if (!s) return GetLastError();
    CloseServiceHandle(s);
    return 0;
}
// What a program finds that wants to use the service as it is.
static void look(const char* when) {
    DWORD start_type = 0, flag = 0, n = 4;
    wchar_t key[80] = L"SYSTEM\\CurrentControlSet\\Services\\";
    wcscat(key, kName);
    LONG r = RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Start", RRF_RT_REG_DWORD, nullptr, &start_type, &n);
    n = 4;
    RegGetValueW(HKEY_LOCAL_MACHINE, key, L"DeleteFlag", RRF_RT_REG_DWORD, nullptr, &flag, &n);
    printf("%s: open %lu, key %ld start %lu deleted %lu\n", when, opens(), r, start_type, flag);
}
// A service goes a moment after its last handle or its process has.
static void gone(const char* when) {
    int i = 0;
    while (opens() != ERROR_SERVICE_DOES_NOT_EXIST && i < 100) ++i, Sleep(50);
    look(when);
}

// A client that always has calls under way, on several threads, and handles open.
static DWORD WINAPI call(void*) {
    for (;;) {
        SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), s = OpenServiceW(m, kName, SERVICE_ALL_ACCESS);
        SERVICE_STATUS now;
        for (int i = 0; i < 5; ++i) QueryServiceStatus(s, &now);
        if (rand() % 4) CloseServiceHandle(s);
        CloseServiceHandle(m);
    }
}

// How many of them ran, eight at a time. Half are ended from outside, the others end by themselves.
static int crowd(int most) {
    int ran = 0;
    for (int from = 0; from < most; from += 8) {
        HANDLE all[8];
        int n = 0;
        for (; n < 8; ++n) {
            wchar_t line[MAX_PATH + 40];
            swprintf(line, MAX_PATH + 40, L"%ls busy %d", g_self, n % 2 ? 100 + n * 17 : 60000);
            STARTUPINFOW si{sizeof si};
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) break;
            CloseHandle(pi.hThread);
            all[n] = pi.hProcess;
        }
        Sleep(300);
        for (int i = 0; i < n; i += 2) TerminateProcess(all[i], 0), Sleep(7);
        for (int i = 0; i < n; ++i) {
            if (WaitForSingleObject(all[i], 20000) == WAIT_OBJECT_0) ++ran;
            CloseHandle(all[i]);
        }
    }
    return ran;
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && !wcscmp(argv[1], L"service")) {
        SERVICE_TABLE_ENTRYW table[] = {{kName, service_main}, {nullptr, nullptr}};
        return !StartServiceCtrlDispatcherW(table);
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    GetModuleFileNameW(nullptr, g_self, MAX_PATH);
    g_scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (argc > 1 && !wcscmp(argv[1], L"hold")) {  // has a handle until it is ended from outside
        SC_HANDLE s = OpenServiceW(g_scm, kName, SERVICE_ALL_ACCESS);
        SetEvent(reinterpret_cast<HANDLE>(wcstoull(argv[2], nullptr, 10)));
        Sleep(s ? 60000 : 0);
        return 1;
    }
    if (argc > 1 && !wcscmp(argv[1], L"busy")) {
        for (int i = 0; i < 4; ++i) CreateThread(nullptr, 0, call, nullptr, 0, nullptr);
        Sleep(_wtoi(argv[2]));
        ExitProcess(0);
    }
    SC_HANDLE a, b;
    make_and_start(a);
    printf(", stop %lu\n", stop(a));
    b = OpenServiceW(g_scm, kName, SERVICE_ALL_ACCESS);
    printf("delete %lu", erase(a));
    printf(", again %lu\n", erase(a));
    CloseServiceHandle(a);
    look("another handle is open");
    SC_HANDLE c;
    printf("make %lu", make(c));
    printf(", start %lu\n", start(b));
    CloseServiceHandle(b);
    gone("the last handle is closed");

    make_and_start(a);
    printf(", delete %lu\n", erase(a));
    look("deleted while it runs");
    printf("stop %lu\n", stop(a));
    CloseServiceHandle(a);
    gone("stopped");

    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE ready = CreateEventW(&inherit, TRUE, FALSE, nullptr);
    wchar_t line[MAX_PATH + 40];
    swprintf(line, MAX_PATH + 40, L"%ls hold %llu", g_self, static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(ready)));
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    make_and_start(a);
    CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
    printf(", held %lu", WaitForSingleObject(ready, 20000));
    printf(", stop %lu", stop(a));
    printf(", delete %lu\n", erase(a));
    CloseServiceHandle(a);
    look("another process has a handle");
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 20000);
    gone("that process was ended");

    make_and_start(a);
    printf(", stop %lu", stop(a));
    printf(", delete %lu\n", erase(a));
    CloseServiceHandle(a);
    gone("the end");

    // Each of them is given back, and none that still lives.
    make_and_start(a);
    printf(", clients that ended in their calls %d", crowd(48));
    printf(", stop %lu", stop(a));
    printf(", delete %lu\n", erase(a));
    Sleep(3000);
    look("they are gone, this one is not");
    SERVICE_STATUS now;
    printf("its handle: %lu\n", QueryServiceStatus(a, &now) ? 0 : GetLastError());
    CloseServiceHandle(a);
    gone("the last one is closed");
}
