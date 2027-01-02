// Options of IPv6 that a program asks IPv4 sockets for, as the QUIC library quinn does.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstdio>

static void get(const char* what, SOCKET s, int level, int name) {
    DWORD v = 77;
    int n = sizeof v;
    const int r = getsockopt(s, level, name, reinterpret_cast<char*>(&v), &n);
    if (r) std::printf("  %s: error %d\n", what, WSAGetLastError());
    else std::printf("  %s: %lu, %d bytes\n", what, v, n);
}

static void set(const char* what, SOCKET s, int level, int name, DWORD v) {
    const int r = setsockopt(s, level, name, reinterpret_cast<const char*>(&v), sizeof v);
    std::printf("  %s to %lu: error %d\n", what, v, r ? WSAGetLastError() : 0);
}

int main() {
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
    const struct { const char* name; int family, type; } kinds[] = {
        {"IPv4, datagrams", AF_INET, SOCK_DGRAM}, {"IPv4, a stream", AF_INET, SOCK_STREAM}, {"IPv6, datagrams", AF_INET6, SOCK_DGRAM}, {"IPv6, a stream", AF_INET6, SOCK_STREAM}};
    for (auto& k : kinds) {
        std::puts(k.name);
        SOCKET s = socket(k.family, k.type, 0);
        get("IPv6 only", s, IPPROTO_IPV6, IPV6_V6ONLY);
        set("IPv6 only", s, IPPROTO_IPV6, IPV6_V6ONLY, 0);
        get("IPv6 only", s, IPPROTO_IPV6, IPV6_V6ONLY);
        set("IPv6 only", s, IPPROTO_IPV6, IPV6_V6ONLY, 1);
        get("IPv6 only", s, IPPROTO_IPV6, IPV6_V6ONLY);
        get("hops", s, IPPROTO_IPV6, IPV6_UNICAST_HOPS);
        set("hops", s, IPPROTO_IPV6, IPV6_UNICAST_HOPS, 9);
        get("hops", s, IPPROTO_IPV6, IPV6_UNICAST_HOPS);
        get("IPv4's hops", s, IPPROTO_IP, IP_TTL);
        closesocket(s);
    }
}
