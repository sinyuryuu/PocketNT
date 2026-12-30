// The phone gets another network, or a VPN comes: programs that wait for that hear of it, by the older functions and by those since Windows Vista.
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <cstdio>

static volatile LONG came[3], went[3];

static void count(int what, MIB_NOTIFICATION_TYPE t) {
    if (t == MibAddInstance) InterlockedIncrement(&came[what]);
    if (t == MibDeleteInstance) InterlockedIncrement(&went[what]);
}
static void WINAPI interfaces(void*, MIB_IPINTERFACE_ROW*, MIB_NOTIFICATION_TYPE t) { count(0, t); }
static void WINAPI addresses(void*, MIB_UNICASTIPADDRESS_ROW*, MIB_NOTIFICATION_TYPE t) { count(1, t); }
static void WINAPI routes(void*, MIB_IPFORWARD_ROW2*, MIB_NOTIFICATION_TYPE t) { count(2, t); }

// What the app says when Android tells it of a change. The number is of the network.
static void say(const char* line) {
    HANDLE f = CreateFileW(L"C:\\t\\net.in", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(f, line, static_cast<DWORD>(strlen(line)), &n, nullptr);
    CloseHandle(f);
}

int main() {
    HANDLE a, b, c, h;
    OVERLAPPED address{}, route{};
    address.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr), route.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD r = NotifyIpInterfaceChange(AF_UNSPEC, interfaces, nullptr, FALSE, &a);
    printf("interfaces %lu", r);
    r = NotifyUnicastIpAddressChange(AF_UNSPEC, addresses, nullptr, FALSE, &b);
    printf(", addresses %lu", r);
    r = NotifyRouteChange2(AF_UNSPEC, routes, nullptr, FALSE, &c);
    printf(", routes %lu", r);
    r = NotifyAddrChange(&h, &address);
    printf(", the older ones %lu", r);
    r = NotifyRouteChange(&h, &route);
    printf(" %lu\n", r);

    say("N 1\nN 1\n");
    printf("nothing is new: %lu\n", WaitForSingleObject(address.hEvent, 700));
    say("N 2\n");
    HANDLE both[] = {address.hEvent, route.hEvent};
    printf("another network: %lu\n", WaitForMultipleObjects(2, both, TRUE, 10000));
    for (int i = 0; i < 50 && !(came[0] && went[0] && came[1] && went[1] && came[2] && went[2]); ++i) Sleep(100);
    const char* names[] = {"interfaces", "addresses", "routes"};
    for (int i = 0; i < 3; ++i) printf("%s: came %d, went %d\n", names[i], came[i] > 0, went[i] > 0);
    CancelMibChangeNotify2(a), CancelMibChangeNotify2(b), CancelMibChangeNotify2(c);
}
