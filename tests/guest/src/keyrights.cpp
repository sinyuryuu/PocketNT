// The rights that a handle to a registry key has (NtQueryObject): those that were given, not the words they were asked for with. Office's
// virtual registry leaves a key out when its handle may not read.
#include <windows.h>
#include <winternl.h>

#include <cstdio>

static const wchar_t kKey[] = L"Software\\PocketNTKeyRights";

static void rights(const char* what, HKEY key) {
    PUBLIC_OBJECT_BASIC_INFORMATION i{};
    const NTSTATUS s = NtQueryObject(key, ObjectBasicInformation, &i, sizeof i, nullptr);
    printf("%s: %lx, rights %lx\n", what, s, i.GrantedAccess & ~(KEY_WOW64_64KEY | KEY_WOW64_32KEY));
    RegCloseKey(key);
}
static void open(const char* what, REGSAM asked) {
    HKEY key = nullptr;
    if (const LSTATUS e = RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, asked, &key)) printf("%s: error %ld\n", what, e);
    else rights(what, key);
}

int main() {
    HKEY key = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, MAXIMUM_ALLOWED, nullptr, &key, nullptr);
    rights("created, all that is allowed", key);
    open("all that is allowed", MAXIMUM_ALLOWED);
    open("the same, 64 bit", MAXIMUM_ALLOWED | KEY_WOW64_64KEY);
    open("KEY_READ", KEY_READ);
    open("KEY_QUERY_VALUE", KEY_QUERY_VALUE);
    open("GENERIC_READ", GENERIC_READ);
    open("GENERIC_WRITE", GENERIC_WRITE);
    open("GENERIC_ALL", GENERIC_ALL);
    RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
}
