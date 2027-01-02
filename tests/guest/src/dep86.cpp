// The 32-bit half of dep.cpp, which runs this program as it is built (with NX_COMPAT) and as a copy without NX_COMPAT.
//   dep86 flags   what the process is told of data execution prevention, and whether a handler of exceptions that is outside
//                 its images is called. If it is not, the process ends with the access violation, and dep.cpp says so.
//   dep86 set     what SetProcessDEPPolicy does: turn it on, then off again.
#include <windows.h>
#include <cstdio>
#include <cstring>

using Query = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static const char* label() {
    auto* self = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const WORD characteristics = *reinterpret_cast<const WORD*>(self + *reinterpret_cast<const LONG*>(self + 0x3C) + 24 + 70);
    return characteristics & 0x100 ? "32-bit" : "32-bit without NX_COMPAT";  // IMAGE_DLLCHARACTERISTICS_NX_COMPAT
}

static void told(char* out, size_t room) {
    auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess"));
    ULONG flags = 0;
    DWORD dep = 0;
    BOOL permanent = FALSE;
    query(GetCurrentProcess(), 0x22, &flags, sizeof flags, nullptr);  // ProcessExecuteFlags
    GetProcessDEPPolicy(GetCurrentProcess(), &dep, &permanent);
    snprintf(out, room, "flags 0x%02lX, DEP %lu%s", flags, dep, permanent ? ", permanent" : "");
}

static volatile DWORD resume, reached;

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    char text[96];
    if (argc > 1 && !strcmp(argv[1], "set")) {
        char on[96], off[32];
        if (SetProcessDEPPolicy(PROCESS_DEP_ENABLE | PROCESS_DEP_DISABLE_ATL_THUNK_EMULATION)) told(on, sizeof on);
        else snprintf(on, sizeof on, "error %lu", GetLastError());
        if (SetProcessDEPPolicy(0)) snprintf(off, sizeof off, "done");
        else snprintf(off, sizeof off, "error %lu", GetLastError());
        printf("%s, turned on: %s; turned off: %s\n", label(), on, off);
        return 0;
    }
    told(text, sizeof text);
    printf("%s: %s\n", label(), text);
    // The handler, in memory that is executable but no image: it notes that it was called and lets the program go on after the
    // access that failed.
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE, 0, 0x1000, nullptr);
    auto* code = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_WRITE | FILE_MAP_EXECUTE, 0, 0, 0x1000));
    if (!code) return printf("no view, error %lu\n", GetLastError()), 1;
    BYTE* p = code;
    const DWORD at_resume = reinterpret_cast<DWORD>(&resume), at_reached = reinterpret_cast<DWORD>(&reached);
    *p++ = 0x8B, *p++ = 0x44, *p++ = 0x24, *p++ = 0x0C;                                  // mov eax, [esp+12]: the CONTEXT
    *p++ = 0x8B, *p++ = 0x0D, memcpy(p, &at_resume, 4), p += 4;                          // mov ecx, [resume]
    *p++ = 0x89, *p++ = 0x88, *p++ = 0xB8, *p++ = 0, *p++ = 0, *p++ = 0;                 // mov [eax+0xB8], ecx: Eip
    *p++ = 0xC7, *p++ = 0x05, memcpy(p, &at_reached, 4), p += 4, *p++ = 1, *p++ = 0, *p++ = 0, *p++ = 0;  // mov [reached], 1
    *p++ = 0x31, *p++ = 0xC0, *p++ = 0xC3;                                               // ExceptionContinueExecution
    DWORD old;
    VirtualProtect(code, 0x1000, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, 0x1000);
#if defined(__i386__)
    // An exception registration on the stack, first in the thread's list; then an access to address 0.
    __asm__ __volatile__(
        "movl $1f, %0\n\t"
        "pushl %1\n\t"
        "pushl %%fs:0\n\t"
        "movl %%esp, %%fs:0\n\t"
        "xorl %%ecx, %%ecx\n\t"
        "movl (%%ecx), %%eax\n\t"
        "1:\n\t"
        "popl %%fs:0\n\t"
        "addl $4, %%esp\n\t"
        : "=m"(resume)
        : "r"(code)
        : "eax", "ecx", "memory");
#endif
    if (reached) printf("%s: a handler outside the images runs\n", label());
    UnmapViewOfFile(code);
    CloseHandle(mapping);
    return 0;
}
