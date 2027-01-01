// A program started without an administrator's rights: what it is told about itself, and that its children are the same.
#include <windows.h>
#include <sddl.h>
#include <winioctl.h>
#include <winsafer.h>

#include <cstdio>
#include <cwchar>

static void who(const char* name, HANDLE t) {
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    GetTokenInformation(t, TokenElevation, &e, sizeof e, &n);
    alignas(8) BYTE b[2048];
    GetTokenInformation(t, TokenIntegrityLevel, b, sizeof b, &n);
    const DWORD level = *GetSidSubAuthority(reinterpret_cast<TOKEN_MANDATORY_LABEL*>(b)->Label.Sid, 0);
    GetTokenInformation(t, TokenPrivileges, b, sizeof b, &n);
    const DWORD privileges = reinterpret_cast<TOKEN_PRIVILEGES*>(b)->PrivilegeCount;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins;
    AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins);
    HANDLE copy = nullptr;
    DuplicateToken(t, SecurityImpersonation, &copy);
    BOOL member = 9;
    CheckTokenMembership(copy, admins, &member);
    LUID_AND_ATTRIBUTES debug{};
    LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &debug.Luid);
    TOKEN_PRIVILEGES want{1, {debug}};
    want.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(0);
    AdjustTokenPrivileges(t, FALSE, &want, 0, nullptr, nullptr);
    const DWORD error = GetLastError();
    printf("%s: elevated %lu, administrator %d, integrity %lx, %s privileges, may debug: %d\n", name, e.TokenIsElevated, member, level,
           privileges > 20 ? "all" : privileges == 1 ? "one of the" : "few", error == 0);
    CloseHandle(copy);
}

// What scripts ask to find out whether an administrator runs them.
static void asks(const char* name) {
    HANDLE filters = CreateFileW(L"\\\\.\\FltMgr", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    const DWORD f = filters == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    HANDLE disk = CreateFileW(L"\\\\.\\C:", FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    ULONG dirty = 9;
    DWORD n = 0;
    const DWORD d = DeviceIoControl(disk, FSCTL_IS_VOLUME_DIRTY, nullptr, 0, &dirty, sizeof dirty, &n, nullptr) ? 0 : GetLastError();
    HKEY k = nullptr;
    const LSTATUS r = RegOpenKeyExW(HKEY_USERS, L"S-1-5-19", 0, KEY_READ, &k);
    printf("%s: filters %lu, disk %lu (dirty %lu), a service's settings %ld\n", name, f, d, dirty, r);
}

static void start(HANDLE t, const wchar_t* what) {
    wchar_t self[MAX_PATH], line[400];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, 400, L"\"%ls\" %ls", self, what);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const BOOL ok = t ? CreateProcessAsUserW(t, nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)
                      : CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
    if (!ok) {
        printf("not started: %lu\n", GetLastError());
        return;
    }
    WaitForSingleObject(pi.hProcess, 20000);
}

// Nobody: what a thread is that hides who it is.
static void anonymous() {
    const BOOL ok = ImpersonateAnonymousToken(GetCurrentThread());
    HANDLE t = nullptr;
    const BOOL opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &t);
    alignas(8) BYTE b[256];
    DWORD n = 0, level = 9;
    LPWSTR sid = nullptr;
    if (GetTokenInformation(t, TokenUser, b, sizeof b, &n)) ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(b)->User.Sid, &sid);
    GetTokenInformation(t, TokenImpersonationLevel, &level, sizeof level, &n);
    RevertToSelf();
    const BOOL again = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &t);
    printf("nobody: %d, a token %d, %ls, level %lu; afterwards %d, error %lu\n", ok, opened, sid ? sid : L"?", level, again, GetLastError());
}

// A token for the first thread of a child, as Chromium gives one to each of its children. This thread stays who it is: the thread
// pool, which looks at the TEB for that, would not wait for anything any more.
static void CALLBACK signals(void* event, BOOLEAN) {
    SetEvent(event);
}

static void for_child(HANDLE token) {
    wchar_t self[MAX_PATH], line[400];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, 400, L"\"%ls\" quiet", self);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    HANDLE copy = nullptr, wait = nullptr, ended = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    DuplicateTokenEx(token, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenImpersonation, &copy);
    const BOOL started = CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    const BOOL given = SetThreadToken(&pi.hThread, copy);
    HANDLE t = nullptr;
    const BOOL mine = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &t);
    SetLastError(0);
    const BOOL waits = RegisterWaitForSingleObject(&wait, pi.hProcess, signals, ended, INFINITE, WT_EXECUTEONLYONCE);
    const DWORD error = GetLastError();
    ResumeThread(pi.hThread);
    printf("a token for a child: started %d, given %d, mine %d; waits for it %d (error %lu), ended %d\n", started, given, mine, waits, error,
           WaitForSingleObject(ended, 20000) == WAIT_OBJECT_0);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HANDLE t = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &t);
    if (argc > 1 && argv[1][0] == 'q') return 0;
    if (argc > 1) {
        who(argv[1], t);
        asks(argv[1]);
        if (argv[1][0] == 'c') start(nullptr, L"grandchild");
        HANDLE f = CreateFileW(L"C:\\t\\limited.tmp", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        printf("%s writes a file: %d\n", argv[1], f != INVALID_HANDLE_VALUE);
        return 0;
    }
    who("this program", t);
    asks("this program");
    HANDLE lua = nullptr, bare = nullptr, safer = nullptr;
    BOOL ok = CreateRestrictedToken(t, LUA_TOKEN, 0, nullptr, 0, nullptr, 0, nullptr, &lua);
    printf("restricted: %d\n", ok);
    who("as for a user", lua);
    start(lua, L"child");
    ok = CreateRestrictedToken(t, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr, 0, nullptr, &bare);
    printf("without privileges: %d\n", ok);
    who("bare", bare);
    SAFER_LEVEL_HANDLE l = nullptr;
    ok = SaferCreateLevel(SAFER_SCOPEID_USER, SAFER_LEVELID_NORMALUSER, SAFER_LEVEL_OPEN, &l, nullptr) &&
         SaferComputeTokenFromLevel(l, nullptr, &safer, 0, nullptr);
    printf("a level for normal users: %d\n", ok);
    who("safer", safer);
    anonymous();
    for_child(t);
}
