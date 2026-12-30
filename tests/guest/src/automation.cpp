// Reads the window of another program through UI Automation, as screen readers and many programs' helpers do. It takes a
// hook that is carried into the other program, a pipe between the two, and messages that wait without a limit.
#include <initguid.h>
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <cstdio>
#include <cwchar>

static LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) PostQuitMessage(7);
    return DefWindowProcW(w, msg, wp, lp);
}

static int other_program() {
    WNDCLASSW c = {};
    c.lpfnWndProc = window_proc;
    c.lpszClassName = L"automation test";
    c.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&c);
    HWND w = CreateWindowW(c.lpszClassName, L"The other window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, nullptr, nullptr, c.hInstance, nullptr);
    CreateWindowW(L"BUTTON", L"Press here", WS_CHILD | WS_VISIBLE, 10, 10, 100, 30, w, nullptr, c.hInstance, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    return static_cast<int>(m.wParam);
}

static bool named(IUIAutomationElement* e, const wchar_t* want) {
    BSTR name = nullptr;
    const bool is = e && SUCCEEDED(e->get_CurrentName(&name)) && name && !std::wcscmp(name, want);
    SysFreeString(name);
    return is;
}

int main(int argc, char**) {
    if (argc > 1) return other_program();
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    wchar_t line[] = L"C:\\t\\automation.exe window";
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return printf("not started: %lu\n", GetLastError()), 1;
    HWND w = nullptr, button = nullptr;
    for (int i = 0; i < 500 && !button; ++i, Sleep(20))
        if ((w = FindWindowW(L"automation test", nullptr))) button = FindWindowExW(w, nullptr, L"BUTTON", nullptr);

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* a = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, reinterpret_cast<void**>(&a));
    if (FAILED(hr)) return printf("no automation: %08lx\n", hr), 1;
    int windows = 0, buttons = 0;
    for (int i = 0; i < 20; ++i) {
        IUIAutomationElement *e = nullptr, *b = nullptr;
        if (FAILED(hr = a->ElementFromHandle(w, &e))) printf("window %d: %08lx\n", i, hr);
        else if (named(e, L"The other window")) ++windows;
        if (FAILED(hr = a->ElementFromHandle(button, &b))) printf("button %d: %08lx\n", i, hr);
        else if (named(b, L"Press here")) ++buttons;
        if (e) e->Release();
        if (b) b->Release();
    }
    printf("window: %d of 20\nbutton: %d of 20\n", windows, buttons);
    PostMessageW(w, WM_CLOSE, 0, 0);
    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 10000)) TerminateProcess(pi.hProcess, 1);
    GetExitCodeProcess(pi.hProcess, &code);
    printf("ended: %lu\n", code);
}
