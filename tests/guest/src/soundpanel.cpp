// What Windows' sound settings (mmsys.cpl) ask before they list a device, and the list itself. "soundpanel ask" leaves out the panel.
#include <windows.h>
#include <commctrl.h>
#include <mmdeviceapi.h>
#include <stdio.h>

static void service(SC_HANDLE manager, const wchar_t* name) {
    SC_HANDLE s = OpenServiceW(manager, name, SERVICE_QUERY_STATUS);
    SERVICE_STATUS status{};
    for (int i = 0; i < 100 && QueryServiceStatus(s, &status) && status.dwCurrentState != SERVICE_RUNNING; ++i) Sleep(100);  // it starts with Windows
    printf("%ls: %s\n", name, status.dwCurrentState == SERVICE_RUNNING ? "runs" : "does not run");
    CloseServiceHandle(s);
}

static void devices(IMMDeviceEnumerator* all, DWORD states) {
    IMMDeviceCollection* some = nullptr;
    UINT count = 0;
    HRESULT hr = all->EnumAudioEndpoints(eAll, states, &some);
    if (some) some->GetCount(&count), some->Release();
    printf("states %08lx: %08lx, %s\n", states, static_cast<unsigned long>(hr), count ? "some" : "none");
}

// In no header: the function at 4 gives the state of the device, with more in its higher bits; the one at 8 gives a 0.
static void device(IMMDeviceEnumerator* all, EDataFlow flow) {
    static const GUID id = {0x4ad09240, 0x33fe, 0x47f1, {0xb2, 0x28, 0x2a, 0xb7, 0xe8, 0x00, 0xe5, 0x64}};
    using Ask = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, DWORD*);
    IMMDevice* d = nullptr;
    IUnknown *more = nullptr, *back = nullptr, *self = nullptr;
    if (FAILED(all->GetDefaultAudioEndpoint(flow, eConsole, &d))) return void(printf("no device\n"));
    HRESULT hr = d->QueryInterface(id, reinterpret_cast<void**>(&more));
    printf("%s: %08lx\n", flow == eRender ? "speakers" : "microphone", static_cast<unsigned long>(hr));
    if (!more) return;
    DWORD state = 99, zero = 99;
    Ask* calls = *reinterpret_cast<Ask**>(more);
    hr = calls[4](more, &state);
    printf("  state: %08lx, %s\n", static_cast<unsigned long>(hr), (state & DEVICE_STATEMASK_ALL) == DEVICE_STATE_ACTIVE ? "active" : "another");
    hr = calls[8](more, &zero);
    printf("  the other: %08lx, %lu\n", static_cast<unsigned long>(hr), zero);
    more->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&back));
    d->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&self));
    printf("  %s\n", back && back == self ? "the same object" : "another object");
}

struct Look {
    const wchar_t* cls;
    HWND found;
};
static BOOL CALLBACK look_at(HWND w, LPARAM p) {
    auto& look = *reinterpret_cast<Look*>(p);
    wchar_t name[40] = L"";
    GetClassNameW(w, name, 40);
    if (IsWindowVisible(w) && !lstrcmpW(name, look.cls)) look.found = w;
    return !look.found;
}
static HWND find(HWND in, const wchar_t* cls) {
    Look look{cls, nullptr};
    EnumChildWindows(in, look_at, reinterpret_cast<LPARAM>(&look));
    return look.found;
}

// The pages for playing and for recording each have a list.
static void panel() {
    wchar_t command[] = L"rundll32.exe shell32.dll,Control_RunDLL mmsys.cpl";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return void(printf("no panel\n"));
    HWND top = nullptr, list = nullptr;
    for (int i = 0; i < 150 && !list; ++i) {
        Sleep(100);
        for (top = nullptr; !list && (top = FindWindowExW(nullptr, top, L"#32770", nullptr));) {
            DWORD pid = 0;
            GetWindowThreadProcessId(top, &pid);
            if (pid == pi.dwProcessId) list = find(top, L"SysListView32");
            if (list) break;
        }
    }
    for (int page = 0; page < 2; ++page) {
        LRESULT count = 0;
        if (page && top) SendMessageW(find(top, L"SysTabControl32"), TCM_SETCURFOCUS, 1, 0);
        // "No audio devices are installed" is no item of the list.
        for (int i = 0; i < 50 && !count; ++i) Sleep(100), count = top ? SendMessageW(find(top, L"SysListView32"), LVM_GETITEMCOUNT, 0, 0) : 0;
        printf("%s: %s\n", page ? "recording" : "playing", count ? "a device" : "no device");
    }
    if (top) PostMessageW(top, WM_COMMAND, IDCANCEL, 0);
    if (WaitForSingleObject(pi.hProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1), printf("it had to be ended\n");
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    service(manager, L"AudioEndpointBuilder");
    service(manager, L"Audiosrv");
    IMMDeviceEnumerator* all = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&all));
    if (!all) return 1;
    const DWORD asked[] = {0x1000000F, 0xF000000F, 0x10000000, 0x0800000F, 0x0000001F, 0};
    for (DWORD states : asked) devices(all, states);
    device(all, eRender);
    device(all, eCapture);
    if (argc < 2) panel();
    return 0;
}
