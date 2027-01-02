// The mouse rests, and another window comes under it or goes: what the windows hear then, and what only when the mouse moves. A window hears of
// the mouse as of a mouse or as of a pointer, or a visual in it has an input sink of DirectComposition, as with WinUI 3, where the list of a
// combo box opens under the mouse. No documented function makes a sink, so this says it to the kernel as dcomp.dll does.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <process.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }
template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

enum : DWORD { kVisual = 180, kSurface = 41 };                  // types of resources
enum : DWORD { kLeft = 1, kTop = 2, kContent = 11, kRoot = 52 };  // what a visual has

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
    LONG refer(DWORD id, DWORD what, DWORD other) { return words(16, id, what, other); }
    LONG child(DWORD id, DWORD other) { return words(20, id, other, 1, 0, 20); }
    LONG number(DWORD id, DWORD what, float v) { return words(12, id, what, *reinterpret_cast<DWORD*>(&v)); }
    LONG open(DWORD id, HANDLE of, DWORD type, DWORD place) { return batch[0] = 3, batch[1] = id, *reinterpret_cast<DWORD64*>(batch + 2) = reinterpret_cast<ULONG_PTR>(of), batch[4] = type, batch[5] = place, say(24); }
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

enum { Plain, Plain2, Other, Pointer, Pointer2, SinkA, SinkB, SinkC, kAll };  // Other: of another thread, so are the pointers' and the sinks'; A and B are of one thread, C of another
static const char* const kNames[] = {"plain", "plain 2", "other", "pointer", "pointer 2", "sink A", "sink B", "sink C"};
static HWND g_shown[kAll], g_hears[kAll];  // the window on the screen, and the one that hears
static HANDLE g_ready;
static CRITICAL_SECTION g_lock;
static char g_told[kAll][400];  // by window: threads have no order among each other
static bool g_left[kAll], g_button;  // WM_MOUSELEAVE, which has no fixed place among the others, nor time once a button was down
static DWORD g_gone[kAll];  // WM_POINTERLEAVE, the same

static LRESULT heard(HWND w, UINT m, WPARAM a) {
    int k = 0;
    while (k < kAll && g_hears[k] != w) ++k;
    if (k == kAll) return 0;
    EnterCriticalSection(&g_lock);
    const size_t n = strlen(g_told[k]);
    if (m == WM_MOUSELEAVE) g_left[k] = !g_button;
    else if (m == WM_POINTERLEAVE) g_gone[k] = HIWORD(a) | 0x10000;
    else if (m >= 0x241) snprintf(g_told[k] + n, sizeof g_told[0] - n, " %x/%x", m, HIWORD(a));
    else snprintf(g_told[k] + n, sizeof g_told[0] - n, " %x", m);
    LeaveCriticalSection(&g_lock);
    return 0;
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_MOUSELEAVE || (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST)) heard(w, m, a);
    if (m >= 0x241 && m <= 0x24F) return heard(w, m, a);
    if (m == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
    }
    return DefWindowProcW(w, m, a, b);
}

static HWND window(HWND parent) { return CreateWindowExW(parent ? 0 : WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"restingpointers", L"", parent ? 0 : WS_POPUP, 150, 150, 120, 120, parent, nullptr, nullptr, nullptr); }

static unsigned __stdcall thread(void* p) {
    const int first = static_cast<int>(reinterpret_cast<INT_PTR>(p));
    if (first != Other) service<BOOL(NTAPI*)()>("NtUserEnableMouseInPointerForThread")();
    for (int k = first; k <= (first == Pointer || first == SinkA ? first + 1 : first); ++k) {
        g_hears[k] = window(first >= SinkA ? HWND_MESSAGE : nullptr);
        if (first < SinkA) g_shown[k] = g_hears[k];
    }
    SetEvent(g_ready);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
    return 0;
}

static HANDLE sink(HWND w) {
    struct Kind { DWORD64 window_or_none[sizeof(void*) == 8 ? 7 : 6]; };
    struct { DWORD64 size; Kind kinds[4]; } d{sizeof d, {}};  // for touch, pens and the others
    for (Kind& k : d.kinds) *reinterpret_cast<DWORD*>(&k) = 2, reinterpret_cast<HWND*>(&k)[1] = w;
    HANDLE h = nullptr;
    if (const LONG s = service<LONG(NTAPI*)(void*, HANDLE*)>("NtCreateCompositionInputSink")(&d, &h)) printf("no sink: %08lx\n", s);
    return h;
}

static POINT g_want;  // where the mouse was put: nothing is done when somebody else moves it

static bool send(DWORD flags, LONG x = 0, LONG y = 0) {
    POINT at;
    GetCursorPos(&at);
    DWORD whose = 0;
    if (flags & MOUSEEVENTF_LEFTDOWN) GetWindowThreadProcessId(WindowFromPoint(at), &whose);
    if (labs(at.x - g_want.x) + labs(at.y - g_want.y) > 2 || ((flags & MOUSEEVENTF_LEFTDOWN) && whose != GetCurrentProcessId())) printf("somebody else has the mouse\n"), fflush(stdout), TerminateProcess(GetCurrentProcess(), 2);
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags, i.mi.dx = x, i.mi.dy = y;
    return SendInput(1, &i, sizeof i) == 1;
}

static void go(POINT p) {
    const int l = GetSystemMetrics(SM_XVIRTUALSCREEN), t = GetSystemMetrics(SM_YVIRTUALSCREEN), w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    send(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, static_cast<LONG>(((p.x - l) * 65536LL + 32768) / w), static_cast<LONG>(((p.y - t) * 65536LL + 32768) / h));
    g_want = p;
}

static void wait(DWORD ms) {
    for (const DWORD end = GetTickCount() + ms; static_cast<int>(end - GetTickCount()) > 0; Sleep(2))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static void told(const char* step) {
    wait(120);
    EnterCriticalSection(&g_lock);
    bool any = false;
    if (step) printf("  %s:", step);
    for (int k = 0; k < kAll; ++k) {
        if (step && (g_told[k][0] || g_left[k] || g_gone[k])) {
            printf("%s %s%s", any ? ";" : "", kNames[k], g_told[k]), any = true;
            if (g_left[k]) printf(" left");
            if (g_gone[k]) printf(" %x/%lx", WM_POINTERLEAVE, g_gone[k] & 0xFFFF);
        }
        g_told[k][0] = 0, g_left[k] = false, g_gone[k] = 0;
    }
    if (step) printf("%s\n", any ? "" : " nothing");
    LeaveCriticalSection(&g_lock);
}

static void show(int k, bool on) { SetWindowPos(g_shown[k], HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | (on ? SWP_SHOWWINDOW : SWP_HIDEWINDOW)); }
static void move(int x) { go({200 + x, 200}); }

static void pair(int below, int above, bool click = false) {
    printf("%s, and %s over it%s\n", kNames[below], kNames[above], click ? " after a click" : "");
    show(below, true), wait(60), move(0), wait(30), move(1), told(nullptr);
    if (click) send(MOUSEEVENTF_LEFTDOWN), wait(30), send(MOUSEEVENTF_LEFTUP), wait(20);
    if (click) told("clicked");
    show(above, true), told("it opens");
    move(2), told("moved");
    show(above, false), told("it closes");
    move(3), told("moved");
    show(below, false), go({400, 200}), told(nullptr);
}

static void held(int below, int above) {  // a button is down meanwhile
    printf("%s, held, and %s over it\n", kNames[below], kNames[above]);
    show(below, true), wait(60), move(0), wait(30), move(1), told(nullptr);
    g_button = true, send(MOUSEEVENTF_LEFTDOWN), told("down");
    show(above, true), told("it opens");
    move(2), told("moved");
    send(MOUSEEVENTF_LEFTUP), told("let go");
    move(3), told("moved");
    show(above, false), show(below, false), go({400, 200}), told(nullptr), g_button = false;
}

static void put(int from, int to) {  // a program puts the mouse from one window over to another beside it
    printf("%s, and put over %s\n", kNames[from], kNames[to]);
    SetWindowPos(g_shown[to], nullptr, 150, 290, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    show(from, true), show(to, true), wait(60), move(0), wait(30), move(1), told(nullptr);
    SetCursorPos(200, 340), g_want = {200, 340}, told("put there");
    go({201, 340}), told("moved");
    SetCursorPos(200, 200), g_want = {200, 200}, told("put back");
    SetCursorPos(203, 200), g_want = {203, 200}, told("put a little further");
    show(to, false), show(from, false), go({400, 200}), told(nullptr);
    SetWindowPos(g_shown[to], nullptr, 150, 150, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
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
    c.lpfnWndProc = proc, c.lpszClassName = L"restingpointers", c.hCursor = LoadCursor(nullptr, IDC_ARROW), c.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassW(&c);
    for (int k : {Plain, Plain2}) g_shown[k] = g_hears[k] = window(nullptr);
    for (INT_PTR first : {Other, Pointer, SinkA, SinkC}) _beginthreadex(nullptr, 0, thread, reinterpret_cast<void*>(first), 0, nullptr), WaitForSingleObject(g_ready, INFINITE);
    Channel ch;
    for (int k = SinkA; k < kAll; ++k) {
        g_shown[k] = window(nullptr);
        HANDLE target = nullptr;
        service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(g_shown[k], TRUE, &target);
        const DWORD id = 10 * (k - SinkA);
        ch.open(id + 1, target, kVisual, 0), ch.visual(id + 2), ch.refer(id + 1, kRoot, id + 2), ch.surface(id + 3, surface(k == SinkA, k == SinkB, k == SinkC)), ch.refer(id + 2, kContent, id + 3), ch.sink(id + 2, sink(g_hears[k]));
    }
    ch.commit();
    Sleep(200);
    POINT home;
    GetCursorPos(&home);
    g_want = home;
    go({400, 200}), told(nullptr);
    pair(Plain, Plain2), pair(Plain, Other), pair(Plain, Pointer), pair(Plain, SinkA);
    pair(Pointer, Plain), pair(Pointer, Pointer2), pair(Pointer, SinkA);
    pair(SinkA, Plain), pair(SinkA, Pointer), pair(SinkA, SinkB), pair(SinkA, SinkC);
    pair(Pointer, Pointer2, true), pair(SinkA, SinkB, true), pair(SinkA, SinkC, true);
    held(Plain, Plain2), held(Pointer, Pointer2), held(Pointer, Plain), held(SinkA, Plain), held(SinkA, SinkB), held(SinkA, SinkC);
    put(Plain, Plain2), put(Plain, SinkA), put(Pointer, Pointer2), put(Pointer, SinkA), put(SinkA, Plain), put(SinkA, Pointer), put(SinkA, SinkB), put(SinkA, SinkC);
    go(home);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
