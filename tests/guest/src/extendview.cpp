// NtExtendSection makes the new pages available in views already mapped with MEM_RESERVE.
#include <windows.h>
#include <cstdio>

using Create = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, void*, LARGE_INTEGER*, ULONG, ULONG, HANDLE);
using Map = LONG(NTAPI*)(HANDLE, HANDLE, void**, ULONG_PTR, SIZE_T, LARGE_INTEGER*, SIZE_T*, ULONG, ULONG, ULONG);
using Extend = LONG(NTAPI*)(HANDLE, LARGE_INTEGER*);

static bool page(void* address, DWORD state, DWORD prot) {
    MEMORY_BASIC_INFORMATION m{};
    return VirtualQuery(address, &m, sizeof m) && m.Type == MEM_MAPPED && m.State == state && m.Protect == prot;
}

int main() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto create = reinterpret_cast<Create>(GetProcAddress(nt, "NtCreateSection"));
    auto map = reinterpret_cast<Map>(GetProcAddress(nt, "NtMapViewOfSection"));
    auto extend = reinterpret_cast<Extend>(GetProcAddress(nt, "NtExtendSection"));
    if (!create || !map || !extend) return 1;
    char name[64];
    sprintf(name, "extend-%lu.tmp", GetCurrentProcessId());
    HANDLE file = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE || SetFilePointer(file, 0x3000, nullptr, FILE_BEGIN) != 0x3000 || !SetEndOfFile(file)) return 2;
    HANDLE section;
    if (create(&section, SECTION_ALL_ACCESS, nullptr, nullptr, PAGE_READWRITE, SEC_COMMIT, file) < 0) return 3;
    DWORD protection[] = {PAGE_READWRITE, PAGE_READONLY, PAGE_WRITECOPY};
    volatile char* views[3];
    for (int i = 0; i < 3; ++i) {
        void* base = nullptr;
        SIZE_T size = 0x2000000;
        if (map(section, GetCurrentProcess(), &base, 0, 0, nullptr, &size, 2, MEM_RESERVE, protection[i]) < 0) return 4;
        views[i] = static_cast<char*>(base);
        if (!page(static_cast<char*>(base) + 0x3010, MEM_RESERVE, 0)) return 5;
    }
    LARGE_INTEGER length{};
    length.QuadPart = 0x10000;
    if (extend(section, &length) < 0 || GetFileSize(file, nullptr) != 0x10000) return 6;
    for (int i = 0; i < 3; ++i) {
        char* p = const_cast<char*>(views[i]);
        if (!page(p + 0x3010, MEM_COMMIT, protection[i]) || !page(p + 0xffff, MEM_COMMIT, protection[i]) ||
            !page(p + 0x10010, MEM_RESERVE, 0)) return 7;
    }
    views[0][0x3010] = 42;
    if (views[1][0x3010] != 42 || views[2][0x3010] != 42) return 8;
    views[2][0x3010] = 17;
    if (views[0][0x3010] != 42 || views[2][0x3010] != 17) return 9;
    puts("extension: shared, read-only and private views ok");
    return 0;
}
