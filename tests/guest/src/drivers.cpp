// The driver store: a package that nobody signed is refused for that, and not because the store is not there. And the database that
// Windows keeps it in, asked for as setupapi asks. The service that adds a package starts when somebody looks for it.
#include <windows.h>
#include <setupapi.h>
#include <winternl.h>

#include <cstdio>
#include <cstring>

constexpr ULONG kInf = 0x10003;  // what is known about an .inf file, one of the kinds of things in the database

struct Key { GUID format; ULONG id; };

// {bytes, flags, kind, name, its bytes, ...}
struct Open { ULONG size, flags, kind; const wchar_t* name; ULONG bytes, access, how, room, none; };
struct Property { ULONG size, flags, kind; const wchar_t* name; ULONG bytes; Key key; ULONG type; const void* value; ULONG value_bytes, room; };
struct Delete { ULONG size, flags, kind; const wchar_t* name; ULONG bytes, none, room, more; };
struct List { ULONG size, flags, kind, none[5], room, more; };

static HANDLE g_manager;
static union { ULONG word[1024]; BYTE byte[4096]; } g_answer;

template <class T>
static ULONG ask(ULONG code, T& in, ULONG room) {
    in.size = sizeof in, in.room = room;
    memset(&g_answer, 0, sizeof g_answer);
    IO_STATUS_BLOCK io;
    const NTSTATUS s = NtDeviceIoControlFile(g_manager, nullptr, nullptr, nullptr, &io, code, &in, sizeof in, &g_answer, room);
    return s ? s : g_answer.word[1];
}

static ULONG open(const wchar_t* name, ULONG how) {
    Open in{0, 0, kInf, name, static_cast<ULONG>(wcslen(name) + 1) * 2, KEY_READ, how, 0, 0};
    const ULONG s = ask(0x47086B, in, 16);
    if (!s) {
        HANDLE key;
        memcpy(&key, g_answer.byte + 8, sizeof key);
        DWORD subkeys = 99;
        const LONG e = RegQueryInfoKeyW(static_cast<HKEY>(key), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, nullptr, nullptr, nullptr,
                                        nullptr, nullptr);
        printf("  a key %ld with %s\n", e, subkeys ? "properties" : "nothing in it");
        CloseHandle(key);
    }
    return s;
}

static ULONG remove(const wchar_t* name) {
    Delete in{0, 0, kInf, name, static_cast<ULONG>(wcslen(name) + 1) * 2, 0, 0, 0};
    return ask(0x470873, in, 8);
}

static Property property(const wchar_t* name) {
    constexpr Key provider = {{0x8163eb01, 0x142c, 0x4f7a, {0x94, 0xe1, 0xa2, 0x74, 0xcc, 0x47, 0xdb, 0xba}}, 3};
    return {0, 0, kInf, name, static_cast<ULONG>(wcslen(name) + 1) * 2, provider, 0, nullptr, 0, 0};
}

static int listed(const wchar_t* name) {
    List in{0, 0, kInf, {}, 0, 0};
    ULONG s = ask(0x470877, in, 20);
    const ULONG bytes = g_answer.word[2];
    if (s != 0xC0000023) return printf("  the size of the list: %lx\n", s), -1;
    BYTE* all = static_cast<BYTE*>(calloc(1, bytes + 16));
    IO_STATUS_BLOCK io;
    in.room = bytes + 16;
    s = NtDeviceIoControlFile(g_manager, nullptr, nullptr, nullptr, &io, 0x470877, &in, sizeof in, all, bytes + 16);
    int n = 0;
    if (!s && !reinterpret_cast<ULONG*>(all)[1])
        for (auto* p = reinterpret_cast<wchar_t*>(all + 16); *p; p += wcslen(p) + 1) n += !wcscmp(p, name);
    free(all);
    return n;
}

static void add() {
    FILE* f = fopen("C:\\t\\pntstore.inf", "wb");
    fputs("[Version]\r\nSignature=\"$Windows NT$\"\r\nClass=System\r\nClassGuid={4d36e97d-e325-11ce-bfc1-08002be10318}\r\nProvider=%Me%\r\n"
          "DriverVer=01/01/2026,1.0.0.0\r\nCatalogFile=pntstore.cat\r\nPnpLockdown=1\r\n[Manufacturer]\r\n%Me%=Models,NTarm64\r\n[Models.NTarm64]\r\n"
          "%Me%=Install,ROOT\\PNTSTORE\r\n[Install.NT]\r\n[Install.NT.Services]\r\nAddService=,2\r\n[Strings]\r\nMe=\"PocketNT test\"\r\n", f);
    fclose(f);
    SetupSetNonInteractiveMode(TRUE);
    SetLastError(0);
    const ULONGLONG t = GetTickCount64();
    BOOL ok = SetupCopyOEMInfW(L"C:\\t\\pntstore.inf", nullptr, SPOST_PATH, 0, nullptr, 0, nullptr, nullptr);
    printf("not signed: %d %lx%s\n", ok, ok ? 0 : GetLastError(), GetTickCount64() - t < 50000 ? "" : ", after a long time");
    DeleteFileW(L"C:\\t\\pntstore.inf");
}

// The service that adds packages ends by itself when it had nothing to do for some minutes, and starts again when it is needed.
static DWORD end_service() {
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE service = OpenServiceW(manager, L"DeviceInstall", SERVICE_STOP | SERVICE_QUERY_STATUS);
    SERVICE_STATUS s{};
    ControlService(service, SERVICE_CONTROL_STOP, &s);
    for (int i = 0; i < 100 && QueryServiceStatus(service, &s) && s.dwCurrentState != SERVICE_STOPPED; ++i) Sleep(100);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return s.dwCurrentState;
}

// An installer may have used it before. The task scheduler empties the list of services that start when somebody looks for them.
static DWORD start_scheduler() {
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE service = OpenServiceW(manager, L"Schedule", SERVICE_START | SERVICE_QUERY_STATUS);
    SERVICE_STATUS s{};
    StartServiceW(service, 0, nullptr);
    for (int i = 0; i < 300 && QueryServiceStatus(service, &s) && s.dwCurrentState != SERVICE_RUNNING; ++i) Sleep(100);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return s.dwCurrentState;
}

static void start_service(DWORD when) {
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\DeviceInstall", L"Start", REG_DWORD, &when, sizeof when);
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2) {
        printf("the task scheduler runs: %d\n", start_scheduler() == SERVICE_RUNNING);
        Sleep(1000);
        printf("the service has ended: %d\n", end_service() == SERVICE_STOPPED);
        add();
        return 0;
    }
    if (argc > 1) {
        // Nobody waits for one that is disabled.
        for (DWORD start = SERVICE_DEMAND_START; start <= SERVICE_DISABLED; ++start) {
            start_service(start);
            printf("the service has ended: %d\n", end_service() == SERVICE_STOPPED);
            add();
        }
        start_service(SERVICE_DEMAND_START);
        return 0;
    }
    add();

    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\Device\\DeviceApi\\CMApi");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    IO_STATUS_BLOCK io;
    printf("the manager: %lx\n", NtOpenFile(&g_manager, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &io, 3, FILE_SYNCHRONOUS_IO_NONALERT));
    const wchar_t *plain = L"pntstore_test.inf", *added = L"@DRIVERS:pntstore_test.inf", *own = L"@SYSTEM:pntstore_test.inf";
    printf("before: %lx, listed %d\n", open(plain, 2), listed(plain));
    printf("made: %lx\n", open(added, 1));
    printf("there: %lx, among Windows' own: %lx, listed %d\n", open(plain, 2), open(own, 2), listed(plain));

    auto p = property(added);
    printf("a property: %lx", ask(0x470813, p, 64));
    p.type = 0x12, p.value = L"PocketNT", p.value_bytes = 18;
    printf(", set %lx", ask(0x470817, p, 8));
    p = property(plain);
    printf(", then %lx", ask(0x470813, p, 64));
    printf(" type %lx, %lu bytes: %ls", g_answer.word[3], g_answer.word[2], reinterpret_cast<wchar_t*>(g_answer.word + 4));
    printf(", without room %lx\n", ask(0x470813, p, 24));
    p = property(added);
    printf("taken away: %lx", ask(0x470817, p, 8));
    printf(", then %lx\n", ask(0x470813, p, 64));

    printf("deleted: %lx", remove(added));
    printf(", again %lx, listed %d\n", remove(added), listed(plain));
    const wchar_t* names[] = {L"", L"@DRIVERS:", L"@NOWHERE:pntstore_test.inf", L"..\\pntstore_test.inf"};
    for (auto* wrong : names)
        printf("not a name: made %lx", open(wrong, 1)), printf(", deleted %lx\n", remove(wrong));
}
