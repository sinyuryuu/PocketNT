// What a program's port to the power coordinator says it has got: the answer to the connection, and nothing when the program itself
// disconnects. umpdc.dll waits until it has seen as many messages before it lets go of the port. With one that it did not expect,
// UnregisterSuspendResumeNotification came back only if it was faster than the thread that got it.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <string.h>

struct Subscription {  // DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS
    ULONG(CALLBACK *callback)(void *, ULONG, void *);
    void *context;
};
static constexpr DWORD kCallback = 2;  // DEVICE_NOTIFY_CALLBACK
static ULONG CALLBACK told(void *, ULONG, void *) { return 0; }

static NTSTATUS(NTAPI *query)(HANDLE, ULONG, void *, ULONG, ULONG *);
static NTSTATUS(NTAPI *disconnect)(HANDLE, ULONG);
static NTSTATUS(NTAPI *receive)(HANDLE, ULONG, void *, void *, void *, SIZE_T *, void *, LARGE_INTEGER *);
static NTSTATUS(NTAPI *query_object)(HANDLE, ULONG, void *, ULONG, ULONG *);
template <typename F>
static void find(F &f, const char *name) { f = (F)(void *)GetProcAddress(GetModuleHandleW(L"ntdll"), name); }

static bool is_port(HANDLE h) {
    union { UNICODE_STRING name; char room[1024]; } type = {};
    return query_object(h, 2, &type, sizeof type, nullptr) >= 0 && type.name.Length == 18 && !memcmp(type.name.Buffer, L"ALPC Port", 18);
}

static void count(const char *when, HANDLE port) {
    struct { ULONG flags, messages; void *context; } basic = {};
    NTSTATUS s = query(port, 0, &basic, sizeof basic, nullptr);  // AlpcBasicInformation
    printf("%s: %08lx, messages %lu\n", when, s, basic.messages);
}

int main() {
    find(query, "NtAlpcQueryInformation");
    find(disconnect, "NtAlpcDisconnectPort");
    find(receive, "NtAlpcSendWaitReceivePort");
    find(query_object, "NtQueryObject");
    Subscription s{told, nullptr};
    UnregisterSuspendResumeNotification(RegisterSuspendResumeNotification(&s, kCallback));  // what stays open after the first time
    static bool before[0x400];
    for (ULONG_PTR i = 1; i < 0x400; i++) before[i] = is_port((HANDLE)(i * 4));
    HPOWERNOTIFY notify = RegisterSuspendResumeNotification(&s, kCallback);
    for (ULONG_PTR i = 1; i < 0x400; i++) {
        HANDLE port = (HANDLE)(i * 4);
        if (before[i] || !is_port(port)) continue;
        count("registered", port);
        NTSTATUS d = disconnect(port, 1);
        printf("disconnected: %08lx\n", d);
        alignas(8) char message[0x400] = {};
        SIZE_T room = sizeof message;
        LARGE_INTEGER now = {};
        printf("receives: %08lx\n", receive(port, 0, nullptr, nullptr, message, &room, nullptr, &now));
        Sleep(200);  // time for a thread of the pool, which closes the port at such a message
        count("afterwards", port);
    }
    printf("unregistered: %d\n", UnregisterSuspendResumeNotification(notify));
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
