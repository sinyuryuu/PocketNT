// What an input sink of DirectComposition takes of the mouse: what WinUI 3 (Windows App SDK) and CoreWindow hear of it. A visual with a sink has
// the mouse go to the window of the sink, in whatever thread, as pointer messages, and not to the window on the screen. No documented function
// makes one, so this says it to the kernel as dcomp.dll does.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <process.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstdlib>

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

static HWND g_host, g_plain, g_sinks[2];  // the window, what fills it, and the windows of the sinks
static HANDLE g_ready;
static CRITICAL_SECTION g_lock;
static char g_told[2][4000];  // what came in this step: but for the leaving, and the leaving, which has no fixed place among the others

static void tell(bool leaves, const char* format, ...) {
    EnterCriticalSection(&g_lock);
    char* to = g_told[leaves];
    const size_t n = strlen(to);
    va_list l;
    va_start(l, format);
    vsnprintf(to + n, sizeof g_told[0] - n, format, l);
    va_end(l);
    LeaveCriticalSection(&g_lock);
}

static const char* name(HWND w) { return w == g_sinks[0] ? "A" : w == g_sinks[1] ? "B" : w == g_plain ? "the window" : "another"; }

static thread_local bool g_taken;  // a message from the queue is on its way to its window

static POINT corner() {
    POINT p{};
    ClientToScreen(g_plain, &p);
    return p;
}

// Places are against the corner of the window; the number of a message as it is in the headers.
static void pointer(const MSG& m) {
    const POINT o = corner();
    const bool leaves = m.message == WM_POINTERLEAVE;
    tell(leaves, "  %s: %x, %llx", name(m.hwnd), m.message, static_cast<unsigned long long>(m.wParam));
    if (leaves) return tell(true, ", %lld\n", static_cast<long long>(m.lParam));
    POINTER_INFO i{};
    if (!GetPointerInfo(GET_POINTERID_WPARAM(m.wParam), &i)) return tell(false, ", no pointer: %lu\n", GetLastError());
    tell(false, " at %ld,%ld: type %d, flags %x, change %d, keys %lx, data %d, at %ld,%ld, for %s\n", static_cast<short>(LOWORD(m.lParam)) - o.x, static_cast<short>(HIWORD(m.lParam)) - o.y, i.pointerType, i.pointerFlags, i.ButtonChangeType, i.dwKeyStates, i.InputData,
         i.ptPixelLocation.x - o.x, i.ptPixelLocation.y - o.y, name(i.hwndTarget));
    RECT device{}, display{};
    GetPointerDeviceRects(INVALID_HANDLE_VALUE, &device, &display);
    const LONG x = MulDiv(i.ptPixelLocation.x, device.right, display.right), y = MulDiv(i.ptPixelLocation.y, device.bottom, display.bottom);
    if (i.ptHimetricLocation.x != x || i.ptHimetricLocation.y != y) tell(false, "    in himetric %ld,%ld and not %ld,%ld\n", i.ptHimetricLocation.x, i.ptHimetricLocation.y, x, y);
    float t[16] = {};
    const auto transform = reinterpret_cast<BOOL(WINAPI*)(UINT32, UINT32, float*)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerInputTransform")));
    if (!transform(i.pointerId, 1, t)) return tell(false, "    no transform: %lu\n", GetLastError());
    tell(false, "    transform %g %g, %g %g, to %g,%g\n", t[0], t[1], t[4], t[5], t[12] - o.x, t[13] - o.y);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (w == g_plain && m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) tell(false, "  the window: %x, %llx\n", m, static_cast<unsigned long long>(a));
    if (w != g_plain && m == WM_POINTERLEAVE && !g_taken) tell(false, "  %s is called with %x, %llx, %lld\n", name(w), m, static_cast<unsigned long long>(a), static_cast<long long>(b));
    return DefWindowProcW(w, m, a, b);
}

static LRESULT CALLBACK hook(int code, WPARAM a, LPARAM b) {
    const auto m = reinterpret_cast<MSG*>(b);
    if (code >= 0 && ((m->message >= WM_MOUSEFIRST && m->message <= WM_MOUSELAST) || (m->message >= 0x241 && m->message <= 0x24F))) tell(false, "  a hook: %x for %s\n", m->message, name(m->hwnd));
    return CallNextHookEx(nullptr, code, a, b);
}

// The thread of the sinks. The left button's messages go on to DefWindowProc, as those nobody wants do: it makes the older ones of them.
static unsigned __stdcall sinks(void*) {
    service<BOOL(NTAPI*)()>("NtUserEnableMouseInPointerForThread")();
    for (HWND& w : g_sinks) w = CreateWindowExW(0, L"inputsinks", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    SetWindowsHookExW(WH_GETMESSAGE, hook, nullptr, GetCurrentThreadId());
    SetEvent(g_ready);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        if (m.message >= 0x241 && m.message <= 0x24F) pointer(m);
        else if (m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST) tell(false, "  %s: %x, %llx\n", name(m.hwnd), m.message, static_cast<unsigned long long>(m.wParam));
        if (m.message < 0x241 || m.message > 0x24F || m.hwnd == g_sinks[1]) g_taken = true, DispatchMessageW(&m), g_taken = false;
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

// What the step brings
static void told(const char* step) {
    for (const DWORD end = GetTickCount() + 50; static_cast<int>(end - GetTickCount()) > 0; Sleep(2))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    EnterCriticalSection(&g_lock);
    printf("%s\n%s%s", step, g_told[0], g_told[1]);
    g_told[0][0] = g_told[1][0] = 0;
    LeaveCriticalSection(&g_lock);
}

static void move(const char* step, int x, int y) {
    const POINT o = corner();
    go({o.x + x, o.y + y}), told(step);
}

static void button(const char* step, DWORD flags, DWORD data = 0) { send(flags, data), told(step); }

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
    c.lpfnWndProc = proc, c.lpszClassName = L"inputsinks", c.hCursor = LoadCursor(nullptr, IDC_ARROW), c.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassW(&c);
    g_host = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 120, 120, 320, 240, nullptr, nullptr, nullptr, nullptr);
    g_plain = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, c.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 320, 240, g_host, nullptr, nullptr, nullptr);
    ShowWindow(g_host, SW_SHOW);
    _beginthreadex(nullptr, 0, sinks, nullptr, 0, nullptr);
    WaitForSingleObject(g_ready, INFINITE);

    // A has a picture of 100x100 at 30,25, in a visual at 20,20. B is at 150,20 and twice as large, its picture 50x50 of that.
    HANDLE target = nullptr;
    service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(g_plain, TRUE, &target);
    Channel ch;
    ch.open(1, target, kVisual, 0), ch.visual(2), ch.refer(1, kRoot, 2);
    ch.visual(3), ch.child(2, 3), ch.number(3, kLeft, 20), ch.number(3, kTop, 20);
    ch.visual(4), ch.child(3, 4), ch.number(4, kLeft, 10), ch.number(4, kTop, 5), ch.surface(10, surface(1, 0, 0)), ch.refer(4, kContent, 10);
    ch.visual(5), ch.child(2, 5), ch.number(5, kLeft, 150), ch.number(5, kTop, 20);
    ch.visual(6), ch.child(5, 6), ch.surface(11, surface(0, 1, 0)), ch.refer(6, kContent, 11), ch.clip(6, 0, 0, 50, 50);
    const float twice[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    ch.batch[0] = 15, ch.batch[1] = 5, ch.batch[2] = 12, ch.batch[3] = sizeof twice;
    CopyMemory(ch.batch + 4, twice, sizeof twice);
    ch.say(80);
    const HANDLE of[2] = {sink(g_sinks[0]), sink(g_sinks[1])};
    for (int i = 0; i < 2; ++i) {
        printf("on its visual: %08lx\n", ch.sink(i ? 5 : 3, of[i]));
    }
    ch.commit();
    Sleep(300);

    POINT home;
    GetCursorPos(&home);
    g_want = home;
    const POINT o = corner();
    go({o.x + 20, o.y + 200}), Sleep(50);
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    g_told[0][0] = g_told[1][0] = 0;
    move("beside them", 22, 202);
    move("over A", 40, 40);
    button("left down", MOUSEEVENTF_LEFTDOWN), button("right down, too", MOUSEEVENTF_RIGHTDOWN), button("left up", MOUSEEVENTF_LEFTUP), button("right up", MOUSEEVENTF_RIGHTUP);
    button("middle down", MOUSEEVENTF_MIDDLEDOWN), button("middle up", MOUSEEVENTF_MIDDLEUP);
    button("side button down", MOUSEEVENTF_XDOWN, XBUTTON2), button("side button up", MOUSEEVENTF_XUP, XBUTTON2);
    button("wheel", MOUSEEVENTF_WHEEL, static_cast<DWORD>(-120)), button("wheel to the side", MOUSEEVENTF_HWHEEL, 120);
    button("held", MOUSEEVENTF_LEFTDOWN), move("and taken over B", 190, 60), move("and beside them", 22, 202), button("let go there", MOUSEEVENTF_LEFTUP), move("moved on", 24, 204);
    move("over B, which leaves them to DefWindowProc", 190, 60);
    button("left down", MOUSEEVENTF_LEFTDOWN), button("left up", MOUSEEVENTF_LEFTUP), button("wheel", MOUSEEVENTF_WHEEL, 120);
    move("from B to A", 40, 40), move("and to B again", 190, 60), move("and to A", 40, 40);
    // What is not to be hit has the mouse go to what is behind it
    auto unhit = [&](DWORD64 n) { ch.batch[0] = 11, ch.batch[1] = 4, ch.batch[2] = kUnhit, ch.batch[3] = 0, CopyMemory(ch.batch + 4, &n, 8), ch.say(24), ch.commit(), Sleep(100); };
    unhit(1), move("A's picture is not to be hit", 42, 40), unhit(0), move("it is again", 40, 40);
    ch.sink(3, nullptr), ch.commit(), Sleep(100);
    move("A has no sink any more", 42, 42);
    go(home);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
