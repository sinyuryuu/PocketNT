// A message port tells a completion port that a message came. By the time a thread looks, there may be none: the sender took it back.
// Then the thread hears so at once, although it gave no time limit, as the threads of rpcrt4's pool do. If it waits instead, it is
// lost for the pool, which makes a new one for the next message.
//   emptyport
#include <windows.h>
#include <winternl.h>

#include <cstdio>

struct Message {
    USHORT data, total, type, offset;
    HANDLE pid, tid;
    ULONG id;
    ULONG_PTR view;
};
struct Attributes {
    ULONG allocated = 0x20000000, valid = 0x20000000;  // the context
    void *port = nullptr, *message = nullptr;
    ULONG sequence = 0, id = 0, callback = 0;
};
struct PortAttributes {
    ULONG flags = 0;
    SECURITY_QUALITY_OF_SERVICE qos{sizeof(SECURITY_QUALITY_OF_SERVICE), SecurityImpersonation, 0, 0};
    SIZE_T max_message = 0x100, room[5] = {};
    ULONG types = 0;
};
extern "C" {
NTSTATUS NTAPI NtAlpcCreatePort(HANDLE*, OBJECT_ATTRIBUTES*, PortAttributes*);
NTSTATUS NTAPI NtAlpcConnectPort(HANDLE*, UNICODE_STRING*, OBJECT_ATTRIBUTES*, PortAttributes*, ULONG, void*, Message*, SIZE_T*, void*, void*, LARGE_INTEGER*);
NTSTATUS NTAPI NtAlpcAcceptConnectPort(HANDLE*, HANDLE, ULONG, OBJECT_ATTRIBUTES*, PortAttributes*, void*, Message*, void*, BOOLEAN);
NTSTATUS NTAPI NtAlpcSendWaitReceivePort(HANDLE, ULONG, Message*, void*, Message*, SIZE_T*, Attributes*, LARGE_INTEGER*);
NTSTATUS NTAPI NtAlpcCancelMessage(HANDLE, ULONG, void*);
NTSTATUS NTAPI NtAlpcSetInformation(HANDLE, ULONG, void*, ULONG);
}
static UNICODE_STRING g_name;
static HANDLE g_port, g_client, g_arrivals;

static Message fresh() { return {0, sizeof(Message)}; }
static NTSTATUS receive(Message& m) {  // without a time limit
    SIZE_T size = sizeof m;
    return NtAlpcSendWaitReceivePort(g_port, 0, nullptr, nullptr, &m, &size, nullptr, nullptr);
}
static NTSTATUS send(Attributes& a) {
    Message m = fresh();
    return NtAlpcSendWaitReceivePort(g_client, 0, &m, &a, nullptr, nullptr, nullptr, nullptr);
}
static DWORD WINAPI connect(void*) {
    PortAttributes pa;
    Message m = fresh();
    SIZE_T size = sizeof m;
    return NtAlpcConnectPort(&g_client, &g_name, nullptr, &pa, 0x20000, nullptr, &m, &size, nullptr, nullptr, nullptr);
}
static bool told(DWORD ms) {
    DWORD bytes;
    ULONG_PTR key;
    OVERLAPPED* o;
    return GetQueuedCompletionStatus(g_arrivals, &bytes, &key, &o, ms);
}
static DWORD WINAPI look(void* status) {
    Message m{};
    *static_cast<NTSTATUS*>(status) = receive(m);
    return 0;
}
static void nothing_there(const char* when) {
    static NTSTATUS status;  // the thread may outlive this
    HANDLE thread = CreateThread(nullptr, 0, look, &status, 0, nullptr);
    if (WaitForSingleObject(thread, 3000)) {
        printf("%s: still waits\n", when);
        Attributes a;  // that ends it
        send(a);
        WaitForSingleObject(thread, 3000);
        told(1000);
    } else {
        printf("%s: %08lx\n", when, status);
    }
    CloseHandle(thread);
}

int main() {
    RtlInitUnicodeString(&g_name, L"\\RPC Control\\emptyport");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &g_name, 0, nullptr, nullptr);
    PortAttributes pa;
    NTSTATUS s = NtAlpcCreatePort(&g_port, &oa, &pa);
    g_arrivals = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);
    void* to[2] = {nullptr, g_arrivals};
    if (!s) s = NtAlpcSetInformation(g_port, 2, to, sizeof to);
    printf("a port whose messages are announced: %08lx\n", s);
    HANDLE thread = CreateThread(nullptr, 0, connect, nullptr, 0, nullptr), server = nullptr;
    bool heard = told(5000);
    Message m{};
    s = receive(m);
    if (!s) s = NtAlpcAcceptConnectPort(&server, g_port, 0, nullptr, &pa, nullptr, &m, nullptr, TRUE);
    WaitForSingleObject(thread, 5000);
    printf("a connection: announced %d, %08lx\n", heard, s);
    nothing_there("nothing was sent");

    Attributes a;
    s = send(a);
    heard = told(5000);
    m = {};
    NTSTATUS got = receive(m);
    printf("a request: sent %08lx, announced %d, received %08lx, type %d\n", s, heard, got, m.type & 0xFF);
    nothing_there("it has been taken");

    for (int i = 0; i < 3; i++) {
        a = {};
        s = send(a);
        NTSTATUS back = NtAlpcCancelMessage(g_client, 0, &a.port);
        if (s || back) printf("sent %08lx, taken back %08lx\n", s, back);
    }
    int announced = 0;
    while (told(announced ? 200 : 5000)) announced++;
    printf("three that were taken back: announced %d\n", announced);
    // Windows gives them all the same, marked as taken back, which rpcrt4 has no use for
    m = {};
    for (int i = 0; i < 3; i++)
        if (WaitForSingleObject(g_port, 0) == WAIT_OBJECT_0) receive(m);
    nothing_there("and then");
    return 0;
}
