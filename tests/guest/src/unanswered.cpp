// One side of a remote procedure call ends in the middle of it. The other one's call fails, also when the server has called back
// in it, when nobody waits for the answer in the call itself, and when it is the server's callback to a client.
#include <windows.h>
#include <rpc.h>
#include <rpcasync.h>
#include <rpcndr.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

extern "C" RPC_STATUS WINAPI I_RpcAsyncSetHandle(RPC_MESSAGE*, RPC_ASYNC_STATE*);

static HANDLE g_busy;     // the server has done its callbacks, or is in the last one
static HANDLE g_gone;     // the server has ended
static HANDLE g_failed;   // a callback of this server has
static long g_callbacks;  // that the server is to make
static enum { Answers, Stays, Ends } g_in_callback;

static void answer(RPC_MESSAGE* m) {
    m->BufferLength = 0;
    I_RpcGetBuffer(m);
}

static RPC_STATUS call(RPC_BINDING_HANDLE to, void* interface_) {
    RPC_MESSAGE m{};
    m.Handle = to;
    m.DataRepresentation = 0x10;
    m.RpcInterfaceInformation = interface_;
    RPC_STATUS s = I_RpcGetBuffer(&m);
    if (!s) s = I_RpcSendReceive(&m);
    if (!s) I_RpcFreeBuffer(&m);
    return s;
}

// What midl would make of an interface with void work(); and [callback] void back();
static void __RPC_STUB work(RPC_MESSAGE* m);
static void __RPC_STUB back(RPC_MESSAGE* m) {
    if (g_in_callback == Ends) TerminateProcess(GetCurrentProcess(), 0);
    if (g_in_callback == Stays) SetEvent(g_busy), WaitForSingleObject(g_gone, 10000);
    answer(m);
}
static RPC_DISPATCH_FUNCTION g_calls[] = {work, nullptr}, g_backs[] = {back, nullptr};
static RPC_DISPATCH_TABLE g_table = {1, g_calls, 0}, g_back_table = {1, g_backs, 0};
#define WHAT {{0x3f0c7a52, 0x1d7e, 0x4c55, {0x8a, 0x21, 1, 2, 3, 4, 5, 6}}, {1, 0}}, {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 8, 0, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}}
static RPC_SERVER_INTERFACE g_server = {sizeof g_server, WHAT, &g_table, 0, nullptr, nullptr, nullptr, 0};
static RPC_CLIENT_INTERFACE g_client = {sizeof g_client, WHAT, &g_back_table, 0, nullptr, 0, nullptr, 0};

static void __RPC_STUB work(RPC_MESSAGE* m) {
    for (long i = 0; i < g_callbacks; ++i)
        if (call(I_RpcGetCurrentCallHandle(), &g_server)) SetEvent(g_failed);
    if (g_busy) SetEvent(g_busy), Sleep(20000);
    answer(m);
}

static RPC_STATUS serve(const char* name) {
    RPC_STATUS s = RpcServerUseProtseqEpA(reinterpret_cast<RPC_CSTR>(const_cast<char*>("ncalrpc")), 10, reinterpret_cast<RPC_CSTR>(const_cast<char*>(name)), nullptr);
    if (!s) s = RpcServerRegisterIf(&g_server, nullptr, nullptr);
    if (!s) s = RpcServerListen(1, 100, TRUE);
    if (s) printf("server: error %ld\n", s);
    return s;
}

static RPC_BINDING_HANDLE bind(const char* name) {
    char address[80];
    wsprintfA(address, "ncalrpc:[%s]", name);
    RPC_BINDING_HANDLE binding = nullptr;
    RpcBindingFromStringBindingA(reinterpret_cast<RPC_CSTR>(address), &binding);
    return binding;
}

// The program itself with other words; all it inherits is g_busy.
static HANDLE start(const char* how, const char* name, long callbacks) {
    char me[MAX_PATH], line[MAX_PATH + 80];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    wsprintfA(line, "\"%s\" %s %s %d %d", me, how, name, callbacks, HandleToLong(g_busy));
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION p{};
    CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &p);
    CloseHandle(p.hThread);
    return p.hProcess;
}

static DWORD WINAPI waiting_client(void* binding) { return call(binding, &g_client); }

static DWORD WINAPI async_client(void* binding) {
    static RPC_MESSAGE m;
    static RPC_ASYNC_STATE state;
    RpcAsyncInitializeHandle(&state, sizeof state);
    state.NotificationType = RpcNotificationTypeEvent;
    state.u.hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m.Handle = binding;
    m.DataRepresentation = 0x10;
    m.RpcInterfaceInformation = &g_client;
    m.ProcNum = RPC_FLAGS_VALID_BIT;  // a 32-bit program's flags count only with it
    m.RpcFlags = RPC_BUFFER_ASYNC;
    RPC_STATUS s = I_RpcGetBuffer(&m);
    if (!s) s = I_RpcAsyncSetHandle(&m, &state);
    if (!s) s = I_RpcSend(&m);
    if (s) return printf("not sent: error %ld\n", s), s;
    WaitForSingleObject(state.u.hEvent, INFINITE);
    return RpcAsyncGetCallStatus(&state);
}

static void server_ends(const char* when, LPTHREAD_START_ROUTINE client, long callbacks, bool stays) {
    static int round;
    char name[40];
    wsprintfA(name, "unanswered-%lu-%d", GetCurrentProcessId(), round++);
    HANDLE ready = CreateEventA(nullptr, FALSE, FALSE, name);
    HANDLE server = start("server", name, callbacks);
    WaitForSingleObject(ready, 10000);
    g_in_callback = stays ? Stays : Answers;
    HANDLE thread = CreateThread(nullptr, 0, client, bind(name), 0, nullptr);
    const bool busy = WaitForSingleObject(g_busy, 10000) == WAIT_OBJECT_0;
    TerminateProcess(server, 0);
    WaitForSingleObject(server, 10000);
    if (stays) Sleep(200), SetEvent(g_gone);
    DWORD s = 0;
    const bool back = WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0;
    GetExitCodeThread(thread, &s);
    printf("a server ends %s: %s\n", when, !busy ? "it was not called" : !back ? "the call never comes back" : s ? "the call fails" : "the call says that all is well");
    if (back) fprintf(stderr, "error %lu\n", s);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 4) {
        g_callbacks = atoi(argv[3]);
        g_busy = LongToHandle(atoi(argv[4]));
        if (*argv[1] == 'c') return g_in_callback = Ends, call(bind(argv[2]), &g_client);
        serve(argv[2]);
        SetEvent(OpenEventA(EVENT_MODIFY_STATE, FALSE, argv[2]));
        Sleep(30000);
        return 0;
    }
    SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
    g_busy = CreateEventW(&inherited, FALSE, FALSE, nullptr);
    g_gone = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    server_ends("in a call", waiting_client, 0, false);
    server_ends("after one callback", waiting_client, 1, false);
    server_ends("after three callbacks", waiting_client, 3, false);
    server_ends("in a callback", waiting_client, 1, true);
    server_ends("in an asynchronous call", async_client, 0, false);

    char name[40];
    wsprintfA(name, "unanswered-%lu", GetCurrentProcessId());
    g_busy = nullptr;
    g_callbacks = 1;
    g_failed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!serve(name)) start("client", name, 0);
    printf("a client ends in a callback: %s\n", WaitForSingleObject(g_failed, 5000) ? "the callback never comes back" : "the callback fails");
    TerminateProcess(GetCurrentProcess(), 0);  // calls that hang would keep it
}
