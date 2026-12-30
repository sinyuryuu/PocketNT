// A program that frees user32 and loads it again, as Steam's web helper does. The new user32 knows nothing of what the program said about
// DPI (its manifest does, dpiagain.rc), and has to hear the same of the screen as the first.
#include <windows.h>

#include <cstdio>

static DWORD WINAPI look(void *when) {
    HMODULE user32 = LoadLibraryW(L"user32.dll");
#define GET(name) const auto p##name = reinterpret_cast<decltype(&name)>(GetProcAddress(user32, #name))
    GET(GetMonitorInfoW);
    GET(MonitorFromPoint);
    GET(GetThreadDpiAwarenessContext);
    GET(GetAwarenessFromDpiAwarenessContext);
    GET(SetProcessDpiAwarenessContext);
    MONITORINFO m{sizeof m};
    pGetMonitorInfoW(pMonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &m);
    printf("%s: monitor %ld x %ld, awareness %d", static_cast<const char *>(when), m.rcMonitor.right, m.rcMonitor.bottom,
           pGetAwarenessFromDpiAwarenessContext(pGetThreadDpiAwarenessContext()));
    const BOOL set = pSetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    printf(", set once more: %d, error %lu\n", set, set ? 0 : GetLastError());
    FreeLibrary(user32);
    return 0;
}

int main() {
    char first[] = "user32", second[] = "loaded again", thread[] = "a new thread";
    look(first);
    printf("gone: %d\n", !GetModuleHandleW(L"user32.dll"));
    look(second);
    HANDLE t = CreateThread(nullptr, 0, look, thread, 0, nullptr);
    WaitForSingleObject(t, INFINITE);
}
