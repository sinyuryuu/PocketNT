// Cross-process context access and completion while the target process stays alive.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(__i386__)
#define PC_ Eip
#define ENTRY_ Eax
#define INTEGER_ Ebx
#elif defined(__x86_64__)
#define PC_ Rip
#define ENTRY_ Rcx
#define INTEGER_ Rbx
#else
#define PC_ Pc
#define ENTRY_ X[0]
#define INTEGER_ X[19]
#endif

static bool passed = true;
static void check(const char* name, bool ok) {
    std::printf("%s: %d\n", name, ok);
    passed &= ok;
}
static DWORD WINAPI remote_return(void* value) { return static_cast<DWORD>(reinterpret_cast<uintptr_t>(value)); }

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "child") == 0) return 17;
    if (argc == 3 && std::strcmp(argv[1], "--report") == 0) {
        if (!std::freopen(argv[2], "w", stdout)) return 2;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t self[MAX_PATH]{}, command[MAX_PATH + 20]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(command, MAX_PATH + 20, L"\"%ls\" child", self);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const bool created = CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                                        nullptr, nullptr, &si, &pi);
    check("created suspended child", created);
    if (!created) return 1;
    using QueryObject = LONG (NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);
    auto query = reinterpret_cast<QueryObject>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject"));
    ULONG basic[14]{};
    check("granted thread rights", query && query(pi.hThread, 0, basic, sizeof basic, nullptr) == 0 &&
          !(basic[1] & MAXIMUM_ALLOWED) && (basic[1] & THREAD_SUSPEND_RESUME));
    CONTEXT initial{};
    initial.ContextFlags = CONTEXT_FULL;
    const bool got = GetThreadContext(pi.hThread, &initial);
    check("initial remote context", got && initial.PC_ && initial.ENTRY_);
    if (!got) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        return 1;
    }
    CONTEXT changed = initial;
    changed.ContextFlags = CONTEXT_INTEGER;
    changed.INTEGER_ ^= 0x13579;
    bool set = SetThreadContext(pi.hThread, &changed);
    CONTEXT observed{};
    observed.ContextFlags = CONTEXT_INTEGER;
    check("remote integer round trip", set && GetThreadContext(pi.hThread, &observed) && observed.INTEGER_ == changed.INTEGER_);
    initial.ContextFlags = CONTEXT_INTEGER;
    check("restore remote integers", SetThreadContext(pi.hThread, &initial));

    const uintptr_t entry = static_cast<uintptr_t>(initial.ENTRY_);
#ifdef __aarch64__
    const unsigned char loop[] = {0x00, 0x00, 0x00, 0x14}; // b .
#else
    const unsigned char loop[] = {0xEB, 0xFE}; // jmp .
#endif
    unsigned char saved[sizeof loop]{};
    DWORD old = 0;
    SIZE_T bytes = 0;
    bool patched = ReadProcessMemory(pi.hProcess, reinterpret_cast<void*>(entry), saved, sizeof saved, &bytes) &&
                   bytes == sizeof saved && VirtualProtectEx(pi.hProcess, reinterpret_cast<void*>(entry), sizeof loop, PAGE_EXECUTE_READWRITE, &old) &&
                   WriteProcessMemory(pi.hProcess, reinterpret_cast<void*>(entry), loop, sizeof loop, &bytes) && bytes == sizeof loop &&
                   FlushInstructionCache(pi.hProcess, reinterpret_cast<void*>(entry), sizeof loop);
    check("hold child at entry", patched);
    bool at_entry = false, suspended = true, suspend_ok = true;
    if (patched) {
        for (int i = 0; i < 50 && !at_entry; ++i) {
            suspend_ok &= ResumeThread(pi.hThread) == 1;
            suspended = false;
            Sleep(20);
            DWORD previous = SuspendThread(pi.hThread);
            if (previous == static_cast<DWORD>(-1)) { suspend_ok = false; break; }
            suspended = true;
            suspend_ok &= previous == 0;
            observed.ContextFlags = CONTEXT_CONTROL;
            at_entry = GetThreadContext(pi.hThread, &observed) && observed.PC_ == entry;
        }
    }
    check("remote suspend and resume", suspend_ok);
    check("live remote entry context", at_entry);
    if (at_entry) {
        auto local = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(local);
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(local + dos->e_lfanew);
        uintptr_t base = entry - nt->OptionalHeader.AddressOfEntryPoint;
        auto fn = reinterpret_cast<LPTHREAD_START_ROUTINE>(base + reinterpret_cast<uintptr_t>(&remote_return) - reinterpret_cast<uintptr_t>(local));
        HANDLE thread = CreateRemoteThread(pi.hProcess, nullptr, 0, fn, reinterpret_cast<void*>(42), 0, nullptr);
        check("created remote thread", thread != nullptr);
        DWORD code = 0;
        check("remote thread completion", thread && WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0 &&
              GetExitCodeThread(thread, &code) && code == 42);
        check("target remains alive", WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT);
        if (thread) CloseHandle(thread);
        thread = CreateRemoteThread(pi.hProcess, nullptr, 0, fn, reinterpret_cast<void*>(STILL_ACTIVE), 0, nullptr);
        check("exit 259 still signals", thread && WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0 &&
              GetExitCodeThread(thread, &code) && code == STILL_ACTIVE);
        if (thread) CloseHandle(thread);
        HANDLE limited = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pi.dwProcessId);
        using CreateThreadNative = LONG (NTAPI*)(HANDLE*, ACCESS_MASK, void*, HANDLE, LPTHREAD_START_ROUTINE,
                                                void*, ULONG, SIZE_T, SIZE_T, SIZE_T, void*);
        auto create = reinterpret_cast<CreateThreadNative>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateThreadEx"));
        thread = nullptr;
        LONG denied = create && limited ? create(&thread, THREAD_ALL_ACCESS, nullptr, limited, fn, nullptr, 0, 0, 0, 0, nullptr) : 0;
        check("remote create needs rights", limited && create && denied == static_cast<LONG>(0xC0000022) && !thread);
        if (thread) CloseHandle(thread);
        if (limited) CloseHandle(limited);
    }
    if (patched && suspended) {
        bool restored = WriteProcessMemory(pi.hProcess, reinterpret_cast<void*>(entry), saved, sizeof saved, &bytes) &&
                        FlushInstructionCache(pi.hProcess, reinterpret_cast<void*>(entry), sizeof saved);
        DWORD ignored;
        restored &= VirtualProtectEx(pi.hProcess, reinterpret_cast<void*>(entry), sizeof saved, old, &ignored);
        restored &= ResumeThread(pi.hThread) == 1;
        DWORD code = 0;
        check("child continues and exits", restored && WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0 &&
              GetExitCodeProcess(pi.hProcess, &code) && code == 17);
    }
    if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return passed ? 0 : 1;
}
