// What a new registry key gets for its security: what it is made with, else what its parent has for the keys below it. The lines are what
// Windows 11 says, with the user's own number taken out.
#include <windows.h>
#include <sddl.h>

#include <cstdio>
#include <cwchar>
#include <string>

static const wchar_t kTop[] = L"Software\\PocketNT new key";
static std::wstring g_me;

static void show(HKEY k, SECURITY_INFORMATION what = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION) {
    alignas(8) BYTE sd[1024];
    DWORD n = sizeof sd;
    LPWSTR text = nullptr;
    if (const LSTATUS e = RegGetKeySecurity(k, what, sd, &n)) return (void)printf("error %ld\n", e);
    ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, what, &text, nullptr);
    std::wstring s = text ? text : L"?";
    for (size_t at; (at = s.find(g_me)) != s.npos;) s.replace(at, g_me.size(), L"USER");
    printf("%ls\n", s.c_str());
    LocalFree(text);
}

static PSECURITY_DESCRIPTOR made_of(const wchar_t* text) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &sd, nullptr)) printf("%ls?\n", text);
    return sd;
}

static HKEY make(const wchar_t* path, const wchar_t* text = nullptr) {
    SECURITY_ATTRIBUTES a{sizeof a, text ? made_of(text) : nullptr, FALSE};
    HKEY k = nullptr;
    const LSTATUS e = RegCreateKeyExW(HKEY_CURRENT_USER, (std::wstring(kTop) + path).c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS,
                                      text ? &a : nullptr, &k, nullptr);
    printf("%ls%ls%ls: ", path, text ? L" with " : L"", text ? text : L"");
    if (e) printf("error %ld\n", e);
    else show(k);
    return k;
}

static void give(HKEY k, SECURITY_INFORMATION what, const wchar_t* text) {
    printf("given %ls: ", text);
    if (const LSTATUS e = RegSetKeySecurity(k, what, made_of(text))) printf("error %ld, ", e);
    show(k);
}

int main() {
    HANDLE token;
    alignas(8) BYTE user[256];
    DWORD n;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    GetTokenInformation(token, TokenUser, user, sizeof user, &n);
    LPWSTR me;
    ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, &me);
    g_me = me;
    RegDeleteTreeW(HKEY_CURRENT_USER, kTop);
    RegCreateKeyExW(HKEY_CURRENT_USER, kTop, 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, reinterpret_cast<HKEY*>(&token), nullptr);

    make(L"\\list", L"D:(A;;KA;;;WD)(A;;KR;;;BU)");
    make(L"\\list", L"D:(A;;KA;;;SY)(A;;KA;;;WD)");  // it is there: nothing changes
    make(L"\\protected", L"D:P(A;;KA;;;WD)");
    make(L"\\generic", L"D:(A;;GA;;;WD)(A;CI;GR;;;BU)");
    make(L"\\a", L"D:(A;CI;KA;;;WD)(A;CIIO;KR;;;BU)(A;CINP;KR;;;AU)(A;OI;KR;;;BA)(A;;KR;;;SY)");
    make(L"\\a\\b");
    make(L"\\a\\b\\c");
    make(L"\\a\\own", L"D:(A;;KA;;;WD)");
    make(L"\\creator", L"D:(A;CIIO;KA;;;CO)(A;CI;KA;;;WD)");
    make(L"\\creator\\b");
    make(L"\\for below", L"D:(A;CI;GA;;;WD)(A;CIIO;GR;;;BU)");
    make(L"\\for below\\b");
    make(L"\\deny", L"D:P(D;CI;SD;;;AN)(A;CI;KA;;;WD)");
    make(L"\\deny\\b");
    make(L"\\empty", L"D:");
    const SECURITY_INFORMATION both = DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;
    show(make(L"\\label", L"D:(A;CI;KA;;;WD)S:(ML;CI;NW;;;LW)"), both);
    show(make(L"\\label\\b"), both);

    HKEY k = make(L"\\later", L"D:(A;CI;KA;;;WD)");
    make(L"\\later\\before");
    give(k, DACL_SECURITY_INFORMATION, L"D:(A;CI;GA;;;WD)(A;CI;GX;;;BU)");
    give(k, DACL_SECURITY_INFORMATION, L"D:AI(A;CI;KA;;;WD)");
    give(k, DACL_SECURITY_INFORMATION, L"D:ARAI(A;CI;KA;;;WD)");
    give(k, DACL_SECURITY_INFORMATION, L"D:P(A;CI;KA;;;WD)(A;CI;KR;;;SY)");
    make(L"\\later\\before");
    make(L"\\later\\after");
    give(k, DACL_SECURITY_INFORMATION, L"D:(A;CI;KA;;;WD)");
    HKEY e;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kTop) + L"\\empty").c_str(), 0, WRITE_DAC, &e)) RegSetKeySecurity(e, DACL_SECURITY_INFORMATION, made_of(L"D:(A;;KA;;;WD)"));
    printf("gone: %ld\n", RegDeleteTreeW(HKEY_CURRENT_USER, kTop));
}
