// A program that asks to be told when the system sleeps and wakes, and takes that back, as Steam does when it ends. Each call has
// 5 seconds.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>

struct Subscription {  // DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS
    ULONG(CALLBACK *callback)(void *, ULONG, void *);
    void *context;
};
static constexpr DWORD kCallback = 2;  // DEVICE_NOTIFY_CALLBACK

static ULONG CALLBACK told(void *, ULONG, void *) { return 0; }
static DWORD WINAPI unregister(void *h) { return UnregisterSuspendResumeNotification(h); }

static bool round(const char *name, void *who, DWORD kind) {
    HPOWERNOTIFY h = RegisterSuspendResumeNotification(who, kind);
    printf("%s: %s\n", name, h ? "registered" : "not registered");
    HANDLE t = CreateThread(nullptr, 0, unregister, h, 0, nullptr);
    DWORD done = 0;
    if (WaitForSingleObject(t, 5000)) return printf("%s: does not come back\n", name), false;
    GetExitCodeThread(t, &done);
    printf("%s: %s\n", name, done ? "unregistered" : "not unregistered");
    return true;
}

int main() {
    HWND window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    Subscription callback{told, nullptr};
    // Twice: the second time everything is made again.
    bool ok = true;
    for (int i = 0; ok && i < 2; i++) ok = round("window", window, DEVICE_NOTIFY_WINDOW_HANDLE) && round("callback", &callback, kCallback);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), !ok);
}
