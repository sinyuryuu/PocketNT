// A click on what an input sink of DirectComposition takes: how the window that shows it becomes the active one.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <process.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }
template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

enum : DWORD { kVisual = 180, kSurface = 41 };                  // types of resources
enum : DWORD { kLeft = 1, kTop = 2, kContent = 11, kClip = 13, kUnhit = 37, kRoot = 52 };  // what a visual has

static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDXGIFactoryMedia* g_factory;

struct Channel {
    HANDLE h = nullptr;
    DWORD* batch = nullptr;
    Channel() {
        SIZE_T size = 0x1000;
        service<LONG(NTAPI*)(HANDLE*, SIZE_T*, DWORD**)>("NtDCompositionCreateChannel")(&h, &size, &batch);
    }
    LONG say(DWORD size) {
        DWORD done;
        BOOLEAN gone;
        return service<LONG(NTAPI*)(HANDLE, DWORD, DWORD*, BOOLEAN*)>("NtDCompositionProcessChannelBatchBuffer")(h, size, &done, &gone);
    }
    LONG words(DWORD a, DWORD b, DWORD c = 0, DWORD d = 0, DWORD e = 0, DWORD size = 16) { return batch[0] = a, batch[1] = b, batch[2] = c, batch[3] = d, batch[4] = e, say(size); }
    LONG visual(DWORD id) { return words(2, id, kVisual); }
    LONG drop(DWORD id) { return words(4, id, 0, 0, 0, 8); }
    LONG refer(DWORD id, DWORD what, DWORD other) { return words(16, id, what, other); }
    LONG child(DWORD id, DWORD other) { return words(20, id, other, 1, 0, 20); }
    LONG number(DWORD id, DWORD what, float v) { return words(12, id, what, *reinterpret_cast<DWORD*>(&v)); }
    LONG open(DWORD id, HANDLE of, DWORD type, DWORD place) { return batch[0] = 3, batch[1] = id, *reinterpret_cast<DWORD64*>(batch + 2) = reinterpret_cast<ULONG_PTR>(of), batch[4] = type, batch[5] = place, say(24); }
    LONG clip(DWORD id, float l, float t, float r, float b) {
        batch[0] = 15, batch[1] = id, batch[2] = kClip, batch[3] = 16;
        const float v[4] = {l, t, r, b};
        CopyMemory(batch + 4, v, 16);
        return say(32);
    }
    void surface(DWORD id, HANDLE of) {
        words(2, id, kSurface);
        batch[0] = 13, batch[1] = id, batch[2] = batch[3] = 0, *reinterpret_cast<DWORD64*>(batch + 4) = reinterpret_cast<ULONG_PTR>(of);
        say(24);
    }
    LONG sink(DWORD id, HANDLE of) { return batch[0] = 22, batch[1] = id, *reinterpret_cast<DWORD64*>(batch + 2) = reinterpret_cast<ULONG_PTR>(of), say(16); }
    LONG commit() {
        DWORD id, more;
        const LONG s = service<LONG(NTAPI*)(HANDLE, DWORD*, DWORD*, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR)>("NtDCompositionCommitChannel")(h, &id, &more, 0, 0, 0, 0, 0);
        if (s) printf("(commit %08lx) ", s);
        return s;
    }
    LONG release() {
        DWORD64 gone = 0;
        return service<LONG(NTAPI*)(HANDLE, DWORD64*)>("NtDCompositionReleaseAllResources")(h, &gone);
    }
    LONG destroy() { return service<LONG(NTAPI*)(HANDLE)>("NtDCompositionDestroyChannel")(h); }
};

// A surface of 100x100 with one colour.
static HANDLE surface(float r, float g, float b) {
    HANDLE h = nullptr;
    DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &h);
    DXGI_SWAP_CHAIN_DESC1 d{100, 100, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    IDXGISwapChain1* chain = nullptr;
    HRESULT hr = g_factory->CreateSwapChainForCompositionSurfaceHandle(g_d3d, h, &d, nullptr, &chain);
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    if (SUCCEEDED(hr)) hr = chain->GetBuffer(0, __uuidof(ID3D11Texture2D), out(&texture));
    if (SUCCEEDED(hr)) hr = g_d3d->CreateRenderTargetView(texture, nullptr, &view);
    if (FAILED(hr)) printf("no surface: %08lx\n", hr), exit(1);
    const float colour[4] = {r, g, b, 1};
    g_context->ClearRenderTargetView(view, colour);
    chain->Present(0, 0);
    return h;
}


static HWND g_host, g_plain, g_other, g_sink;
static HANDLE g_ready;
static CRITICAL_SECTION g_lock;
static char g_told[4000];

static void tell(const char* format, ...) {
    EnterCriticalSection(&g_lock);
    const size_t n = strlen(g_told);
    va_list l;
    va_start(l, format);
    vsnprintf(g_told + n, sizeof g_told - n, format, l);
    va_end(l);
    LeaveCriticalSection(&g_lock);
}
static const char* name(HWND w) { return !w ? "nobody" : w == g_host ? "the window" : w == g_plain ? "its child" : w == g_other ? "the other window" : w == g_sink ? "the sink" : "another"; }

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_MOUSEACTIVATE: tell("  %s: WM_MOUSEACTIVATE of %s, hit %d, message %x\n", name(w), name(reinterpret_cast<HWND>(a)), static_cast<short>(LOWORD(b)), HIWORD(b)); break;
    case 0x24B: tell("  %s: WM_POINTERACTIVATE of %s, hit %d\n", name(w), name(reinterpret_cast<HWND>(b)), HIWORD(a)); break;
    case WM_ACTIVATE: tell("  %s: WM_ACTIVATE %llx, %s\n", name(w), static_cast<unsigned long long>(a), name(reinterpret_cast<HWND>(b))); break;
    case WM_NCACTIVATE: tell("  %s: WM_NCACTIVATE %llx\n", name(w), static_cast<unsigned long long>(a)); break;
    case WM_SETFOCUS: tell("  %s: WM_SETFOCUS from %s\n", name(w), name(reinterpret_cast<HWND>(a))); break;
    case WM_PARENTNOTIFY: tell("  %s: WM_PARENTNOTIFY %llx\n", name(w), static_cast<unsigned long long>(a)); break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: tell("  %s: %x\n", name(w), m); break;
    }
    return DefWindowProcW(w, m, a, b);
}
static LRESULT CALLBACK hook(int code, WPARAM a, LPARAM b) {
    if (code == HCBT_ACTIVATE) tell("  a hook: %s is to be active, by the mouse %d\n", name(reinterpret_cast<HWND>(a)), reinterpret_cast<CBTACTIVATESTRUCT*>(b)->fMouse);
    if (code == HCBT_SETFOCUS) tell("  a hook: %s is to have the focus\n", name(reinterpret_cast<HWND>(a)));
    return CallNextHookEx(nullptr, code, a, b);
}
static unsigned __stdcall sinks(void*) {
    service<BOOL(NTAPI*)()>("NtUserEnableMouseInPointerForThread")();
    g_sink = CreateWindowExW(0, L"sinkclicks", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    SetEvent(g_ready);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        if (m.message < 0x241 || m.message > 0x24F) DispatchMessageW(&m);
    }
    return 0;
}
static HANDLE sink(HWND w) {
    struct Kind { DWORD64 window_or_none[sizeof(void*) == 8 ? 7 : 6]; };
    struct { DWORD64 size; Kind kinds[4]; } d{sizeof d, {}};  // for touch, pens and the others
    for (Kind& k : d.kinds) *reinterpret_cast<DWORD*>(&k) = 2, reinterpret_cast<HWND*>(&k)[1] = w;
    HANDLE h = nullptr;
    printf("a sink: %08lx\n", service<LONG(NTAPI*)(void*, HANDLE*)>("NtCreateCompositionInputSink")(&d, &h));
    return h;
}

static POINT g_want;  // where the mouse was put: nothing is done when somebody else moves it

static bool send(DWORD flags, DWORD data = 0, LONG x = 0, LONG y = 0) {
    POINT at;
    GetCursorPos(&at);
    DWORD whose = 0;
    if (!(flags & MOUSEEVENTF_MOVE)) GetWindowThreadProcessId(WindowFromPoint(at), &whose);
    if (labs(at.x - g_want.x) + labs(at.y - g_want.y) > 2 || (!(flags & (MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP | MOUSEEVENTF_RIGHTUP | MOUSEEVENTF_MIDDLEUP | MOUSEEVENTF_XUP)) && whose != GetCurrentProcessId())) return printf("somebody else has the mouse\n"), exit(1), false;
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags, i.mi.mouseData = data, i.mi.dx = x, i.mi.dy = y;
    return SendInput(1, &i, sizeof i) == 1;
}

static void go(POINT p) {
    const int l = GetSystemMetrics(SM_XVIRTUALSCREEN), t = GetSystemMetrics(SM_YVIRTUALSCREEN), w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    send(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0, static_cast<LONG>(((p.x - l) * 65536LL + 32768) / w), static_cast<LONG>(((p.y - t) * 65536LL + 32768) / h));
    g_want = p;
}


static void told(const char* step) {
    for (const DWORD end = GetTickCount() + 120; static_cast<int>(end - GetTickCount()) > 0; Sleep(2))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    EnterCriticalSection(&g_lock);
    printf("%s: %s is active, %s has the focus\n%s", step, name(GetForegroundWindow()), name(GetFocus()), g_told);
    g_told[0] = 0;
    LeaveCriticalSection(&g_lock);
}
static void click(const char* step, HWND w, int x, int y, DWORD down = MOUSEEVENTF_LEFTDOWN, DWORD up = MOUSEEVENTF_LEFTUP) {
    POINT p{x, y};
    ClientToScreen(w, &p);
    go(p);
    for (const DWORD end = GetTickCount() + 60; static_cast<int>(end - GetTickCount()) > 0; Sleep(2))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    send(down), Sleep(20), send(up), told(step);
}
int main() {
    InitializeCriticalSection(&g_lock);
    g_ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    IDXGIFactory2* factory = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), out(&factory));
    if (SUCCEEDED(hr)) hr = factory->QueryInterface(__uuidof(IDXGIFactoryMedia), out(&g_factory));
    if (FAILED(hr)) return printf("no Direct3D: %08lx\n", hr), 1;
    WNDCLASSW c{};
    c.lpfnWndProc = proc, c.lpszClassName = L"sinkclicks", c.hCursor = LoadCursor(nullptr, IDC_ARROW), c.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassW(&c);
    g_host = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 120, 120, 320, 240, nullptr, nullptr, nullptr, nullptr);
    g_plain = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, c.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 320, 240, g_host, nullptr, nullptr, nullptr);
    g_other = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP, 460, 120, 100, 100, nullptr, nullptr, nullptr, nullptr);
    _beginthreadex(nullptr, 0, sinks, nullptr, 0, nullptr);
    WaitForSingleObject(g_ready, INFINITE);
    ShowWindow(g_host, SW_SHOW), ShowWindow(g_other, SW_SHOW);
    HANDLE target = nullptr;
    service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(g_plain, TRUE, &target);
    Channel ch;
    ch.open(1, target, kVisual, 0), ch.visual(2), ch.refer(1, kRoot, 2);
    ch.visual(3), ch.child(2, 3), ch.number(3, kLeft, 20), ch.number(3, kTop, 20), ch.surface(10, surface(1, 0, 0)), ch.refer(3, kContent, 10);
    const HANDLE of = sink(g_sink);
    ch.sink(3, of), ch.commit();
    Sleep(300);
    SetWindowsHookExW(WH_CBT, hook, nullptr, GetCurrentThreadId());
    POINT home;
    GetCursorPos(&home);
    g_want = home;
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    g_told[0] = 0;
    click("the other window", g_other, 50, 50);
    click("what the sink takes", g_plain, 60, 60);
    click("the other window", g_other, 50, 50);
    click("the window beside that", g_plain, 220, 200);
    click("the other window", g_other, 50, 50);
    click("the sink, the right button", g_plain, 60, 60, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP);
    click("the other window, the right button", g_other, 50, 50, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP);
    click("the sink, the middle button", g_plain, 60, 60, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP);
    SetFocus(g_plain), told("the child has the focus");
    click("the other window", g_other, 50, 50);
    click("the sink", g_plain, 60, 60);
    SetWindowLongW(g_host, GWL_EXSTYLE, GetWindowLongW(g_host, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    click("the other window", g_other, 50, 50), click("the sink of a window that does not want it", g_plain, 60, 60);
    go(home);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
