// Mandatory labels: tokens, processes and threads always have one, anything else only if somebody gave it one. The speech library
// of Windows does not use a section of its own that has lost the label.
#include <windows.h>
#include <sddl.h>

#include <cstdio>
#include <initializer_list>

static void look(const char* what, HANDLE h) {
    alignas(8) BYTE b[256];
    DWORD n = 0;
    ACL* acl = nullptr;
    BOOL there = FALSE, usual = FALSE;
    if (!GetKernelObjectSecurity(h, LABEL_SECURITY_INFORMATION, b, sizeof b, &n) || !GetSecurityDescriptorSacl(b, &there, &acl, &usual)) {
        printf("%s: error %lu\n", what, GetLastError());
        return;
    }
    SYSTEM_MANDATORY_LABEL_ACE* ace = nullptr;
    if (!there || !acl || !GetAce(acl, 0, reinterpret_cast<void**>(&ace))) {
        printf("%s: none\n", what);
        return;
    }
    SID* sid = reinterpret_cast<SID*>(&ace->SidStart);
    printf("%s: type %x, a label's SID %d, level at least medium %d\n", what, ace->Header.AceType, sid->IdentifierAuthority.Value[5] == 16,
           sid->SubAuthority[0] >= 0x2000);
}

static void given(const char* what, HANDLE h) {
    alignas(8) BYTE b[1024];
    DWORD n = 0;
    ACL* acl = nullptr;
    BOOL there = FALSE, usual = FALSE;
    SYSTEM_MANDATORY_LABEL_ACE* ace = nullptr;
    if (!h || h == INVALID_HANDLE_VALUE || !GetKernelObjectSecurity(h, LABEL_SECURITY_INFORMATION, b, sizeof b, &n))
        printf("%s: error %lu\n", what, GetLastError());
    else if (!GetSecurityDescriptorSacl(b, &there, &acl, &usual) || !there || !acl || !GetAce(acl, 0, reinterpret_cast<void**>(&ace)))
        printf("%s: none\n", what);
    else
        printf("%s: level %lx, mask %lx\n", what, *GetSidSubAuthority(&ace->SidStart, 0), ace->Mask);
}

int main() {
    HANDLE token = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token);
    look("token", token);
    look("process", GetCurrentProcess());
    look("thread", GetCurrentThread());
    HANDLE same = OpenProcess(PROCESS_ALL_ACCESS, FALSE, GetCurrentProcessId());
    look("opened process", same);
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    HANDLE file = CreateFileW(path, READ_CONTROL, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    look("file", file);

    lstrcatW(path, L".tmp");
    for (const wchar_t* text : {L"D:(A;;GA;;;WD)", L"D:(A;;GA;;;WD)S:(ML;;NW;;;LW)", L"D:(A;;GA;;;WD)S:(ML;;NWNR;;;ME)"}) {
        printf("given %ls\n", text);
        SECURITY_ATTRIBUTES sa{sizeof sa};
        ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
        HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, 4096, L"pnt-labels");
        given("section", section);
        HANDLE opened = OpenFileMappingW(READ_CONTROL | WRITE_OWNER, FALSE, L"pnt-labels");
        given("section, opened", opened);
        given("section, no name", CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, 4096, nullptr));
        HANDLE event = CreateEventW(&sa, TRUE, FALSE, nullptr);
        given("event", event);
        given("mutex", CreateMutexW(&sa, FALSE, nullptr));
        given("semaphore", CreateSemaphoreW(&sa, 0, 1, nullptr));
        given("timer", CreateWaitableTimerW(&sa, TRUE, nullptr));
        HANDLE made = CreateFileW(path, GENERIC_ALL, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        given("file", made);
        CloseHandle(made);
        HANDLE pipe = CreateNamedPipeW(L"\\\\.\\pipe\\pnt-labels", PIPE_ACCESS_DUPLEX, 0, 1, 0, 0, 0, &sa);
        given("pipe", pipe);
        CloseHandle(pipe);

        PSECURITY_DESCRIPTOR low = nullptr;
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;;NW;;;LW)", SDDL_REVISION_1, &low, nullptr);
        SetKernelObjectSecurity(event, LABEL_SECURITY_INFORMATION, low);
        given("event, made low", event);
        SetKernelObjectSecurity(opened, LABEL_SECURITY_INFORMATION, low);
        given("section, made low", section);
        CloseHandle(opened);
        CloseHandle(section);
    }
}
