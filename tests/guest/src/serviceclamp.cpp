// Built-in hive services cannot promote themselves to automatic start via writes or journal replay,
// while runtime-created third-party services keep their Start value.
#include <windows.h>

#include <cstdio>
#include <cwchar>

static DWORD read_start(const wchar_t* svc) {
    wchar_t path[160];
    swprintf(path, 160, L"SYSTEM\\CurrentControlSet\\Services\\%ls", svc);
    DWORD v = 99, len = sizeof v;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Start", RRF_RT_REG_DWORD, nullptr, &v, &len) != ERROR_SUCCESS)
        return 99;
    return v;
}

static DWORD write_and_read_start(const wchar_t* svc, DWORD v) {
    wchar_t path[160];
    swprintf(path, 160, L"SYSTEM\\CurrentControlSet\\Services\\%ls", svc);
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return 99;
    RegSetValueExW(k, L"Start", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof v);
    DWORD out = 99, len = sizeof out, type = 0;
    RegQueryValueExW(k, L"Start", nullptr, &type, reinterpret_cast<BYTE*>(&out), &len);
    RegCloseKey(k);
    return out;
}

int main() {
    printf("disabled: dosvc=%lu waas=%lu wsearch=%lu\n", read_start(L"DoSvc"), read_start(L"WaaSMedicSvc"),
           read_start(L"WSearch"));
    printf("clamped on write: dosvc=%lu spooler=%lu\n", write_and_read_start(L"DoSvc", 2),
           write_and_read_start(L"Spooler", 2));

    const wchar_t* sub = L"SYSTEM\\CurrentControlSet\\Services\\PntTestStartSvc";
    HKEY k = nullptr;
    RegCreateKeyExW(HKEY_LOCAL_MACHINE, sub, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr);
    DWORD v = 2, out = 99, len = sizeof out, type = 0;
    if (k) {
        RegSetValueExW(k, L"Start", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof v);
        RegQueryValueExW(k, L"Start", nullptr, &type, reinterpret_cast<BYTE*>(&out), &len);
        RegCloseKey(k);
    }
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, sub);
    printf("third-party start: %lu\n", out);
    return 0;
}
