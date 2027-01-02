#include <windows.h>
#include <cstdio>

int main() {
    HMODULE u = GetModuleHandleW(L"win32u.dll");
    auto get = reinterpret_cast<BOOL(WINAPI *)(HWND, HANDLE *)>(
        GetProcAddress(u, "NtUserGetResizeDCompositionSynchronizationObject"));
    auto done = reinterpret_cast<BOOL(WINAPI *)(HWND)>(GetProcAddress(u, "NtUserLayoutCompleted"));
    if (!get || !done) return 1;
    auto create = [] { return CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 32, 32, nullptr, nullptr, nullptr, nullptr); };
    HWND a = create(), b = create();
    HANDLE first = nullptr, second = nullptr, other = nullptr;
    if (!a || !b || !get(a, &first) || !get(a, &second) || !get(b, &other)) return 2;
    bool shared = first != second && ResetEvent(first) && WaitForSingleObject(second, 0) == WAIT_TIMEOUT;
    bool separate = ResetEvent(other) && done(b) && WaitForSingleObject(other, 0) == WAIT_OBJECT_0 &&
                    WaitForSingleObject(second, 0) == WAIT_TIMEOUT;
    CloseHandle(first);
    bool signal = done(a) && WaitForSingleObject(second, 0) == WAIT_OBJECT_0;
    std::printf("shared reset: %d\nindependent windows: %d\nlayout signals remaining handle: %d\n",
                shared, separate, signal);
    CloseHandle(second);
    CloseHandle(other);
    DestroyWindow(a);
    DestroyWindow(b);
    return shared && separate && signal ? 0 : 3;
}
