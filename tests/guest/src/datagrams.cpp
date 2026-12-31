// Datagrams as programs with a protocol of their own over UDP take them: remote controls, calls and games.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>

static SOCKET bound(sockaddr_in& a) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    a = {AF_INET};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = sizeof a;
    bind(s, (sockaddr*)&a, sizeof a);
    getsockname(s, (sockaddr*)&a, &n);
    return s;
}

// How long 500 datagrams take one after the other, in milliseconds, each from sending it to the event that tells of it.
static double time_of(SOCKET to, SOCKET from, const sockaddr_in& a, HANDLE e) {
    LARGE_INTEGER f, x, y;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&x);
    char c[64] = {};
    for (int i = 0; i < 500; ++i) {
        WSANETWORKEVENTS seen;
        sendto(from, c, sizeof c, 0, (const sockaddr*)&a, sizeof a);
        if (WaitForSingleObject(e, 5000)) return -1;
        WSAEnumNetworkEvents(to, e, &seen);
        recv(to, c, sizeof c, 0);
    }
    QueryPerformanceCounter(&y);
    return 1e3 * (y.QuadPart - x.QuadPart) / f.QuadPart;
}

int main() {
    WSADATA w;
    WSAStartup(0x202, &w);
    sockaddr_in a, b;
    SOCKET to = bound(a), from = bound(b);

    // Some programs ask for the events of a socket anew after every datagram. That does not make it slower with time.
    HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    WSAEventSelect(to, e, FD_READ);
    const double before = time_of(to, from, a, e);
    int refused = 0;
    for (int i = 0; i < 20000; ++i) refused += WSAEventSelect(to, e, FD_READ) != 0;
    const double after = time_of(to, from, a, e);
    const bool quick = before > 0 && after > 0 && after < before * 4 + 50;
    printf("events asked for 20000 times: %d refused, as quick as before: %s\n", refused, quick ? "yes" : "NO");
    if (!quick) printf("  %.0f ms, then %.0f ms\n", before, after);
    WSAEventSelect(to, nullptr, 0);

    // Many small datagrams that come at once wait until the program reads them.
    char c[100] = {};
    int sent = 0, got = 0;
    for (int i = 0; i < 500; ++i) sent += sendto(from, c, sizeof c, 0, (sockaddr*)&a, sizeof a) == sizeof c;
    while (recv(to, c, sizeof c, 0) == sizeof c) ++got;
    printf("at once: sent %d, received %d\n", sent, got);

    // A program gets the room it asks for, or more.
    int room = 0, n = sizeof room;
    for (int want = 8192; want <= 1 << 20; want <<= 7) {
        setsockopt(to, SOL_SOCKET, SO_RCVBUF, (char*)&want, sizeof want);
        getsockopt(to, SOL_SOCKET, SO_RCVBUF, (char*)&room, &n);
        printf("room for %d: %s\n", want, room >= want ? "yes" : "NO");
    }
    closesocket(to), closesocket(from);
}
