// Built-in drivers in \Driver and \FileSystem, NtLoadDriver, and DependOnService stripping on write.
#include <windows.h>
#include <winternl.h>

#include <cstdio>
#include <cstring>
#include <cwchar>

struct DirEntry {
    UNICODE_STRING Name;
    UNICODE_STRING TypeName;
};

using OpenDirFn = NTSTATUS(NTAPI*)(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*);
using QueryDirFn = NTSTATUS(NTAPI*)(HANDLE, void*, ULONG, BOOLEAN, BOOLEAN, ULONG*, ULONG*);
using LoadDrvFn = NTSTATUS(NTAPI*)(UNICODE_STRING*);

static bool dir_has(OpenDirFn open_dir, QueryDirFn query_dir, const wchar_t* dir_path, const wchar_t* wanted,
                    const wchar_t* wanted_type) {
    UNICODE_STRING u;
    RtlInitUnicodeString(&u, dir_path);
    OBJECT_ATTRIBUTES oa{};
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE h = nullptr;
    if (open_dir(&h, 1 /*DIRECTORY_QUERY*/, &oa) != 0) return false;
    alignas(8) BYTE buf[8192];
    ULONG ctx = 0, ret = 0;
    bool found = false;
    for (BOOLEAN restart = TRUE;; restart = FALSE) {
        NTSTATUS s = query_dir(h, buf, sizeof buf, FALSE, restart, &ctx, &ret);
        if (s != 0 && s != 0x00000105 /*STATUS_MORE_ENTRIES*/) break;
        for (auto* e = reinterpret_cast<DirEntry*>(buf); e->Name.Buffer; ++e) {
            if (e->Name.Length == wcslen(wanted) * 2 && _wcsnicmp(e->Name.Buffer, wanted, e->Name.Length / 2) == 0 &&
                e->TypeName.Length == wcslen(wanted_type) * 2 &&
                _wcsnicmp(e->TypeName.Buffer, wanted_type, e->TypeName.Length / 2) == 0) {
                found = true;
                break;
            }
        }
        if (found || s == 0) break;
    }
    CloseHandle(h);
    return found;
}

int main() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto open_dir = reinterpret_cast<OpenDirFn>(GetProcAddress(nt, "NtOpenDirectoryObject"));
    auto query_dir = reinterpret_cast<QueryDirFn>(GetProcAddress(nt, "NtQueryDirectoryObject"));
    auto load_drv = reinterpret_cast<LoadDrvFn>(GetProcAddress(nt, "NtLoadDriver"));

    printf("driver objects: tcpip=%d ndis=%d npfs=%d\n",
           dir_has(open_dir, query_dir, L"\\Driver", L"Tcpip", L"Driver"),
           dir_has(open_dir, query_dir, L"\\Driver", L"NDIS", L"Driver"),
           dir_has(open_dir, query_dir, L"\\FileSystem", L"Npfs", L"Driver"));

    UNICODE_STRING ok_drv, missing_drv;
    RtlInitUnicodeString(&ok_drv, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Tcpip");
    RtlInitUnicodeString(&missing_drv, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PntNoSuchDriver");
    printf("load driver: builtin=%lx missing=%lx\n", (unsigned long)load_drv(&ok_drv),
           (unsigned long)load_drv(&missing_drv));

    const wchar_t* sub = L"SYSTEM\\CurrentControlSet\\Services\\PntTestDepSvc";
    HKEY k = nullptr;
    LONG cr = RegCreateKeyExW(HKEY_LOCAL_MACHINE, sub, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr);
    const wchar_t deps[] = L"Tcpip\0AFD\0NDIS\0RpcSs\0";
    LONG sr = cr == 0 ? RegSetValueExW(k, L"DependOnService", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(deps), sizeof deps) : cr;
    wchar_t out[128] = {};
    DWORD type = 0, len = sizeof out;
    LONG qr = sr == 0 ? RegQueryValueExW(k, L"DependOnService", nullptr, &type, reinterpret_cast<BYTE*>(out), &len) : sr;
    if (k) RegCloseKey(k);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, sub);
    printf("depend on service: %ld %ld %ld type=%lu kept=", cr, sr, qr, type);
    for (const wchar_t* p = out; *p; p += wcslen(p) + 1) printf("%ls ", p);
    printf("\n");
    return 0;
}
