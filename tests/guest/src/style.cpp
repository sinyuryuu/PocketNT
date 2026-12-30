// The visual style is there also when the user is logged on before it is loaded, which happens once, for the first program that
// asks for it. This one does lsass' part itself: it makes the user's token.
#include <windows.h>
#include <uxtheme.h>
#include <winternl.h>

#include <cstdio>

extern "C" {
NTSTATUS NTAPI NtOpenSection(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*);
NTSTATUS NTAPI NtCreateToken(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*, TOKEN_TYPE, LUID*, LARGE_INTEGER*, void* user, void* groups,
                             void* privileges, TOKEN_OWNER*, TOKEN_PRIMARY_GROUP*, TOKEN_DEFAULT_DACL*, TOKEN_SOURCE*);
}

static NTSTATUS log_on() {
    HANDLE own = nullptr, made = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own);
    static BYTE user[256], groups[4096], privileges[4096];
    DWORD n = 0;
    GetTokenInformation(own, TokenUser, user, sizeof user, &n);
    GetTokenInformation(own, TokenGroups, groups, sizeof groups, &n);
    GetTokenInformation(own, TokenPrivileges, privileges, sizeof privileges, &n);
    PSID sid = reinterpret_cast<TOKEN_USER*>(user)->User.Sid;
    TOKEN_OWNER owner{sid};
    TOKEN_PRIMARY_GROUP primary{sid};
    TOKEN_DEFAULT_DACL dacl{};
    TOKEN_SOURCE source{"test", {}};
    LUID session;
    AllocateLocallyUniqueId(&session);
    LARGE_INTEGER never;
    never.QuadPart = MAXLONGLONG;
    OBJECT_ATTRIBUTES oa{sizeof oa};
    return NtCreateToken(&made, TOKEN_ALL_ACCESS, &oa, TokenPrimary, &session, &never, user, groups, privileges, &owner, &primary, &dacl, &source);
}

// Returns when the style is loaded, or cannot be.
static void load() {
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\Sessions\\1\\Windows\\ThemeSection");
    OBJECT_ATTRIBUTES oa{sizeof oa};
    oa.ObjectName = &name;
    HANDLE section = nullptr;
    NtOpenSection(&section, SECTION_MAP_READ, &oa);
}

int main() {
    printf("logged on: %lx\n", log_on());
    load();
    printf("active: %d, for programs: %d, buttons: %d\n", IsThemeActive(), IsAppThemed(), OpenThemeData(nullptr, L"Button") != nullptr);
}
