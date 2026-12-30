// The security that a program gives a registry key is there when it is asked for, also in another process and by another handle, and
// goes with the key. crypt32 gives its list of the user's root certificates one, and makes the list again when it finds another:
// that ended every connection of Edge, again and again. Nothing of it is enforced.
#include <windows.h>
#include <sddl.h>

#include <cstdio>
#include <cwchar>

static const wchar_t kKey[] = L"Software\\PocketNT security";
static const SECURITY_INFORMATION kAll = DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;

static void show(const char* what) {
    HKEY k;
    if (const LSTATUS e = RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &k)) return (void)printf("%s: error %ld\n", what, e);
    alignas(8) BYTE sd[1024];
    DWORD n = sizeof sd;
    LPWSTR text = nullptr;
    const LSTATUS e = RegGetKeySecurity(k, kAll, sd, &n);
    if (!e && ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, kAll, &text, nullptr)) printf("%s: %ls\n", what, text);
    else printf("%s: error %ld\n", what, e ? e : GetLastError());
    LocalFree(text);
    RegCloseKey(k);
}

static void give(HKEY k, SECURITY_INFORMATION what, const wchar_t* text) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &sd, nullptr);
    if (const LSTATUS e = RegSetKeySecurity(k, what, sd)) printf("%ls: error %ld\n", text, e);
    LocalFree(sd);
}

int wmain(int argc, wchar_t**) {
    if (argc > 1) return show("another process"), 0;
    RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
    HKEY k;
    RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_ALL_ACCESS | WRITE_DAC | WRITE_OWNER, nullptr, &k, nullptr);
    HANDLE values = CreateEventW(nullptr, TRUE, FALSE, nullptr), security = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HKEY a, b;
    RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &a);
    RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &b);
    RegNotifyChangeKeyValue(a, FALSE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, values, TRUE);
    RegNotifyChangeKeyValue(b, FALSE, REG_NOTIFY_CHANGE_SECURITY, security, TRUE);
    give(k, DACL_SECURITY_INFORMATION, L"D:(A;;KA;;;SY)(A;;KR;;;WD)");
    show("a list of rights");
    printf("who waits for that hears of it: %d, who waits for values: %d\n", WaitForSingleObject(security, 2000) == WAIT_OBJECT_0,
           WaitForSingleObject(values, 200) == WAIT_OBJECT_0);
    give(k, LABEL_SECURITY_INFORMATION, L"S:(ML;;NW;;;HI)");
    show("a label too");

    wchar_t me[MAX_PATH], cmd[MAX_PATH + 20];
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    swprintf(cmd, MAX_PATH + 20, L"\"%ls\" again", me);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    fflush(stdout);
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) WaitForSingleObject(pi.hProcess, 20000);

    give(k, DACL_SECURITY_INFORMATION, L"D:(A;;KA;;;BA)");
    show("another list, the label stays");
    RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
    HKEY anew;
    RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &anew, nullptr);
    show("deleted and made again");
    RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
}
