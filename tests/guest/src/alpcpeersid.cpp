// Windows comparison: only this process's randomly named test ALPC ports and primary user are used.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winternl.h>
struct Message { USHORT data, length, type, offset; HANDLE pid, tid; ULONG id; ULONG_PTR view; };
struct PortAttrs {
    ULONG flags;
    SECURITY_QUALITY_OF_SERVICE qos;
    SIZE_T max_message, limits[5];
    ULONG dup_types;
};
extern "C" {
NTSTATUS NTAPI NtAlpcCreatePort(HANDLE*, OBJECT_ATTRIBUTES*, PortAttrs*);
NTSTATUS NTAPI NtAlpcConnectPort(HANDLE*, UNICODE_STRING*, void*, PortAttrs*, ULONG, PSID, Message*, SIZE_T*, void*, void*, LARGE_INTEGER*);
NTSTATUS NTAPI NtAlpcAcceptConnectPort(HANDLE*, HANDLE, ULONG, void*, PortAttrs*, void*, Message*, void*, BOOLEAN);
NTSTATUS NTAPI NtAlpcSendWaitReceivePort(HANDLE, ULONG, Message*, void*, void*, SIZE_T*, void*, LARGE_INTEGER*);
NTSTATUS NTAPI NtAlpcQueryInformation(HANDLE, ULONG, void*, ULONG, ULONG*);
NTSTATUS NTAPI NtAlpcDisconnectPort(HANDLE, ULONG);
}
static void line(const char* text) {
    DWORD n;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    WriteFile(h, text, lstrlenA(text), &n, nullptr);
    WriteFile(h, "\r\n", 2, &n, nullptr);
}
static void check(bool ok, const char* step) {
    if (!ok) { line(step); ExitProcess(1); }
}
static HANDLE client;
static UNICODE_STRING name;
static PortAttrs attrs;
static LARGE_INTEGER timeout() { LARGE_INTEGER t; t.QuadPart = -50000000; return t; }
static DWORD WINAPI connect_client(void*) {
    Message m{}; m.length = sizeof(m);
    SIZE_T bytes = sizeof(m);
    LARGE_INTEGER t = timeout();
    return NtAlpcConnectPort(&client, &name, nullptr, &attrs, 0x20000, nullptr, &m, &bytes, nullptr, nullptr, &t);
}
static bool match(HANDLE p, void* sid, ULONG bytes, DWORD expected) {
    ULONG result = 0x77777777;
    return (DWORD)NtAlpcQueryInformation(p, 3, sid, bytes, &result) == expected && result == 0;
}
static void pointer_bounds(HANDLE h, PSID self) {
    // Only synthetic memory: place a SID header and then its body at a no-access page boundary.
    auto* base = static_cast<BYTE*>(VirtualAlloc(nullptr, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    DWORD old;
    check(base && VirtualProtect(base + 4096, 4096, PAGE_NOACCESS, &old), "FAIL allocate two probe pages");
    const auto* sid = static_cast<const BYTE*>(self);
    for (int i = 0; i < 4; ++i) base[4092 + i] = sid[i];
    check(match(h, base + 4092, 0, 0xc0000005), "FAIL unreadable SID header");
    for (int i = 0; i < 8; ++i) base[4088 + i] = sid[i];
    check(match(h, base + 4088, 0, 0xc0000005), "FAIL unreadable SID body");
    auto* unaligned = static_cast<volatile BYTE*>(base + 1);
    for (DWORD i = 0; i < GetLengthSid(self); ++i) unaligned[i] = sid[i];
    check(match(h, base + 1, 0, 0x80000002), "FAIL SID alignment");
    check(NtAlpcQueryInformation(h, 3, self, 0, reinterpret_cast<ULONG*>(base + 4094)) == (NTSTATUS)0xc0000005,
          "FAIL ReturnLength crosses page");
    for (int i = 0; i < 4; ++i) base[i + 1] = 0x55;
    check(NtAlpcQueryInformation(h, 3, self, 0, reinterpret_cast<ULONG*>(base + 1)) == 0 &&
          !base[1] && !base[2] && !base[3] && !base[4], "FAIL unaligned ReturnLength");
    check(NtAlpcQueryInformation(h, 3, self, 0, nullptr) == 0, "FAIL optional ReturnLength");
    check(match(h, reinterpret_cast<void*>(1), 0, 0xc0000005), "FAIL invalid SID address");
    check(VirtualFree(base, 0, MEM_RELEASE), "FAIL release probe pages");
}
static void run(HANDLE listener, PSID self, PSID wrong, PSID group, PSID service, bool close_client) {
    client = nullptr;
    HANDLE thread = CreateThread(nullptr, 0, connect_client, nullptr, 0, nullptr);
    check(thread != nullptr, "FAIL client thread");
    alignas(void*) BYTE message[256]{};
    SIZE_T room = sizeof(message);
    LARGE_INTEGER t = timeout();
    check(NtAlpcSendWaitReceivePort(listener, 0, nullptr, nullptr, message, &room, nullptr, &t) == 0, "FAIL receive");
    check((reinterpret_cast<Message*>(message)->type & 0xfff) == 10, "FAIL receive type");
    HANDLE server;
    check(NtAlpcAcceptConnectPort(&server, listener, 0, nullptr, &attrs, nullptr, (Message*)message, nullptr, TRUE) == 0,
          "FAIL accept");
    DWORD code;
    check(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0 && GetExitCodeThread(thread, &code) && code == 0, "FAIL connect");
    check(CloseHandle(thread), "FAIL close client thread");
    HANDLE targets[] = {listener, client, server};
    for (HANDLE h : targets) {
        const DWORD masks[] = {0, 1, READ_CONTROL};
        for (DWORD rights : masks) {
            HANDLE copy;
            check(DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, rights, FALSE, 0),
                  "FAIL restricted duplicate");
            ULONG returned = 0x77777777;
            const DWORD status = NtAlpcQueryInformation(copy, 3, self, GetLengthSid(self), &returned);
            check(rights == READ_CONTROL ? status == 0 && returned == 0 :
                  status == 0xc0000022 && returned == 0x77777777, "FAIL READ_CONTROL required");
            check(CloseHandle(copy), "FAIL close restricted duplicate");
        }
        check(match(h, self, GetLengthSid(self), 0), "FAIL primary user");
        check(match(h, self, 0, 0), "FAIL self-describing SID");
        check(match(h, wrong, GetLengthSid(wrong), 0xc00002a0), "FAIL different primary user");
        check(match(h, group, GetLengthSid(group), 0xc00002a0), "FAIL group is not a primary user");
        check(match(h, service, GetLengthSid(service), 0xc00002a0), "FAIL service is not an alias");
        alignas(ULONG) BYTE bad[] = {2,1,0,0,0,0,0,5,18,0,0,0};
        check(match(h, bad, sizeof(bad), 0xc0000078), "FAIL SID revision");
    }
    pointer_bounds(client, self);
    check(NtAlpcDisconnectPort(client, 0) == 0, "FAIL disconnect");
    check(match(client, self, GetLengthSid(self), 0) && match(server, self, GetLengthSid(self), 0),
          "FAIL both handles still open");
    HANDLE gone = close_client ? client : server, left = close_client ? server : client;
    check(CloseHandle(gone), "FAIL close peer handle");
    check(match(left, self, GetLengthSid(self), 0xc0000037), "FAIL last peer handle closed");
    check(match(listener, self, GetLengthSid(self), 0), "FAIL listener survives");
    check(CloseHandle(left), "FAIL close remaining endpoint");
}
static WCHAR* hex8(WCHAR* out, DWORD n) {
    const WCHAR digits[] = L"0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) *out++ = digits[(n >> shift) & 0xf];
    return out;
}
int main() {
    HANDLE token;
    alignas(void*) BYTE user[256]; DWORD got;
    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
          GetTokenInformation(token, TokenUser, user, sizeof(user), &got), "FAIL primary token");
    PSID self = ((TOKEN_USER*)user)->User.Sid;
    check(CloseHandle(token), "FAIL close primary token");
    alignas(ULONG) BYTE system[SECURITY_MAX_SID_SIZE], network[SECURITY_MAX_SID_SIZE], everyone[SECURITY_MAX_SID_SIZE], local[SECURITY_MAX_SID_SIZE];
    DWORD a=sizeof(system), b=sizeof(network), c=sizeof(everyone), d=sizeof(local);
    check(CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &a) && CreateWellKnownSid(WinNetworkServiceSid, nullptr, network, &b) &&
          CreateWellKnownSid(WinWorldSid, nullptr, everyone, &c) && CreateWellKnownSid(WinLocalServiceSid, nullptr, local, &d), "FAIL test SIDs");
    attrs.qos.Length=sizeof(attrs.qos); attrs.qos.ImpersonationLevel=SecurityImpersonation; attrs.max_message=256;
    PSID wrong = EqualSid(self, system) ? network : system;
    PSID service = EqualSid(self, local) ? network : local;
    for (int i = 0; i < 2; ++i) {
        // Each case owns a listener: closing a client can leave an asynchronous LPC_PORT_CLOSED notification.
        WCHAR path[96] = L"\\RPC Control\\pnt-peer-sid-";
        WCHAR* end = path + lstrlenW(path);
        end = hex8(end, GetCurrentProcessId());
        *end++ = L'-';
        end = hex8(end, GetTickCount());
        *end++ = L'-';
        *end++ = static_cast<WCHAR>(L'0' + i);
        *end = 0;
        RtlInitUnicodeString(&name, path);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa,&name,0,nullptr,nullptr);
        HANDLE listener;
        check(NtAlpcCreatePort(&listener, &oa, &attrs) == 0, "FAIL listener");
        run(listener, self, wrong, everyone, service, i == 0);
        check(CloseHandle(listener), "FAIL close listener");
    }
    line("PASS ALPC primary SID, mismatch, disconnect and peer close");
    // This test is also linked without CRT startup; use the normal process exit, not a thread return.
    ExitProcess(0);
}
