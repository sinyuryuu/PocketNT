// An APC reaches its thread in every wait that takes them, and not in the others: queued by another thread, from a timer that was set by
// the thread, and from a socket. Other threads that wait for something else do not notice.
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>

static HANDLE g_never, g_port;
static volatile LONG g_ran, g_idle_ended;
static void WINAPI apc(ULONG_PTR) { ++g_ran; }

static DWORD sleeps() { return SleepEx(3000, TRUE); }
static DWORD one() { return WaitForSingleObjectEx(g_never, 3000, TRUE); }
static DWORD two() {
    HANDLE h[2] = {g_never, g_port};
    h[1] = g_never;
    HANDLE other = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    h[1] = other;
    DWORD r = WaitForMultipleObjectsEx(2, h, FALSE, 3000, TRUE);
    CloseHandle(other);
    return r;
}
static DWORD all() {
    HANDLE other = CreateEventW(nullptr, TRUE, FALSE, nullptr), h[2] = {g_never, other};
    DWORD r = WaitForMultipleObjectsEx(2, h, TRUE, 3000, TRUE);
    CloseHandle(other);
    return r;
}
static DWORD messages() { return MsgWaitForMultipleObjectsEx(0, nullptr, 3000, QS_ALLINPUT, MWMO_ALERTABLE); }
static DWORD messages_one() { return MsgWaitForMultipleObjectsEx(1, &g_never, 3000, QS_ALLINPUT, MWMO_ALERTABLE); }
static DWORD signals() {
    HANDLE other = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD r = SignalObjectAndWait(other, g_never, 3000, TRUE);
    CloseHandle(other);
    return r;
}
static DWORD packets() {
    OVERLAPPED_ENTRY e[2];
    ULONG n = 0;
    return GetQueuedCompletionStatusEx(g_port, e, 2, &n, 3000, TRUE) ? 1000 : GetLastError();
}
static DWORD deaf() { return WaitForSingleObject(g_never, 400); }
static DWORD deaf_messages() { return MsgWaitForMultipleObjects(1, &g_never, FALSE, 400, QS_ALLINPUT); }

static const struct Case {
    const char *name;
    DWORD (*wait)();
} kCases[] = {{"SleepEx", sleeps}, {"WaitForSingleObjectEx", one}, {"WaitForMultipleObjectsEx, any", two},
              {"WaitForMultipleObjectsEx, all", all}, {"MsgWaitForMultipleObjectsEx, none", messages},
              {"MsgWaitForMultipleObjectsEx, one", messages_one}, {"SignalObjectAndWait", signals}, {"GetQueuedCompletionStatusEx", packets},
              {"WaitForSingleObject, not alertable", deaf}, {"MsgWaitForMultipleObjects, not alertable", deaf_messages}};

struct Run {
    const Case *c;
    DWORD result;
    LONG inside;
    bool quick;
    HANDLE ready;
};
static DWORD WINAPI waits(void *p) {
    Run &r = *static_cast<Run *>(p);
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
    SetEvent(r.ready);
    const ULONGLONG t = GetTickCount64();
    r.result = r.c->wait();
    r.quick = GetTickCount64() - t < 1500;
    r.inside = g_ran;
    SleepEx(0, TRUE);
    return 0;
}
static DWORD WINAPI idle(void *) {
    if (WaitForSingleObject(g_never, INFINITE) == WAIT_OBJECT_0) InterlockedIncrement(&g_idle_ended);
    return 0;
}

static void WINAPI timer_apc(void *, DWORD, DWORD) { ++g_ran; }
static void CALLBACK came(DWORD error, DWORD n, LPWSAOVERLAPPED, DWORD) { g_ran += error ? 100 : n; }

int main() {
    g_never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);
    HANDLE others[8];
    for (HANDLE &h : others) h = CreateThread(nullptr, 0, idle, nullptr, 0, nullptr);
    for (const Case &c : kCases) {
        g_ran = 0;
        Run r{&c, 0, 0, false, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        HANDLE t = CreateThread(nullptr, 0, waits, &r, 0, nullptr);
        WaitForSingleObject(r.ready, INFINITE);
        Sleep(100);
        QueueUserAPC(apc, t, 0);
        WaitForSingleObject(t, INFINITE);
        printf("%s: %lu, %ld in the wait, %ld in all, %s\n", c.name, r.result, r.inside, g_ran, r.quick ? "at once" : "late");
        CloseHandle(t);
        CloseHandle(r.ready);
    }

    g_ran = 0;
    HANDLE timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    LARGE_INTEGER due;
    due.QuadPart = -500000;
    SetWaitableTimer(timer, &due, 0, timer_apc, nullptr, FALSE);
    DWORD r = WaitForSingleObjectEx(g_never, 3000, TRUE);
    printf("a timer's: %lu, %ld\n", r, g_ran);

    WSADATA w;
    WSAStartup(0x202, &w);
    SOCKET a = WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0, WSA_FLAG_OVERLAPPED), b = WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0, WSA_FLAG_OVERLAPPED);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(a, reinterpret_cast<sockaddr *>(&at), sizeof at);
    int len = sizeof at;
    getsockname(a, reinterpret_cast<sockaddr *>(&at), &len);
    for (int i = 0; i < 2; ++i) {
        g_ran = 0;
        char buf[32];
        WSABUF into{sizeof buf, buf};
        DWORD n = 0, fl = 0;
        WSAOVERLAPPED o{};
        int s = WSARecv(a, &into, 1, &n, &fl, &o, came);
        DWORD e = s ? WSAGetLastError() : 0;
        sendto(b, "seven..", 7, 0, reinterpret_cast<sockaddr *>(&at), sizeof at);
        r = i ? MsgWaitForMultipleObjectsEx(1, &g_never, 3000, QS_ALLINPUT, MWMO_ALERTABLE) : WaitForSingleObjectEx(g_never, 3000, TRUE);
        printf("a socket's: %s, %lu, %ld bytes\n", e == WSA_IO_PENDING ? "pending" : "at once", r, g_ran);
    }
    printf("%ld of the other threads ended\n", g_idle_ended);
    SetEvent(g_never);
    WaitForMultipleObjects(8, others, TRUE, 5000);
    printf("and %ld when their event came\n", g_idle_ended);
    return 0;
}
