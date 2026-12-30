// Who is connected to whom, and which devices there are: what programs ask before they trust a connection or look for hardware.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <iphlpapi.h>
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u_short port_of(const void* a) { return ntohs(static_cast<const sockaddr_in*>(a)->sin_port); }
static u_long host_of(const void* a) { return ntohl(static_cast<const sockaddr_in*>(a)->sin_addr.s_addr); }

static sockaddr_in name(SOCKET s) {
    sockaddr_in a = {};
    int n = sizeof a;
    getsockname(s, (sockaddr*)&a, &n);
    return a;
}

static void table(const char* what, TCP_TABLE_CLASS which, u_short port) {
    DWORD size = 1 << 20;
    auto* t = static_cast<MIB_TCPTABLE_OWNER_PID*>(calloc(1, size));
    DWORD r = GetExtendedTcpTable(t, &size, FALSE, AF_INET, which, 0);
    int listening = 0, connected = 0, others = 0;
    for (DWORD i = 0; !r && i < t->dwNumEntries; ++i) {
        auto& e = t->table[i];
        if (ntohs((u_short)e.dwLocalPort) != port && ntohs((u_short)e.dwRemotePort) != port) continue;
        if (e.dwOwningPid != GetCurrentProcessId()) ++others;
        else if (e.dwState == MIB_TCP_STATE_LISTEN) ++listening;
        else if (e.dwState == MIB_TCP_STATE_ESTAB) ++connected;
    }
    printf("%s: %lu, listening %d, connected %d, of others %d\n", what, r, listening, connected, others);
    free(t);
}

// Whether the computer is online: programs look for a network card that is connected and that packets went through. They ask for
// its state with the counters and without, and it is the same one.
static void online(const IP_ADAPTER_ADDRESSES* all) {
    const auto entry = (DWORD(WINAPI*)(int, MIB_IF_ROW2*))(void*)GetProcAddress(GetModuleHandleW(L"iphlpapi.dll"), "GetIfEntry2Ex");
    int up = 0, connected = 0, alike = 0, used = 0;
    for (auto* i = all; i; i = i->Next) {
        if (i->IfType == IF_TYPE_SOFTWARE_LOOPBACK || i->OperStatus != IfOperStatusUp) continue;
        MIB_IF_ROW2 whole = {}, state = {};
        whole.InterfaceLuid = state.InterfaceLuid = i->Luid;
        ++up;
        if (entry(0 /*MibIfEntryNormal*/, &whole) || entry(2 /*MibIfEntryNormalWithoutStatistics*/, &state)) continue;
        connected += state.AdminStatus == NET_IF_ADMIN_STATUS_UP && state.MediaConnectState == MediaConnectStateConnected;
        alike += state.AdminStatus == whole.AdminStatus && state.MediaConnectState == whole.MediaConnectState &&
                 state.PhysicalMediumType == whole.PhysicalMediumType &&
                 state.InterfaceAndOperStatusFlags.HardwareInterface == whole.InterfaceAndOperStatusFlags.HardwareInterface &&
                 state.InterfaceAndOperStatusFlags.ConnectorPresent == whole.InterfaceAndOperStatusFlags.ConnectorPresent;
        used += whole.InUcastPkts && whole.InOctets && whole.OutUcastPkts && whole.OutOctets;
    }
    printf("online: any %d, connected %d, alike %d, used %d\n", up > 0, connected == up, alike == up, used > 0);
}

// AcceptEx that wants data ends with them. Who connects and says nothing holds up nobody, as a browser that connects ahead.
// DisconnectEx never succeeds at once, and tells its port one time, with a read still waiting too.
static void disconnect_later() {
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0), c = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, (sockaddr*)&a, sizeof a);
    int n = sizeof a;
    getsockname(l, (sockaddr*)&a, &n);
    listen(l, 1);
    connect(c, (sockaddr*)&a, sizeof a);
    SOCKET s = accept(l, nullptr, nullptr);
    HANDLE port = CreateIoCompletionPort((HANDLE)c, nullptr, 7, 0);
    LPFN_DISCONNECTEX end = nullptr;
    GUID id = WSAID_DISCONNECTEX;
    DWORD got = 0, flags = 0;
    WSAIoctl(c, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, &end, sizeof end, &got, nullptr, nullptr);
    OVERLAPPED read = {}, gone = {};
    char room[8];
    WSABUF b{sizeof room, room};
    WSARecv(c, &b, 1, nullptr, &flags, &read, nullptr);
    BOOL at_once = end(c, &gone, 0, 0);
    int why = WSAGetLastError(), told = 0;
    recv(s, room, sizeof room, 0);  // the end
    closesocket(s);
    int reads = 0;
    for (;;) {
        ULONG_PTR key;
        OVERLAPPED* o = nullptr;
        if (!GetQueuedCompletionStatus(port, &got, &key, &o, 500) && !o) break;
        told += o == &gone, reads += o == &read;
    }
    printf("disconnected: at once %d, %d, told %d, the read %d\n", at_once, at_once ? 0 : why, told, reads);
    closesocket(c), closesocket(l), CloseHandle(port);
}

static void accept_with_data() {
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0), s[2], c[2];
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, (sockaddr*)&a, sizeof a);
    int n = sizeof a;
    getsockname(l, (sockaddr*)&a, &n);
    listen(l, 5);
    char room[2][256 + 2 * 64] = {};
    OVERLAPPED o[2] = {};
    DWORD got[2] = {};
    for (int i = 0; i < 2; i++) {
        s[i] = socket(AF_INET, SOCK_STREAM, 0), c[i] = socket(AF_INET, SOCK_STREAM, 0);
        o[i].hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        AcceptEx(l, s[i], room[i], 256, 64, 64, &got[i], &o[i]);
    }
    connect(c[0], (sockaddr*)&a, sizeof a);
    Sleep(50);
    connect(c[1], (sockaddr*)&a, sizeof a);
    send(c[1], "second", 6, 0);
    const DWORD second = WaitForSingleObject(o[1].hEvent, 1500), first = WaitForSingleObject(o[0].hEvent, 0);
    send(c[0], "one", 3, 0);
    const DWORD then = WaitForSingleObject(o[0].hEvent, 1500);
    for (int i = 0; i < 2; i++) GetOverlappedResult((HANDLE)l, &o[i], &got[i], FALSE);
    printf("with data: second %lu %lu %s, first %lu, then %lu %lu %s\n", second, got[1], room[1], first, then, got[0], room[0]);
    for (int i = 0; i < 2; i++) closesocket(c[i]), closesocket(s[i]), CloseHandle(o[i].hEvent);
    // Told by an event, one connection after the other: each is told of once, and none is missed.
    WSAEVENT e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    WSAEventSelect(l, e, FD_ACCEPT);
    int told = 0, taken = 0, nothing = 0;
    for (int i = 0; i < 20; i++) {
        SOCKET to = socket(AF_INET, SOCK_STREAM, 0);
        connect(to, (sockaddr*)&a, sizeof a);
        for (int again = 0; again < 2; again++) {
            if (WaitForSingleObject(e, again ? 5 : 1000)) continue;
            told++;
            SOCKET of = accept(l, nullptr, nullptr);
            if (of == INVALID_SOCKET) {
                nothing++;
                continue;
            }
            taken++;
            WSAEventSelect(of, nullptr, 0);
            closesocket(of);
        }
        closesocket(to);
    }
    printf("by an event: told %d, taken %d, nothing there %d\n", told, taken, nothing);
    CloseHandle(e);
    closesocket(l);
}

// A closed socket is gone at once, also while a thread still waits for it: here for both of two, of which one never comes.
static void closed_in_a_wait() {
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, (sockaddr*)&a, sizeof a);
    listen(l, 2);
    a = name(l);
    HANDLE both[] = {(HANDLE)l, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE t = CreateThread(nullptr, 0, [](void* p) WINAPI -> DWORD { return WaitForMultipleObjects(2, (HANDLE*)p, TRUE, 1000); }, both, 0, nullptr);
    Sleep(200);
    closesocket(l);
    table("closed in a wait", TCP_TABLE_OWNER_PID_ALL, port_of(&a));
    SOCKET other = socket(AF_INET, SOCK_STREAM, 0), again = socket(AF_INET, SOCK_STREAM, 0);
    const bool connects = !connect(other, (sockaddr*)&a, sizeof a), binds = !bind(again, (sockaddr*)&a, sizeof a);
    printf("then: connects %d, the port is free %d, still in the wait %d\n", connects, binds, WaitForSingleObject(t, 0) == WAIT_TIMEOUT);
    closesocket(other), closesocket(again);
    WaitForSingleObject(t, 5000);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WSADATA w;
    WSAStartup(0x202, &w);
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0), s = socket(AF_INET, SOCK_STREAM, 0), c = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, (sockaddr*)&a, sizeof a);
    listen(l, 2);
    a = name(l);

    // AcceptEx puts both addresses behind the data, and GetAcceptExSockaddrs finds them there.
    char room[2 * 64];
    DWORD got = 0;
    OVERLAPPED o = {};
    o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BOOL at_once = AcceptEx(l, s, room, 0, 64, 64, &got, &o);
    printf("AcceptEx waits: %d\n", !at_once && WSAGetLastError() == ERROR_IO_PENDING);
    connect(c, (sockaddr*)&a, sizeof a);
    BOOL ok = GetOverlappedResult((HANDLE)l, &o, &got, TRUE);
    LPFN_GETACCEPTEXSOCKADDRS find = nullptr;
    GUID id = WSAID_GETACCEPTEXSOCKADDRS;
    DWORD n = 0;
    WSAIoctl(l, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, &find, sizeof find, &n, nullptr, nullptr);
    sockaddr *here = nullptr, *there = nullptr;
    int hn = 0, tn = 0;
    find(room, 0, 64, 64, &here, &hn, &there, &tn);
    const sockaddr_in me = name(c);
    printf("accepted: %d, here %d %d, there %d %d\n", ok, hn, host_of(here) == INADDR_LOOPBACK && port_of(here) == port_of(&a), tn,
           host_of(there) == INADDR_LOOPBACK && port_of(there) == port_of(&me));

    table("all of TCP", TCP_TABLE_OWNER_PID_ALL, port_of(&a));
    table("connections", TCP_TABLE_OWNER_PID_CONNECTIONS, port_of(&a));
    table("listeners", TCP_TABLE_OWNER_PID_LISTENER, port_of(&a));
    closesocket(c), closesocket(s), closesocket(l);
    table("after the end", TCP_TABLE_OWNER_PID_ALL, port_of(&a));
    closed_in_a_wait();

    HANDLE h = nullptr;
    ResetEvent(o.hEvent);
    DWORD r = NotifyAddrChange(&h, &o);
    printf("told of new addresses: %lu, by now %lu\n", r, WaitForSingleObject(o.hEvent, 200));
    BOOL ended = CancelIPChangeNotify(&o);
    printf("no longer: %d, %lu\n", ended, WaitForSingleObject(o.hEvent, 2000));

    ULONG size = 1 << 18;
    auto* all = static_cast<IP_ADAPTER_ADDRESSES*>(calloc(1, size));
    r = GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, all, &size);
    bool right = all->Ipv6IfIndex || all->IfIndex;
    for (auto* i = all; i; i = i->Next) right &= !i->Ipv6IfIndex || i->ZoneIndices[ScopeLevelLink] == i->Ipv6IfIndex;
    printf("adapters: %lu, zones %d\n", r, right);

    // A network card has an address of its own, and it is the same one whichever function tells of it.
    MIB_IF_TABLE2* rows = nullptr;
    r = GetIfTable2(&rows);
    int cards = 0, six = 0, same = 0, bare = 0;
    for (auto* i = all; i; i = i->Next) {
        const BYTE none[6] = {};
        if (i->IfType == IF_TYPE_SOFTWARE_LOOPBACK) bare += !i->PhysicalAddressLength;
        if (i->IfType != IF_TYPE_ETHERNET_CSMACD && i->IfType != IF_TYPE_IEEE80211) continue;
        ++cards;
        six += i->PhysicalAddressLength == 6 && memcmp(i->PhysicalAddress, none, 6) && !(i->PhysicalAddress[0] & 1);
        for (ULONG k = 0; !r && k < rows->NumEntries; ++k) {
            const MIB_IF_ROW2& row = rows->Table[k];
            if (row.InterfaceLuid.Value != i->Luid.Value) continue;
            same += row.PhysicalAddressLength == 6 && !memcmp(row.PhysicalAddress, i->PhysicalAddress, 6);
        }
    }
    printf("cards: any %d, with an address %d, the same again %d, loopback without %d\n", cards > 0, six == cards, same == cards, bare);

    ULONG length = 0;
    CONFIGRET e = CM_Get_Device_ID_List_SizeW(&length, nullptr, 0);
    printf("list of devices: %lx, %d\n", e, length > 1);
    GUID hid = {0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
    HDEVINFO d = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    SP_DEVINFO_DATA first = {};
    first.cbSize = sizeof first;
    SetLastError(0);
    BOOL any = d != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(d, 0, &first);
    printf("devices for input: %d, first: %d, %lu\n", d != INVALID_HANDLE_VALUE, any, GetLastError());
    ULONG classes = 0;
    while (classes < 10000 && !(e = CM_Enumerate_Classes(classes, &id, 0))) classes++;
    printf("classes of devices end with %lx\n", e);
    online(all);
    accept_with_data();
    disconnect_later();
    return 0;
}
