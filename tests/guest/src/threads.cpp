// Threads that other threads suspend, look at, redirect and terminate; and a bitmap in a section.
#include <windows.h>

#include <cstdint>
#include <cstdio>

#ifdef __x86_64__
#define PC_ Rip
#define ARG_ Rcx
#elif defined __i386__
#define PC_ Eip
#define ARG_ Eax
#else
#define PC_ Pc
#define ARG_ X[0]
#endif

static volatile LONG64 g_count;
static volatile LONG g_redirected;
static HANDLE g_never;

static DWORD WINAPI spin(void *) {
    for (;;) g_count = g_count + 1;
}
static DWORD WINAPI spin_with_calls(void *) {
    for (;;) {
        g_count = g_count + 1;
        SwitchToThread();
    }
}
static DWORD WINAPI wait_forever(void *) { return WaitForSingleObject(g_never, INFINITE); }

static DWORD WINAPI big_stack(void *) {
    volatile char buf[1536 * 1024];
    buf[0] = 0x5A;
    buf[sizeof(buf) - 1] = 0x2B;
    return buf[0] == 0x5A && buf[sizeof(buf) - 1] == 0x2B ? 1 : 0;
}

static void elsewhere() {
    g_redirected = 1;
    ExitThread(7);
}

static void suspend(const char *name, LPTHREAD_START_ROUTINE fn) {
    HANDLE t = CreateThread(nullptr, 0, fn, nullptr, 0, nullptr);
    while (!g_count) Sleep(1);
    bool stood = true, ran = true;
    for (int i = 0; i < 200; i++) {
        SuspendThread(t);
        LONG64 a = g_count;
        for (volatile int k = 0; k < 20000; k++) {}
        stood &= a == g_count;
        ResumeThread(t);
        for (int k = 0; k < 2000 && a == g_count; k++) Sleep(1);
        ran &= a != g_count;
    }
    DWORD first = SuspendThread(t), second = SuspendThread(t), third = ResumeThread(t), fourth = ResumeThread(t);
    printf("%s: stands still %d, goes on %d, counts %lu %lu %lu %lu\n", name, stood, ran, first, second, third, fourth);
    TerminateThread(t, 5);
    DWORD wait = WaitForSingleObject(t, 5000), code = 0;
    GetExitCodeThread(t, &code);
    printf("%s: ended %lu with %lu\n", name, wait, code);
    CloseHandle(t);
    g_count = 0;
}

int main(int count, char **args) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (count > 1 && args[1][0] == 'r') return 42;
    if (count > 1) return printf("started with class %lx\n", GetPriorityClass(GetCurrentProcess())), 0;
    suspend("spinning", spin);
    suspend("calling", spin_with_calls);

    g_never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, wait_forever, nullptr, 0, nullptr);
    Sleep(50);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    SuspendThread(t);
    BOOL got = GetThreadContext(t, &c);
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(c.PC_), &module);
#ifdef __i386__
    if (!module) module = GetModuleHandleW(L"ntdll.dll");  // the translator is where it leaves 32-bit code
#endif
    printf("waiting: context %d, in ntdll %d\n", got, module == GetModuleHandleW(L"ntdll.dll"));
    ResumeThread(t);
    TerminateThread(t, 6);
    DWORD wait = WaitForSingleObject(t, 5000), code = 0;
    GetExitCodeThread(t, &code);
    printf("waiting: ended %lu with %lu\n", wait, code);

    // Behind the other programs, and back.
    printf("priority class: %lx", GetPriorityClass(GetCurrentProcess()));
    const DWORD classes[] = {IDLE_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS};
    for (DWORD cls : classes)
        SetPriorityClass(GetCurrentProcess(), cls), printf(" %lx", GetPriorityClass(GetCurrentProcess()));
    printf("\n");

    t = CreateThread(nullptr, 0, spin, nullptr, 0, nullptr);
    while (!g_count) Sleep(1);
    SuspendThread(t);
    c.ContextFlags = CONTEXT_FULL;
    GetThreadContext(t, &c);
    c.PC_ = reinterpret_cast<uintptr_t>(&elsewhere);
    BOOL set = SetThreadContext(t, &c);
    ResumeThread(t);
    wait = WaitForSingleObject(t, 5000);
    GetExitCodeThread(t, &code);
    printf("redirected: set %d, ran %ld, ended %lu with %lu\n", set, g_redirected, wait, code);

    t = CreateThread(nullptr, 0, wait_forever, nullptr, CREATE_SUSPENDED, nullptr);
    c.ContextFlags = CONTEXT_FULL;
    got = GetThreadContext(t, &c);
    printf("new: context %d, starts at its routine %d\n", got, c.ARG_ == reinterpret_cast<uintptr_t>(&wait_forever));
    TerminateThread(t, 8);
    wait = WaitForSingleObject(t, 5000);
    printf("new: ended %lu\n", wait);

    // 4 x 4 pixels, 0x20 bytes into a section.
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 0x1000, nullptr);
    auto *view = static_cast<uint32_t *>(MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = 4;
    info.bmiHeader.biHeight = -4;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, section, 0x20);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bitmap);
    SetPixel(dc, 1, 0, RGB(1, 2, 3));
    GdiFlush();
    printf("section bitmap: %d, pixel %06x, before it %x\n", bitmap && bits, view[8 + 1] & 0xFFFFFF, view[7]);
    view[8] = 0x00C08040;
    printf("section bitmap: written pixel %06lx\n", GetPixel(dc, 0, 0));
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);

    t = CreateThread(nullptr, 2 << 20, big_stack, nullptr, 0, nullptr);
    WaitForSingleObject(t, 5000);
    code = 0;
    GetExitCodeThread(t, &code);
    CloseHandle(t);
    printf("large stack: %lu\n", code);

    // Resuming a suspended child process via OpenThread+ResumeThread and via NtResumeProcess.
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    auto spawn_suspended = [&](PROCESS_INFORMATION &pi) {
        wchar_t cmd[MAX_PATH + 16] = {};
        wsprintfW(cmd, L"\"%s\" r", self);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        return CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi) != 0;
    };
    {
        PROCESS_INFORMATION pi{};
        BOOL ok = spawn_suspended(pi);
        DWORD prev = (DWORD)-1, w = WAIT_FAILED, rc = 0;
        if (ok) {
            HANDLE ot = OpenThread(THREAD_SUSPEND_RESUME, FALSE, pi.dwThreadId);
            if (ot) {
                prev = ResumeThread(ot);
                CloseHandle(ot);
            }
            w = WaitForSingleObject(pi.hProcess, 5000);
            GetExitCodeProcess(pi.hProcess, &rc);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        printf("remote open resume: ok %d, prev %lu, ended %lu with %lu\n", ok, prev, w, rc);
    }
    {
        using NtResumeProcessFn = LONG(NTAPI *)(HANDLE);
        auto pNtResumeProcess = reinterpret_cast<NtResumeProcessFn>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtResumeProcess"));
        PROCESS_INFORMATION pi{};
        BOOL ok = spawn_suspended(pi);
        LONG st = -1;
        DWORD w = WAIT_FAILED, rc = 0;
        if (ok && pNtResumeProcess) {
            st = pNtResumeProcess(pi.hProcess);
            w = WaitForSingleObject(pi.hProcess, 5000);
            GetExitCodeProcess(pi.hProcess, &rc);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        printf("remote process resume: ok %d, status %ld, ended %lu with %lu\n", ok, st, w, rc);
    }
    return 0;
}
