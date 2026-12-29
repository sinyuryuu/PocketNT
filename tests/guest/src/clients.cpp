// Clients of a service that end in the middle of their calls, by themselves or ended by another process. The service has to
// stay: RPCSS, which most programs need, learns of each one's end while its threads still work on that one's calls.
// And programs that end while others copy handles to them, as browsers do with those that show their pages.
//   clients [how many]
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstdlib>

static CLSID g_class = {0x5a1f1c10, 0x77aa, 0x4d21, {0x9b, 0x10, 1, 2, 3, 4, 5, 6}};

struct Factory : IClassFactory {
    STDMETHODIMP QueryInterface(REFIID i, void** p) override {
        *p = i == IID_IUnknown || i == IID_IClassFactory ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown*, REFIID, void** p) override {
        *p = nullptr;
        return E_NOTIMPL;
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
} g_factory;

static HRESULT add(DWORD number, DWORD& cookie) {
    CLSID id = g_class;
    id.Data1 ^= number;
    return CoRegisterClassObject(id, &g_factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie);
}

static DWORD WINAPI call(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        DWORD cookie = 0;
        add(GetCurrentThreadId(), cookie);
        IUnknown* u = nullptr;
        if (SUCCEEDED(CoGetClassObject(g_class, CLSCTX_LOCAL_SERVER, nullptr, IID_IUnknown, reinterpret_cast<void**>(&u))) && u) u->Release();
        IRunningObjectTable* table = nullptr;
        if (SUCCEEDED(GetRunningObjectTable(0, &table))) {
            IEnumMoniker* all = nullptr;
            if (SUCCEEDED(table->EnumRunning(&all)) && all) all->Release();
            table->Release();
        }
        CoRevokeClassObject(cookie);
    }
}

static LONG g_copies;
static DWORD WINAPI copy_to(void* other) {
    HANDLE self = GetCurrentProcess(), own = CreateEventW(nullptr, TRUE, FALSE, nullptr), copy;
    while (DuplicateHandle(self, own, other, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) InterlockedIncrement(&g_copies);
    return GetLastError();
}

// Several threads at once, so that some always wait for an answer when the other program ends. Each has to be told so.
static void others_end() {
    int back = 0, denied = 0;
    for (int round = 0; round < 5 && back == round * 6; round++) {
        wchar_t line[] = L"cmd.exe";
        STARTUPINFOW s{sizeof s};
        PROCESS_INFORMATION p{};
        if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &s, &p)) break;
        g_copies = 0;
        HANDLE threads[6];
        for (HANDLE& t : threads) t = CreateThread(nullptr, 0, copy_to, p.hProcess, 0, nullptr);
        for (int i = 0; i < 5000 && InterlockedCompareExchange(&g_copies, 0, 0) < 100; i++) Sleep(1);
        TerminateProcess(p.hProcess, 0);
        WaitForMultipleObjects(6, threads, TRUE, 20000);
        for (HANDLE t : threads) {
            DWORD error = 0;
            if (WaitForSingleObject(t, 0) == WAIT_OBJECT_0 && GetExitCodeThread(t, &error)) back++;
            if (error == ERROR_ACCESS_DENIED) denied++;
            CloseHandle(t);
        }
        CloseHandle(p.hThread);
        CloseHandle(p.hProcess);
    }
    printf("copying to programs that end: %d of 30 came back, %d denied\n", back, denied);
}

int main(int argc, char** argv) {
    if (argc > 2) {  // a client
        for (int i = 0; i < 4; i++) CreateThread(nullptr, 0, call, nullptr, 0, nullptr);
        Sleep(static_cast<DWORD>(atoi(argv[2])));
        TerminateProcess(GetCurrentProcess(), 0);
    }
    const int most = argc > 1 ? atoi(argv[1]) : 60;
    char me[MAX_PATH];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD cookie = 0;
    printf("before: %08lx\n", add(0, cookie));
    fflush(stdout);
    HANDLE running[4] = {};
    ULONGLONG until[4] = {};
    srand(7);
    for (int started = 0, left = 4; left;) {
        left = 0;
        for (int i = 0; i < 4; i++) {
            if (running[i] && GetTickCount64() > until[i]) TerminateProcess(running[i], 0);
            if (running[i] && WaitForSingleObject(running[i], 0) == WAIT_TIMEOUT) {
                left++;
                continue;
            }
            if (running[i]) CloseHandle(running[i]);
            running[i] = nullptr;
            if (started == most) continue;
            char line[MAX_PATH + 40];
            const int after = 60 + rand() % 200;
            wsprintfA(line, "\"%s\" x %d", me, started % 2 ? after : 60000);
            until[i] = GetTickCount64() + (started % 2 ? 60000 : 100 + after);
            STARTUPINFOA s{sizeof s};
            PROCESS_INFORMATION p{};
            if (!CreateProcessA(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p)) {
                printf("client %d: error %lu\n", started, GetLastError());
                return 1;
            }
            CloseHandle(p.hThread);
            running[i] = p.hProcess;
            started++;
            left++;
        }
        Sleep(3);
    }
    printf("after %d clients: %08lx\n", most, add(1, cookie));
    others_end();
    return 0;
}
