// Whose the folders are: Windows' own belong to the system and users may read there, which programs check before they trust what is in them.
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>

static void show(const wchar_t* path) {
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD e = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &dacl, nullptr, &sd);
    if (e) return void(printf("%ls: error %lu\n", path, e));
    wchar_t name[64] = L"?", domain[64] = L"";
    DWORD n = 64, m = 64;
    SID_NAME_USE use = SidTypeUnknown;
    LPWSTR sid = nullptr;
    ConvertSidToStringSidW(owner, &sid);
    if (!wcsncmp(sid, L"S-1-5-80-", 9)) wcscpy(name, L"TrustedInstaller");  // its name is known once services run
    else LookupAccountSidW(nullptr, owner, name, &n, domain, &m, &use);
    LPWSTR text = nullptr;
    ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr);
    HANDLE token = nullptr, copy = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token);
    DuplicateToken(token, SecurityImpersonation, &copy);
    GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    PRIVILEGE_SET set;
    DWORD size = sizeof set, granted = 0;
    BOOL may = FALSE;
    PSECURITY_DESCRIPTOR whole = nullptr;
    GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &whole);
    AccessCheck(whole, copy, FILE_GENERIC_WRITE, &map, &set, &size, &granted, &may);
    printf("%ls: %ls, %ls, %s\n", path, use == SidTypeUser ? L"the user" : name, text, may ? "may write" : "may not write");
}

// Rights for PRINCIPAL_SELF are for whom the caller of the check names. COM asks so whether a service may call a program back.
static void self() {
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:(A;;0x3;;;PS)", SDDL_REVISION_1, &sd, nullptr);
    HANDLE token = nullptr, copy = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token);
    DuplicateToken(token, SecurityImpersonation, &copy);
    alignas(8) BYTE user[256], system[SECURITY_MAX_SID_SIZE];
    DWORD n = 0, size = sizeof system;
    GetTokenInformation(token, TokenUser, user, sizeof user, &n);
    CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &size);
    PSID const all[] = {reinterpret_cast<TOKEN_USER*>(user)->User.Sid, system, nullptr};
    const char* const names[] = {"the user", "the system", "nobody"};
    for (int i = 0; i < 3; ++i) {
        GENERIC_MAPPING map{};
        PRIVILEGE_SET set;
        DWORD room = sizeof set, granted = 0;
        BOOL may = FALSE;
        AccessCheckByType(sd, all[i], copy, MAXIMUM_ALLOWED, nullptr, 0, &map, &set, &room, &granted, &may);
        // The same for a list of objects, with an answer for each.
        GUID kinds[2] = {{1}, {2}};
        OBJECT_TYPE_LIST list[2] = {{ACCESS_OBJECT_GUID, 0, &kinds[0]}, {ACCESS_PROPERTY_SET_GUID, 0, &kinds[1]}};
        DWORD each[2] = {9, 9}, status[2] = {9, 9};
        room = sizeof set;
        const BOOL ok = AccessCheckByTypeResultList(sd, all[i], copy, MAXIMUM_ALLOWED, list, 2, &map, &set, &room, each, status);
        printf("self is %s: %d, %lx; of a list %d: %lu %lx, %lu %lx\n", names[i], may, granted, ok, status[0], each[0], status[1], each[1]);
    }
}

int main() {
    const wchar_t* const all[] = {L"C:\\", L"C:\\Windows", L"C:\\Program Files", L"C:\\Windows\\System32", L"C:\\Windows\\System32\\ntdll.dll", L"C:\\Windows\\Temp"};
    for (const wchar_t* p : all) show(p);
    CreateDirectoryW(L"C:\\Program Files\\Pnt Owners", nullptr);
    show(L"C:\\Program Files\\Pnt Owners");
    // What a program sets stays.
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &sd, nullptr);
    printf("set: %d\n", SetFileSecurityW(L"C:\\Program Files\\Pnt Owners", DACL_SECURITY_INFORMATION, sd));
    show(L"C:\\Program Files\\Pnt Owners");
    RemoveDirectoryW(L"C:\\Program Files\\Pnt Owners");
    self();
}
