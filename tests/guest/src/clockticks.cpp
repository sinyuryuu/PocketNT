// When waits with a time limit end. Windows looks for that when its clock ticks, 64 times a second, so that a program that asks for 1 ms
// wakes 64 times a second, not 1000, unless it has asked for a finer clock. The lines are what Windows 11 does; "often" is more than 200.
#define UNICODE
#include <windows.h>
#include <winsock2.h>
#include <mmsystem.h>
#include <algorithm>
#include <cstdio>
#include <initializer_list>

extern "C" LONG NTAPI NtSetTimerResolution(ULONG, BOOLEAN, ULONG*);
extern "C" LONG NTAPI NtQueryTimerResolution(ULONG*, ULONG*, ULONG*);

static HANDLE g_event, g_port, g_plain, g_fine;
static SOCKET g_socket;
static CRITICAL_SECTION g_lock;
static CONDITION_VARIABLE g_cond;
static volatile LONG g_calls;

static double now() {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / double(f.QuadPart);
}

static void timer(HANDLE t, DWORD ms) {
    LARGE_INTEGER due;
    due.QuadPart = -10000ll * ms;
    SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE);
    WaitForSingleObject(t, INFINITE);
}

static const char* often(double n) {
    static char s[32];
    if (n > 200) return "often";
    // One a tick, one each two ticks, or as asked for. A busy machine is a little late.
    const struct { int from, to, is; } kinds[] = {{80, 110, 100}, {56, 72, 64}, {41, 56, 50}, {26, 36, 32}};
    for (const auto& k : kinds)
        if (n >= k.from && n < k.to) return snprintf(s, sizeof s, "%d", k.is), s;
    snprintf(s, sizeof s, "(%.0f)", n);
    return s;
}

// How often a wait ends: from the one in the middle of seven, as a busy machine makes some of them longer.
template <class F>
static void rate(const char* name, F f) {
    printf("  %s:", name);
    for (DWORD ms : {1, 10, 20}) {
        double took[7];
        f(ms);  // from a tick on
        for (double& t : took) {
            const double from = now();
            f(ms);
            t = now() - from;
        }
        std::sort(took, took + 7);
        printf(" %s", often(1 / took[3]));
    }
    printf("\n");
}

// For what comes by itself: the most of three counts, as a busy machine misses some and never adds any.
template <class F>
static const char* most(F count) {
    double n = 0;
    for (int i = 0; i < 3; ++i) {
        const double from = now();
        const int c = count();
        n = std::max(n, c / (now() - from));
    }
    return often(n);
}

static void CALLBACK called(PTP_CALLBACK_INSTANCE, void*, PTP_TIMER) { InterlockedIncrement(&g_calls); }
static void CALLBACK multimedia(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR) { InterlockedIncrement(&g_calls); }

static void periods(const char* name, HANDLE t) {
    printf("  %s:", name);
    for (DWORD ms : {1, 10, 20}) {
        LARGE_INTEGER due;
        due.QuadPart = -10000;
        SetWaitableTimer(t, &due, ms, nullptr, nullptr, FALSE);
        printf(" %s", most([&] {
            int n = 0;
            const double from = now();
            do WaitForSingleObject(t, 1000), ++n;
            while (now() - from < 0.25);
            return n;
        }));
        CancelWaitableTimer(t);
    }
    printf("\n");
}

static int calls() {
    g_calls = 0;
    Sleep(250);
    return g_calls;
}

static void pool() {
    printf("  a timer of the pool:");
    for (DWORD ms : {1, 10, 20}) {
        PTP_TIMER t = CreateThreadpoolTimer(called, nullptr, nullptr);
        FILETIME due{static_cast<DWORD>(-10000), 0xFFFFFFFF};
        SetThreadpoolTimer(t, &due, ms, 0);
        printf(" %s", most(calls));
        SetThreadpoolTimer(t, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(t, TRUE);
        CloseThreadpoolTimer(t);
    }
    printf("\n");
}

// A timer that is due already rings at once, one that is due later at a tick, however little later: that is 8 ms on average.
static void due() {
    const struct { const char* name; LONGLONG due; } each[] = {{"0", 0}, {"long ago", 1}, {"in 0.1 us", -1}, {"in 0.1 ms", -1000}};
    for (const auto& e : each) {
        LARGE_INTEGER at;
        at.QuadPart = e.due;
        double sum = 0;
        int rang = 0;
        for (int i = 0; i < 32; ++i) {
            const double until = now() + i * 7 % 16 / 1000.;  // from all places between two ticks
            while (now() < until) {}
            const double from = now();
            SetWaitableTimer(g_plain, &at, 0, nullptr, nullptr, FALSE);
            if (WaitForSingleObject(g_plain, 0) == WAIT_OBJECT_0) ++rang;
            else WaitForSingleObject(g_plain, 1000);
            sum += now() - from;
        }
        printf("a timer that is due %s: %s, %s\n", e.name, rang > 24 ? "it has rung" : "not yet", sum / 32 < 0.003 ? "at once" : "at a tick");
    }
}

static void all(const char* name) {
    printf("%s\n", name);
    rate("Sleep", [](DWORD ms) { Sleep(ms); });
    rate("an event", [](DWORD ms) { WaitForSingleObject(g_event, ms); });
    rate("messages", [](DWORD ms) { MsgWaitForMultipleObjects(0, nullptr, FALSE, ms, QS_ALLINPUT); });
    rate("messages and an event", [](DWORD ms) { MsgWaitForMultipleObjects(1, &g_event, FALSE, ms, QS_ALLINPUT); });
    rate("a port", [](DWORD ms) {
        DWORD n;
        ULONG_PTR k;
        OVERLAPPED* o;
        GetQueuedCompletionStatus(g_port, &n, &k, &o, ms);
    });
    rate("a condition", [](DWORD ms) { SleepConditionVariableCS(&g_cond, &g_lock, ms); });
    rate("select", [](DWORD ms) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(g_socket, &r);
        timeval t{0, static_cast<long>(ms * 1000)};
        select(0, &r, nullptr, nullptr, &t);
    });
    rate("a timer", [](DWORD ms) { timer(g_plain, ms); });
    rate("an exact timer", [](DWORD ms) { timer(g_fine, ms); });
    periods("a timer with a period", g_plain);
    pool();
}

static void set(ULONG to, BOOLEAN on) {
    ULONG is = 0, least, most, now;
    const LONG s = NtSetTimerResolution(to, on, &is), q = NtQueryTimerResolution(&least, &most, &now);
    printf("%s %lu: %08lx, %08lx %lu %lu\n", on ? "ask for" : "no more", to, s, q, least, most);
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WSADATA d;
    WSAStartup(0x202, &d);
    g_socket = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET, at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(g_socket, reinterpret_cast<sockaddr*>(&at), sizeof at);
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);
    g_plain = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    g_fine = CreateWaitableTimerExW(nullptr, nullptr, 2, TIMER_ALL_ACCESS);
    InitializeCriticalSection(&g_lock);
    EnterCriticalSection(&g_lock);
    if (argc > 1) {
        rate("a program that it starts", [](DWORD ms) { Sleep(ms); });
        return 0;
    }
    all("as it is");
    due();
    timeBeginPeriod(1);
    all("timeBeginPeriod(1)");
    WCHAR me[MAX_PATH + 4];
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    lstrcatW(me, L" x");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessW(nullptr, me, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) WaitForSingleObject(pi.hProcess, 30000);
    timeEndPeriod(1);
    rate("after timeEndPeriod(1)", [](DWORD ms) { Sleep(ms); });
    printf("timeSetEvent:");
    for (UINT ms : {1, 10, 20}) {
        const MMRESULT t = timeSetEvent(ms, 0, multimedia, 0, TIME_PERIODIC);
        printf(" %s", most(calls));
        timeKillEvent(t);
    }
    printf("\n");
    set(0, FALSE);
    set(0, FALSE);
    set(5000, TRUE);
    set(20000, TRUE);
    set(5000, FALSE);
    set(5000, FALSE);
    int early = 0;
    for (int i = 0; i < 30; ++i) {
        const ULONGLONG from = GetTickCount64();
        Sleep(20);
        early += GetTickCount64() - from < 15;
    }
    printf("the tick count has gone on after a sleep: %s\n", early ? "no" : "yes");
}
