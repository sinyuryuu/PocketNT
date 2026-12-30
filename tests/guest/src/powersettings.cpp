// Power settings, whose first value comes when a program begins to watch them, and the next ones when they change.
#include <windows.h>
#include <powrprof.h>

#include <cstdio>
#include <cstring>

struct Setting {
    const char* what;
    GUID guid;
    HANDLE came = nullptr;
    HPOWERNOTIFY watch = nullptr;
    DWORD bytes = 0, value = 0;
};

// DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS and DEVICE_NOTIFY_CALLBACK, which this compiler's headers lack.
struct Subscribe {
    ULONG(CALLBACK* callback)(void* context, ULONG type, void* data);
    void* context;
};
constexpr DWORD kNotifyCallback = 2;

static ULONG CALLBACK heard(void* context, ULONG type, void* data) {
    auto* s = static_cast<Setting*>(context);
    auto* p = static_cast<POWERBROADCAST_SETTING*>(data);
    if (type != PBT_POWERSETTINGCHANGE || !IsEqualGUID(p->PowerSetting, s->guid)) return 0;
    s->bytes = p->DataLength;
    s->value = p->DataLength >= sizeof(DWORD) ? *reinterpret_cast<DWORD*>(p->Data) : 99;
    SetEvent(s->came);
    return 0;
}

// The app tells the kernel how the battery is, in a line. Here the line comes from a file, which POCKETNT_INPUT names.
static void battery(int state) {
    HANDLE f = CreateFileW(L"C:\\t\\input.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    char line[16];
    DWORD n = 0;
    WriteFile(f, line, snprintf(line, sizeof line, "B %d\n", state), &n, nullptr);
    CloseHandle(f);
}

static void watch(Setting& s) {
    Subscribe to{heard, &s};
    const DWORD error = PowerSettingRegisterNotification(&s.guid, kNotifyCallback, &to, &s.watch);
    if (error) printf("%s: error %lu\n", s.what, error);
}

static void show(Setting& s) {
    if (WaitForSingleObject(s.came, 3000) == WAIT_OBJECT_0) printf("  %s: %lu bytes, %lu\n", s.what, s.bytes, s.value);
    else printf("  %s: nothing heard\n", s.what);
}

// A window hears it as a message, which is sent without waiting for the window. Here the window looks at it late, and the heap has
// been used for other things by then.
static LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_POWERBROADCAST || wp != PBT_POWERSETTINGCHANGE) return DefWindowProcW(h, msg, wp, lp);
    auto* p = reinterpret_cast<POWERBROADCAST_SETTING*>(lp);
    printf("  a window: %lu bytes, %lu\n", p->DataLength, p->DataLength == 4 ? *reinterpret_cast<DWORD*>(p->Data) : 99);
    return TRUE;
}
static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp) { return CallNextHookEx(nullptr, code, wp, lp); }

static void in_a_window(const Setting& s) {
    WNDCLASSW type{};
    type.lpfnWndProc = window_proc;
    type.lpszClassName = L"power";
    RegisterClassW(&type);
    HWND w = CreateWindowW(L"power", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    HHOOK watching = SetWindowsHookExW(WH_CALLWNDPROC, hook, nullptr, GetCurrentThreadId());  // File Explorer has such a hook
    HPOWERNOTIFY watch = RegisterPowerSettingNotification(w, &s.guid, DEVICE_NOTIFY_WINDOW_HANDLE);
    Sleep(500);
    for (int i = 0; i < 2000; ++i)
        if (void* p = HeapAlloc(GetProcessHeap(), 0, 16 + i % 32)) memset(p, 0x73, 16 + i % 32);
    MSG m;
    for (int i = 0; i < 20; ++i, Sleep(10))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    UnregisterPowerSettingNotification(watch);
    UnhookWindowsHookEx(watching);
    DestroyWindow(w);
}

int main() {
    Setting settings[] = {
        {"power source", {0x5D3E9A59, 0xE9D5, 0x4B00, {0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48}}},
        {"battery left", {0xA7AD8041, 0xB45A, 0x4CAE, {0x87, 0xA3, 0xEE, 0xCB, 0xB4, 0x68, 0xA9, 0xE1}}},
        {"battery saver", {0xE00958C0, 0xC213, 0x4ACE, {0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5}}},
        {"display", {0x6FE69556, 0x704A, 0x47A0, {0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47}}},
        {"monitor", {0x02731015, 0x4510, 0x4526, {0x99, 0xE6, 0xE5, 0xA1, 0x7E, 0xBD, 0x1A, 0xEA}}},
        {"session's display", {0x2B84C20E, 0xAD23, 0x4DDF, {0x93, 0xDB, 0x05, 0xFF, 0xBD, 0x7E, 0xFC, 0xA5}}},
        {"standby", {0xE1233993, 0xEAA4, 0x470F, {0x9D, 0xE7, 0xA3, 0x51, 0xC1, 0xB6, 0xFB, 0x71}}},
    };
    Setting &source = settings[0], &left = settings[1];
    for (Setting& s : settings) s.came = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    puts("without a battery");
    for (Setting& s : settings) watch(s), show(s);
    in_a_window(left);
    puts("on the battery");
    battery(0x900 + 83);
    show(source), show(left);
    puts("a little later");
    battery(0x900 + 82);
    show(left);
    for (Setting& s : settings) PowerSettingUnregisterNotification(s.watch);
    puts("a program that comes now");
    for (Setting& s : settings) watch(s), show(s);
    puts("on the mains");
    battery(0x700 + 82);
    show(source);
    for (Setting& s : settings) PowerSettingUnregisterNotification(s.watch);
    battery(0);
}
