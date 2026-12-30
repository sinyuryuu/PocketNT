// One end of an RPC connection goes while threads of the other end still work on what came from it. The other end learns of it by a
// message, and by the number of that message it knows how many more it has to wait for, before it frees what it has of the
// connection. With a number that is too low, a thread uses memory that is gone, and the program crashes; with one that is too
// high, nothing is ever freed.
//   clientgone
#include <windows.h>
#include <rpc.h>
#include <rpcndr.h>
#include <winternl.h>

#include <cstdio>
#include <cstdlib>

static HANDLE g_opened, g_started, g_go, g_freed, g_end;
static LONG g_running, g_left;

static void __RPC_USER freed(void*) {
    g_left = InterlockedCompareExchange(&g_running, 0, 0);
    SetEvent(g_freed);
}

// What midl would make of: void open([out, context_handle] void** p); void work();
static void __RPC_STUB open(RPC_MESSAGE* m) {
    NDR_SCONTEXT context = NDRSContextUnmarshallEx(m->Handle, nullptr, m->DataRepresentation);
    *NDRSContextValue(context) = &g_running;
    m->BufferLength = 20;
    if (I_RpcGetBuffer(m)) return;
    NDRSContextMarshallEx(m->Handle, context, m->Buffer, freed);
    SetEvent(g_opened);
}
static void __RPC_STUB work(RPC_MESSAGE* m) {
    InterlockedIncrement(&g_running);
    ReleaseSemaphore(g_started, 1, nullptr);
    WaitForSingleObject(g_go, 20000);
    InterlockedDecrement(&g_running);
    m->BufferLength = 0;
    I_RpcGetBuffer(m);
}
static RPC_DISPATCH_FUNCTION g_calls[] = {open, work, nullptr};
static RPC_DISPATCH_TABLE g_table = {2, g_calls, 0};
#define WHAT {{0x3f0c7a51, 0x1d7e, 0x4c55, {0x8a, 0x21, 1, 2, 3, 4, 5, 6}}, {1, 0}}, {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 8, 0, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}}
static RPC_SERVER_INTERFACE g_server = {sizeof g_server, WHAT, &g_table, 0, nullptr, nullptr, nullptr, 0};
static RPC_CLIENT_INTERFACE g_client = {sizeof g_client, WHAT, nullptr, 0, nullptr, 0, nullptr, 0};

static RPC_STATUS call(RPC_BINDING_HANDLE server, unsigned which) {
    RPC_MESSAGE m{};
    m.Handle = server;
    m.DataRepresentation = 0x10;
    m.ProcNum = which;
    m.RpcInterfaceInformation = &g_client;
    RPC_STATUS s = I_RpcGetBuffer(&m);
    if (!s) s = I_RpcSendReceive(&m);
    if (!s) I_RpcFreeBuffer(&m);
    return s;
}
static DWORD WINAPI call_work(void* server) { return call(server, 1); }

static void clients_end(const char* name) {
    char me[MAX_PATH], line[MAX_PATH + 80];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
    HANDLE over = CreateEventW(&inherited, FALSE, FALSE, nullptr);
    for (int calls = 0; calls < 5; calls++) {
        wsprintfA(line, "\"%s\" ncalrpc:[%s] %d %d", me, name, calls, HandleToLong(over));
        STARTUPINFOA si{sizeof si};
        PROCESS_INFORMATION p{};
        if (!CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &p)) printf("error %lu\n", GetLastError());
        bool ready = WaitForSingleObject(g_opened, 10000) == WAIT_OBJECT_0;
        for (int i = 0; i < calls; i++) ready &= WaitForSingleObject(g_started, 10000) == WAIT_OBJECT_0;
        SetEvent(over);
        WaitForSingleObject(p.hProcess, 10000);
        DWORD gone = WAIT_TIMEOUT;
        for (int i = 0; i < calls; i++) {  // one after the other ends
            if (gone) gone = WaitForSingleObject(g_freed, 200);
            ReleaseSemaphore(g_go, 1, nullptr);
        }
        if (gone) gone = WaitForSingleObject(g_freed, 3000);
        printf("a client ended during %d calls%s: ", calls, ready ? "" : " (not ready)");
        if (gone) printf("never freed\n");
        else printf("freed with %ld of them still running\n", g_left);
        while (InterlockedCompareExchange(&g_running, 0, 0)) Sleep(1);
        CloseHandle(p.hThread);
        CloseHandle(p.hProcess);
    }
}

// The numbers themselves, on a port without rpcrt4.
struct Message {
    USHORT data, total, type, offset;
    HANDLE pid, tid;
    ULONG id;
    ULONG_PTR view;
};
struct Attributes {
    ULONG allocated = 0x20000000, valid = 0;  // the context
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
NTSTATUS NTAPI NtAlpcQueryInformation(HANDLE, ULONG, void*, ULONG, ULONG*);
}
static HANDLE g_port, g_client_port;
static UNICODE_STRING g_name;
static Message fresh() { return {0, sizeof(Message)}; }
static NTSTATUS get(HANDLE port, Message& m, Attributes& a) {
    SIZE_T size = sizeof m;
    LARGE_INTEGER limit;
    limit.QuadPart = -50000000;
    return NtAlpcSendWaitReceivePort(port, 0, nullptr, nullptr, &m, &size, &a, &limit);
}
static void numbers(HANDLE port, int how_many) {
    for (int i = 0; i < how_many; i++) {
        Message m{};
        Attributes a;
        if (NTSTATUS s = get(port, m, a)) printf(" error %08lx", s);
        else printf(" %s%lu", (m.type & 0xFF) == 5 ? "closed " : "", a.sequence);
    }
}
static DWORD WINAPI connect(void*) {  // and one request whose answer it waits for
    PortAttributes pa;
    Message m = fresh(), answer = fresh();
    SIZE_T size = sizeof m;
    NTSTATUS s = NtAlpcConnectPort(&g_client_port, &g_name, nullptr, &pa, 0x20000, nullptr, &m, &size, nullptr, nullptr, nullptr);
    m = fresh();
    size = sizeof answer;
    if (!s) s = NtAlpcSendWaitReceivePort(g_client_port, 0x20000, &m, nullptr, &answer, &size, nullptr, nullptr);
    return s;
}
static void numbers_of_a_port(bool client_ends) {
    HANDLE thread = CreateThread(nullptr, 0, connect, nullptr, 0, nullptr), server = nullptr;
    PortAttributes pa;
    Message m{};
    Attributes a;
    NTSTATUS s = get(g_port, m, a);
    if (!s) s = NtAlpcAcceptConnectPort(&server, g_port, 0, nullptr, &pa, &g_running, &m, nullptr, TRUE);
    if (!s) s = get(g_port, m, a);
    if (!s) s = NtAlpcSendWaitReceivePort(server, 0x10000, &m, nullptr, nullptr, nullptr, nullptr, nullptr);
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    printf("%s: %08lx, a request %lu,", client_ends ? "to a server" : "to a client", s, a.sequence);
    HANDLE from = client_ends ? g_client_port : server, to = client_ends ? g_port : g_client_port;
    for (int i = 0; i < 3; i++) {
        m = fresh();
        NtAlpcSendWaitReceivePort(from, 0x10000, &m, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    CloseHandle(from);
    printf(" then");
    numbers(to, 4);
    if (!client_ends) {
        struct {
            ULONG flags, sequence;
            void* context;
        } basic{};
        NtAlpcQueryInformation(to, 0, &basic, sizeof basic, nullptr);
        printf(", the port counts %lu", basic.sequence);
    }
    printf("\n");
    CloseHandle(client_ends ? server : g_client_port);
}

int main(int argc, char** argv) {
    if (argc > 3) {  // the client: opens, has so many calls run, and ends in the middle of them
        RPC_BINDING_HANDLE server;
        RPC_STATUS s = RpcBindingFromStringBindingA(reinterpret_cast<RPC_CSTR>(argv[1]), &server);
        if (!s) s = call(server, 0);
        if (s) return printf("client: error %ld\n", s), 1;
        for (int i = atoi(argv[2]); i; i--) CreateThread(nullptr, 0, call_work, server, 0, nullptr);
        WaitForSingleObject(LongToHandle(atoi(argv[3])), 20000);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    char name[40];
    wsprintfA(name, "clientgone-%lu", GetCurrentProcessId());
    g_opened = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_freed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_started = CreateSemaphoreW(nullptr, 0, 100, nullptr);
    g_go = CreateSemaphoreW(nullptr, 0, 100, nullptr);
    RPC_STATUS s = RpcServerUseProtseqEpA(reinterpret_cast<RPC_CSTR>(const_cast<char*>("ncalrpc")), 10, reinterpret_cast<RPC_CSTR>(name), nullptr);
    if (!s) s = RpcServerRegisterIf(&g_server, nullptr, nullptr);
    if (!s) s = RpcServerListen(1, 100, TRUE);
    if (s) return printf("server: error %ld\n", s), 1;
    clients_end(name);

    RtlInitUnicodeString(&g_name, L"\\RPC Control\\clientgone-numbers");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &g_name, 0, nullptr, nullptr);
    PortAttributes pa;
    if (NTSTATUS error = NtAlpcCreatePort(&g_port, &oa, &pa)) return printf("port: error %08lx\n", error), 1;
    numbers_of_a_port(true);
    numbers_of_a_port(false);
    return 0;
}
