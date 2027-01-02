// A gamepad that comes while a program runs, as Windows.Gaming.Input tells it (Chrome and Unity use it), and what it is told itself:
// of the device, not only of its interfaces. The gamepad is written to C:\t\pad.in (see gamepad.cpp).
#include <windows.h>
#include <cfgmgr32.h>
#include <inspectable.h>

#include <cstdio>

static void send(const char* line) {
    FILE* f = fopen("C:\\t\\pad.in", "ab");
    fprintf(f, "%s\n", line);
    fclose(f);
}

static const GUID kStatics = {0x8BBCE529, 0xD49C, 0x39E9, {0x95, 0x60, 0xE4, 0x7D, 0xDE, 0x96, 0xB7, 0xC8}};
struct Gamepads : IInspectable {  // IGamepadStatics
    virtual HRESULT __stdcall add_added(IUnknown*, INT64*) = 0;
    virtual HRESULT __stdcall remove_added(INT64) = 0;
    virtual HRESULT __stdcall add_removed(IUnknown*, INT64*) = 0;
    virtual HRESULT __stdcall remove_removed(INT64) = 0;
    virtual HRESULT __stdcall all(IInspectable**) = 0;
};
struct View : IInspectable {
    virtual HRESULT __stdcall at(UINT, IInspectable**) = 0;
    virtual HRESULT __stdcall size(UINT*) = 0;
};
struct Handler : IUnknown {
    LONG volatile calls = 0;
    HRESULT __stdcall QueryInterface(REFIID id, void** p) override {
        static const GUID agile = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};
        static const GUID self = {0x8A7639EE, 0x624A, 0x501A, {0xBB, 0x53, 0x56, 0x2D, 0x1E, 0xC1, 0x1B, 0x52}};  // of a gamepad's events
        const bool known = id == IID_IUnknown || id == agile || id == self;
        *p = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { return 2; }
    ULONG __stdcall Release() override { return 1; }
    virtual HRESULT __stdcall Invoke(IInspectable*, IInspectable*) { return InterlockedIncrement(&calls), S_OK; }
};

static LONG volatile g_all[3], g_one[3];
static DWORD CALLBACK told(HCMNOTIFICATION, void* to, CM_NOTIFY_ACTION what, CM_NOTIFY_EVENT_DATA* d, DWORD) {
    if (what >= CM_NOTIFY_ACTION_DEVICEINSTANCEENUMERATED && d->FilterType == CM_NOTIFY_FILTER_TYPE_DEVICEINSTANCE && wcsstr(d->u.DeviceInstance.InstanceId, L"VID_045E&PID_028E"))
        InterlockedIncrement(static_cast<LONG volatile*>(to) + (what - CM_NOTIFY_ACTION_DEVICEINSTANCEENUMERATED));
    return 0;
}

static unsigned count(Gamepads* g) {
    IInspectable* v = nullptr;
    UINT n = 0;
    if (g->all(&v) || !v) return 99;
    static_cast<View*>(v)->size(&n);
    v->Release();
    return n;
}

int main() {
    const HMODULE combase = LoadLibraryW(L"combase.dll");
    const auto RoInitialize = reinterpret_cast<HRESULT(__stdcall*)(int)>(GetProcAddress(combase, "RoInitialize"));
    const auto WindowsCreateString = reinterpret_cast<HRESULT(__stdcall*)(const wchar_t*, UINT32, void**)>(GetProcAddress(combase, "WindowsCreateString"));
    const auto RoGetActivationFactory = reinterpret_cast<HRESULT(__stdcall*)(void*, REFIID, void**)>(GetProcAddress(combase, "RoGetActivationFactory"));
    setvbuf(stdout, nullptr, _IONBF, 0);
    CM_NOTIFY_FILTER f{};
    f.cbSize = sizeof f, f.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINSTANCE, f.Flags = CM_NOTIFY_FILTER_FLAG_ALL_DEVICE_INSTANCES;
    HCMNOTIFICATION a = nullptr, b = nullptr;
    printf("asked to be told of all devices: %lu\n", CM_Register_Notification(&f, const_cast<LONG*>(g_all), told, &a));
    f.Flags = 0;
    wcscpy(f.u.DeviceInstance.InstanceId, L"usb\\vid_045e&pid_028e\\pnt0");
    printf("and of one: %lu\n", CM_Register_Notification(&f, const_cast<LONG*>(g_one), told, &b));

    printf("init %lx\n", RoInitialize(1));
    void* name;
    WindowsCreateString(L"Windows.Gaming.Input.Gamepad", 28, &name);
    Gamepads* g = nullptr;
    printf("factory %lx\n", RoGetActivationFactory(name, kStatics, reinterpret_cast<void**>(&g)));
    if (!g) return 1;
    static Handler came, went;
    INT64 t[2];
    printf("added %lx, ", g->add_added(&came, &t[0]));
    printf("removed %lx\n", g->add_removed(&went, &t[1]));
    printf("at first %u\n", count(g));
    Sleep(500);  // it has looked at what is there
    for (int round = 1; round <= 2; ++round) {
        send("j 0 0 0 0 0 0 0 0");
        for (int i = 0; i < 2500 && (came.calls < round || !count(g)); ++i) Sleep(10);
        printf("came %ld, now %u\n", came.calls, count(g));
        send("j 0");
        for (int i = 0; i < 2500 && (went.calls < round || count(g)); ++i) Sleep(10);
        printf("went %ld, now %u\n", went.calls, count(g));
    }
    for (int i = 0; i < 500 && g_all[2] < 4; ++i) Sleep(10);
    printf("all devices: found %ld, started %ld, gone %ld\n", g_all[0], g_all[1], g_all[2]);
    printf("one of them: found %ld, started %ld, gone %ld\n", g_one[0], g_one[1], g_one[2]);
    fflush(stdout);
    ExitProcess(0);
}
