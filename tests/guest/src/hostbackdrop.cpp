// What a window shows of what is behind it: the brush for acrylic (CreateHostBackdropBrush), which a window has to ask for, the
// one for Mica (the blurred wallpaper), effects of them, and that they are as what is there now: another program's window is below this
// one, changes, and has another one above it. On Windows this needs "Transparency effects" in Settings. mingw has no header for this, so a method is
// called by its place in the interface.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000010
#include <initguid.h>
#include <windows.h>

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d2d1effects_2.h>
#include <dwmapi.h>
#include <inspectable.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

struct Size {
    float x, y;
};
struct Place {
    float x, y, z;
};

static const GUID kCompositor{0xB403CA50, 0x7F8C, 0x4E83, {0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8}};
static const GUID kCompositor2{0x735081DC, 0x5E24, 0x45DA, {0xA3, 0x8F, 0xE3, 0x2C, 0xC3, 0x49, 0xA9, 0xA0}};
static const GUID kCompositor3{0xC9DD8EF0, 0x6EB1, 0x4E3C, {0xA6, 0x58, 0x67, 0x5D, 0x9C, 0x64, 0xD4, 0xAB}};
static const GUID kWallpaper{0x0D8FB190, 0xF122, 0x5B8D, {0x9F, 0xDD, 0x54, 0x3B, 0x0D, 0x8E, 0xB7, 0xF3}};
static const GUID kDesktop{0x29E691FA, 0x4567, 0x4DCA, {0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07}};
static const GUID kTarget{0xA1BEA8BA, 0xD726, 0x4663, {0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6}};
static const GUID kContainer{0x02F6BC74, 0xED20, 0x4773, {0xAF, 0xE6, 0xD4, 0x9B, 0x4A, 0x93, 0xDB, 0x32}};
static const GUID kVisual{0x117E202D, 0xA859, 0x4C89, {0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3}};
static const GUID kVisual2{0x3052B611, 0x56C3, 0x4C3E, {0x8B, 0xF3, 0xF6, 0xE1, 0xAD, 0x47, 0x3F, 0x06}};
static const GUID kBrush{0xAB0D7608, 0x30C0, 0x40E9, {0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46}};
static const GUID kEffect{0xCB51C0CE, 0x8FE6, 0x4636, {0xB2, 0x02, 0x86, 0x1F, 0xAA, 0x07, 0xD8, 0xF3}};
static const GUID kSource{0x2D8F9DDC, 0x4339, 0x4EB9, {0x92, 0x16, 0xF9, 0xDE, 0xB7, 0x56, 0x58, 0xA2}};
static const GUID kEffectD2D{0x2FC57384, 0xA068, 0x44D7, {0xA3, 0x31, 0x30, 0x98, 0x2F, 0xCF, 0x71, 0x77}};
static const GUID kParameters{0xB3D9F276, 0xABA3, 0x4724, {0xAC, 0xF3, 0xD0, 0x39, 0x74, 0x64, 0xDB, 0x1C}};
static const GUID kValues{0x629BDBC8, 0xD932, 0x4FF4, {0x96, 0xB9, 0x8D, 0x96, 0xC5, 0xC1, 0xE8, 0x58}};

template <typename... A> static HRESULT call(void* object, int place, A... a) {
    return object ? (*static_cast<HRESULT (WINAPI***)(void*, A...)>(object))[place](object, a...) : E_POINTER;
}
static void* as(void* object, const GUID& id) {
    void* p = nullptr;
    if (object) static_cast<IUnknown*>(object)->QueryInterface(id, &p);
    return p;
}
static HRESULT(WINAPI* g_refer)(const WCHAR*, UINT32, void*, void**);
static HRESULT(WINAPI* g_string)(const WCHAR*, UINT32, void**);
struct Name {
    void *header[5], *text = nullptr;
    Name(const WCHAR* s) { g_refer(s, lstrlenW(s), header, &text); }
    operator void*() const { return text; }
};

static HWND g_window, g_low;
static void *g_compositor, *g_any, *g_all, *g_values, *g_parameters;

// What the objects of this program have in common. They stay until its end.
template <typename T> struct Own : T {
    ULONG WINAPI AddRef() override { return 2; }
    ULONG WINAPI Release() override { return 1; }
};
struct Inspectable : Own<IInspectable> {
    HRESULT WINAPI GetIids(ULONG* n, IID** ids) override { return *n = 0, *ids = nullptr, S_OK; }
    HRESULT WINAPI GetRuntimeClassName(HSTRING* s) override { return *s = nullptr, S_OK; }
    HRESULT WINAPI GetTrustLevel(TrustLevel* l) override { return *l = BaseTrust, S_OK; }
};
// An effect of Direct2D with its properties in their order and what goes into it.
struct Effect : Inspectable {
    struct D2D : Own<IUnknown> {
        Effect* of;
        HRESULT WINAPI QueryInterface(REFIID id, void** p) override { return of->QueryInterface(id, p); }
        virtual HRESULT WINAPI GetEffectId(GUID* id) { return *id = of->id, S_OK; }
        virtual HRESULT WINAPI GetNamedPropertyMapping(const WCHAR*, UINT*, int*) { return E_INVALIDARG; }
        virtual HRESULT WINAPI GetPropertyCount(UINT* n) { return *n = UINT(of->values.size()), S_OK; }
        virtual HRESULT WINAPI GetProperty(UINT i, void** p) { return of->give(of->values, i, p); }
        virtual HRESULT WINAPI GetSource(UINT i, void** p) { return of->give(of->from, i, p); }
        virtual HRESULT WINAPI GetSourceCount(UINT* n) { return *n = UINT(of->from.size()), S_OK; }
    } d2d;
    GUID id;
    std::vector<void*> values, from;
    Effect(const GUID& id, std::vector<void*> values, std::vector<void*> from) : id(id), values(values), from(from) { d2d.of = this; }
    static HRESULT give(const std::vector<void*>& all, UINT i, void** p) {
        if (i >= all.size()) return E_BOUNDS;
        return *p = all[i], static_cast<IUnknown*>(all[i])->AddRef(), S_OK;
    }
    HRESULT WINAPI QueryInterface(REFIID i, void** p) override {
        const bool me = i == __uuidof(IUnknown) || i == __uuidof(IInspectable) || i == __uuidof(IAgileObject) || i == kEffect || i == kSource;
        *p = i == kEffectD2D ? static_cast<void*>(&d2d) : me ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    virtual HRESULT WINAPI get_Name(void** p) { return g_string(L"", 0, p); }
    virtual HRESULT WINAPI put_Name(void*) { return S_OK; }
};

constexpr int kLeft = 60, kTop = 60, kWide = 700, kHigh = 500;  // the window below

static COLORREF at(int x, int y) {
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 1, 1);
    SelectObject(dc, bitmap);
    BitBlt(dc, 0, 0, 1, 1, screen, kLeft + x, kTop + y, SRCCOPY | CAPTUREBLT);
    const COLORREF c = GetPixel(dc, 0, 0);
    DeleteDC(dc), DeleteObject(bitmap), ReleaseDC(nullptr, screen);
    return c;
}
static void wait(int ms = 250) {
    for (const DWORD end = GetTickCount() + ms; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    DwmFlush();
}
// Pixels of the screen, in shades of 30: a blur has its own last bits.
static void see(const char* what, std::initializer_list<int> across, int y = 250) {
    wait();
    printf("%s:", what);
    for (int x : across) {
        const COLORREF p = at(x, y);
        printf("  %d,%d,%d", (GetRValue(p) + 12) / 30, (GetGValue(p) + 12) / 30, (GetBValue(p) + 12) / 30);
    }
    printf("\n");
}

// The window below is of another process: this program with "below". It is in two colours, and WM_APP says where the first one ends and
// which one it is.
static int g_edge = 350;
static COLORREF g_colour = RGB(255, 0, 0);
static LRESULT CALLBACK below(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP) return g_edge = static_cast<int>(w), g_colour = static_cast<COLORREF>(l), InvalidateRect(h, nullptr, FALSE), UpdateWindow(h), 1;
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m != WM_PAINT) return DefWindowProcW(h, m, w, l);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(h, &p);
    const RECT one{0, 0, g_edge, kHigh}, two{g_edge, 0, kWide, kHigh};
    HBRUSH a = CreateSolidBrush(g_colour), b = CreateSolidBrush(RGB(0, 0, 255));
    FillRect(dc, &one, a), FillRect(dc, &two, b), DeleteObject(a), DeleteObject(b);
    return EndPaint(h, &p), 0;
}
static int run_below() {
    WNDCLASSW k{};
    k.lpfnWndProc = below, k.lpszClassName = L"BelowIt", k.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&k);
    CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"BelowIt", L"", WS_POPUP | WS_VISIBLE, kLeft, kTop,
                    kWide, kHigh, nullptr, nullptr, k.hInstance, nullptr);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
    return 0;
}
static void paint(int edge, COLORREF c = RGB(255, 0, 0)) { SendMessageW(g_low, WM_APP, static_cast<WPARAM>(edge), static_cast<LPARAM>(c)); }
static void move(int x, int y, int w, int h) { SetWindowPos(g_window, HWND_TOPMOST, kLeft + x, kTop + y, w, h, SWP_NOACTIVATE); }

static bool start() {
    struct Options {
        DWORD size, thread, apartment;
    };
    const HMODULE base = LoadLibraryW(L"combase");
    auto get = [](HMODULE m, const char* name) { return reinterpret_cast<void*>(GetProcAddress(m, name)); };
    g_refer = reinterpret_cast<decltype(g_refer)>(get(base, "WindowsCreateStringReference"));
    g_string = reinterpret_cast<decltype(g_string)>(get(base, "WindowsCreateString"));
    const auto initialize = reinterpret_cast<HRESULT (WINAPI*)(int)>(get(base, "RoInitialize"));
    const auto activate = reinterpret_cast<HRESULT (WINAPI*)(void*, void**)>(get(base, "RoActivateInstance"));
    const auto factory = reinterpret_cast<HRESULT (WINAPI*)(void*, const GUID&, void**)>(get(base, "RoGetActivationFactory"));
    const auto queue = reinterpret_cast<HRESULT (WINAPI*)(Options, void**)>(get(LoadLibraryW(L"CoreMessaging"), "CreateDispatcherQueueController"));
    void *controller = nullptr, *target = nullptr, *root = nullptr;
    HRESULT hr = initialize(0);
    if (SUCCEEDED(hr)) hr = queue({sizeof(Options), 2 /* this thread */, 0}, &controller);
    if (SUCCEEDED(hr)) hr = activate(Name(L"Windows.UI.Composition.Compositor"), &g_any);
    if (SUCCEEDED(hr)) hr = factory(Name(L"Windows.Foundation.PropertyValue"), kValues, &g_values);
    if (SUCCEEDED(hr)) hr = factory(Name(L"Windows.UI.Composition.CompositionEffectSourceParameter"), kParameters, &g_parameters);
    if (SUCCEEDED(hr)) hr = call(as(g_any, kDesktop), 3, g_window, TRUE, &target);
    if (FAILED(hr)) return printf("no compositor: %08lx\n", hr), false;
    g_compositor = as(g_any, kCompositor);
    call(g_compositor, 9, &root), call(as(root, kVisual2), 11, Size{1, 1}), call(as(target, kTarget), 7, as(root, kVisual));
    call(as(root, kContainer), 6, &g_all);
    return true;
}

// An effect of one brush.
static void* made_of(void* brush, const GUID& id, std::vector<void*> values) {
    void *source = nullptr, *factory = nullptr, *b = nullptr;
    call(g_parameters, 6, static_cast<void*>(Name(L"a")), &source);
    call(g_compositor, 11, static_cast<void*>(new Effect(id, values, {as(source, kSource)})), &factory);
    call(factory, 6, &b), call(b, 7, static_cast<void*>(Name(L"a")), as(brush, kBrush));
    return b;
}

// What programs are told: whether there are effects.
static void supported() {
    void* const there = reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), "NtDCompositionGetFrameStatistics"));
    const auto ask = reinterpret_cast<LONG (WINAPI*)(void*, void*)>(there);
    BYTE first[64]{};
    DWORD second[8]{9, 9, 9, 9, 9, 9, 9, 9};
    if (!ask) return printf("not asked\n"), void();
    const LONG hr = ask(first, second);
    printf("%08lx: %lx %lx, %s, %lu %lu %lu\n", hr, second[0], second[1], second[2] < 2 ? "slow or not" : "?", second[3], second[4], second[5]);
    printf("one only: %08lx, the other: %08lx\n", ask(first, nullptr), ask(nullptr, second));
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1) return run_below();
    WCHAR self[MAX_PATH], line[MAX_PATH + 16];
    GetModuleFileNameW(nullptr, self, MAX_PATH), wsprintfW(line, L"\"%s\" below", self);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION other{};
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &other)) return printf("no other program\n"), 1;
    for (int i = 0; i < 400 && !(g_low = FindWindowW(L"BelowIt", nullptr)); ++i) Sleep(25);

    const int all = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    g_window = CreateWindowExW(all, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 0, 0, 10, 10, nullptr, nullptr, nullptr,
                               nullptr);
    move(150, 100, 400, 300);
    if (!g_low || !start()) return 1;
    supported();

    void *host = nullptr, *visual = nullptr;
    printf("the brush: %08lx\n", call(as(g_any, kCompositor3), 6, &host));
    call(g_compositor, 22, &visual), call(visual, 7, as(host, kBrush));
    void* v = as(visual, kVisual);
    call(v, 36, Size{400, 300}), call(g_all, 9, v);
    see("not asked for", {140, 160, 350, 540, 560});
    const BOOL yes = TRUE, no = FALSE;
    printf("asked for: %08lx\n", DwmSetWindowAttribute(g_window, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &yes, sizeof yes));
    see("blurred", {140, 160, 250, 310, 350, 370, 450, 540, 560});
    call(visual, 7, as(made_of(host, CLSID_D2D1Invert, {}), kBrush)), see("inverted", {140, 160, 310, 350, 370, 540, 560});
    void *ten = nullptr, *one = nullptr, *border = nullptr;
    call(g_values, 14, 10.f, &ten), call(g_values, 11, 1u, &one), call(g_values, 11, 1u, &border);
    call(visual, 7, as(made_of(host, CLSID_D2D1GaussianBlur, {ten, one, border}), kBrush)), see("blurred more", {160, 310, 350, 370, 540});
    call(visual, 7, as(host, kBrush));
    call(v, 23, .5f), see("half of it", {140, 160, 350, 370, 540, 560}), call(v, 23, 1.f);

    // What is beside the window is not in it, nor what is beside the visual.
    paint(145), see("only beside it", {140, 147, 155, 300}), paint(555), see("on the other side", {400, 545, 557});
    paint(170), see("at the edge", {140, 152, 170, 200, 300});
    call(v, 21, Place{50, 50, 0}), call(v, 36, Size{100, 100}), wait();
    paint(220), see("a small visual", {160, 202, 220, 270, 320}, 200), paint(195), see("beside that", {190, 202, 290}, 200);
    call(v, 21, Place{0, 0, 0}), call(v, 36, Size{400, 300}), paint(350), wait();
    call(v, 34, Place{.5f, .5f, 1}), see("a visual half as large", {160, 340, 360}, 150), call(v, 34, Place{1, 1, 1});

    // It is what is there now.
    see("as before", {160, 310, 350, 540});
    move(250, 100, 400, 300), see("moved", {240, 260, 310, 350, 370, 640, 660}), move(150, 100, 400, 300);
    paint(350, RGB(0, 255, 0)), see("another colour", {160, 310, 350, 540});
    paint(450, RGB(0, 255, 0)), see("another place", {160, 350, 410, 450, 540});
    paint(350);
    HWND top = CreateWindowExW(all, L"Static", L"", WS_POPUP | SS_WHITERECT, kLeft + 200, kTop + 200, 100, 100, nullptr, nullptr, nullptr,
                               nullptr);
    SetWindowPos(top, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    see("one above it", {160, 190, 250, 350});
    SetWindowPos(top, g_window, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE), see("below it", {160, 202, 250, 298, 380});
    SetWindowLongW(top, GWL_EXSTYLE, GetWindowLongW(top, GWL_EXSTYLE) | WS_EX_LAYERED), SetLayeredWindowAttributes(top, 0, 128, LWA_ALPHA);
    see("half there", {160, 250, 380}), DestroyWindow(top), see("gone", {160, 250, 350, 540});
    DwmSetWindowAttribute(g_window, 17, &no, sizeof no), see("no longer asked for", {160, 350, 540});

    // The wallpaper: whichever it is, it is opaque and smooth.
    void *wall = nullptr, *name = as(g_any, kWallpaper);
    printf("the wallpaper: %08lx\n", call(name, 6, &wall)), call(visual, 7, as(wall, kBrush)), wait();
    const COLORREF a = at(300, 200), b = at(304, 200);
    auto near_to = [](COLORREF a, COLORREF b) {
        return abs(GetRValue(a) - GetRValue(b)) < 5 && abs(GetGValue(a) - GetGValue(b)) < 5 && abs(GetBValue(a) - GetBValue(b)) < 5;
    };
    paint(350, RGB(0, 255, 0)), wait();
    printf("smooth %d, not what is behind it %d\n", near_to(a, b), near_to(a, at(300, 200)));
    move(160, 100, 400, 300), wait(), printf("it stays where it is %d\n", near_to(a, at(300, 200)));
    PostMessageW(g_low, WM_CLOSE, 0, 0), WaitForSingleObject(other.hProcess, 5000);
}
