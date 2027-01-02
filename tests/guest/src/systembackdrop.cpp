// What DWM draws behind a window that asks for it (DWMWA_SYSTEMBACKDROP_TYPE): Mica, which is the blurred wallpaper in a nearly flat
// colour, and acrylic, which is what is below the window. Where it is, in which window, and that it is as what is there now. On Windows this
// needs "Transparency effects" in Settings. A colour that is as it was measured there is printed as it was; another one as it is.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000010
#include <windows.h>

#include <dwmapi.h>

#include <algorithm>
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
static const GUID kWallpaper{0x0D8FB190, 0xF122, 0x5B8D, {0x9F, 0xDD, 0x54, 0x3B, 0x0D, 0x8E, 0xB7, 0xF3}};
static const GUID kDesktop{0x29E691FA, 0x4567, 0x4DCA, {0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07}};
static const GUID kTarget{0xA1BEA8BA, 0xD726, 0x4663, {0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6}};
static const GUID kContainer{0x02F6BC74, 0xED20, 0x4773, {0xAF, 0xE6, 0xD4, 0x9B, 0x4A, 0x93, 0xDB, 0x32}};
static const GUID kVisual{0x117E202D, 0xA859, 0x4C89, {0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3}};
static const GUID kVisual2{0x3052B611, 0x56C3, 0x4C3E, {0x8B, 0xF3, 0xF6, 0xE1, 0xAD, 0x47, 0x3F, 0x06}};
static const GUID kBrush{0xAB0D7608, 0x30C0, 0x40E9, {0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46}};

template <typename... A> static HRESULT call(void* object, int place, A... a) {
    return object ? (*static_cast<HRESULT (WINAPI***)(void*, A...)>(object))[place](object, a...) : E_POINTER;
}
static void* as(void* object, const GUID& id) {
    void* p = nullptr;
    if (object) static_cast<IUnknown*>(object)->QueryInterface(id, &p);
    return p;
}
static HRESULT(WINAPI* g_refer)(const WCHAR*, UINT32, void*, void**);
struct Name {
    void *header[5], *text = nullptr;
    Name(const WCHAR* s) { g_refer(s, lstrlenW(s), header, &text); }
    operator void*() const { return text; }
};

static void *g_compositor, *g_any, *g_all;
static bool start(HWND window) {
    struct Options {
        DWORD size, thread, apartment;
    };
    const HMODULE base = LoadLibraryW(L"combase");
    auto get = [](HMODULE m, const char* name) { return reinterpret_cast<void*>(GetProcAddress(m, name)); };
    g_refer = reinterpret_cast<decltype(g_refer)>(get(base, "WindowsCreateStringReference"));
    const auto initialize = reinterpret_cast<HRESULT (WINAPI*)(int)>(get(base, "RoInitialize"));
    const auto activate = reinterpret_cast<HRESULT (WINAPI*)(void*, void**)>(get(base, "RoActivateInstance"));
    const auto queue = reinterpret_cast<HRESULT (WINAPI*)(Options, void**)>(get(LoadLibraryW(L"CoreMessaging"), "CreateDispatcherQueueController"));
    void *controller = nullptr, *target = nullptr, *root = nullptr;
    HRESULT hr = initialize(0);
    if (SUCCEEDED(hr)) hr = queue({sizeof(Options), 2 /* this thread */, 0}, &controller);
    if (SUCCEEDED(hr)) hr = activate(Name(L"Windows.UI.Composition.Compositor"), &g_any);
    if (SUCCEEDED(hr)) hr = call(as(g_any, kDesktop), 3, window, TRUE, &target);
    if (FAILED(hr)) return printf("no compositor: %08lx\n", hr), false;
    g_compositor = as(g_any, kCompositor);
    call(g_compositor, 9, &root), call(as(root, kVisual2), 11, Size{1, 1}), call(as(target, kTarget), 7, as(root, kVisual));
    call(as(root, kContainer), 6, &g_all);
    return true;
}


constexpr int kLeft = 60, kTop = 60, kWide = 700, kHigh = 460;  // the window below; the other one is 40 further right and 30 down in it
constexpr int kAll = WS_EX_TOPMOST | WS_EX_NOACTIVATE;
constexpr DWORD kFramed = WS_OVERLAPPEDWINDOW;
static const MARGINS kEvery{-1, -1, -1, -1}, kNone{}, kTop60{0, 0, 60, 0};
static HWND g_low;
static COLORREF g_one = RGB(255, 0, 0), g_two = RGB(0, 0, 255);
static int g_edge = 350;
static bool g_caption = false;  // the program leaves the caption to Windows

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const bool low = h == g_low || GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCALCSIZE && w && !low && !g_caption) return 0;
    if (m == WM_ERASEBKGND) return 1;
    if (m != WM_PAINT) return DefWindowProcW(h, m, w, l);
    PAINTSTRUCT p;
    HDC dc = BeginPaint(h, &p);
    RECT a, b;
    GetClientRect(h, &a), b = a, a.right = b.left = low ? g_edge : a.right;
    HBRUSH x = CreateSolidBrush(low ? g_one : 0), y = CreateSolidBrush(low ? g_two : 0);
    FillRect(dc, &a, x), FillRect(dc, &b, y), DeleteObject(x), DeleteObject(y);
    return EndPaint(h, &p), 0;
}
static void wait(int ms) {
    for (const DWORD end = GetTickCount() + ms; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    DwmFlush();
}
static COLORREF at(int x, int y) {
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 1, 1);
    SelectObject(dc, bitmap);
    BitBlt(dc, 0, 0, 1, 1, screen, kLeft + x, kTop + y, SRCCOPY | CAPTUREBLT);
    const COLORREF c = GetPixel(dc, 0, 0);
    DeleteDC(dc), DeleteObject(bitmap), ReleaseDC(nullptr, screen);
    return c;
}
static int of(COLORREF c, int i) { return static_cast<int>(c >> i * 8 & 0xFF); }
static COLORREF turned(unsigned c) { return RGB(c >> 16, c >> 8, c); }
static bool near_to(COLORREF a, COLORREF b, int most = 4) {
    for (int i = 0; i < 3; ++i)
        if (abs(of(a, i) - of(b, i)) > most) return false;
    return true;
}
struct Spot {
    int x, y;
    unsigned was;
};
static void see(const char* what, std::initializer_list<Spot> all) {
    wait(450);
    printf("%s:", what);
    for (const Spot& s : all) {
        const COLORREF c = at(s.x, s.y);
        if (near_to(c, turned(s.was))) printf(" %06x", s.was);
        else printf(" %02x%02x%02x(not %06x)", of(c, 0), of(c, 1), of(c, 2), s.was);
    }
    printf("\n");
}
static void under(COLORREF one, COLORREF two, int edge = 350) {
    g_one = one, g_two = two, g_edge = edge;
    InvalidateRect(g_low, nullptr, FALSE), UpdateWindow(g_low);
}
static void set(HWND w, DWORD what, DWORD value) { DwmSetWindowAttribute(w, what, &value, sizeof value); }
static void active(HWND w, bool on) { SendMessageW(w, WM_NCACTIVATE, on, 0); }
static HWND make(DWORD type, bool dark = false, const MARGINS& m = kEvery, DWORD style = kFramed, const WCHAR* title = L"") {
    HWND w = CreateWindowExW(kAll, L"SystemBackdrop", title, style, kLeft + 40, kTop + 30, 620, 400, nullptr, nullptr, nullptr, nullptr);
    set(w, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, dark), DwmExtendFrameIntoClientArea(w, &m), set(w, 38, type);
    return ShowWindow(w, SW_SHOWNOACTIVATE), active(w, true), w;
}
// What Mica makes of a pixel of the blurred wallpaper: this lightness with the hue it has, and as much of that grey.
static COLORREF mica(COLORREF from, float grey, float tint) {
    const float move = grey - (.3f * of(from, 0) + .59f * of(from, 1) + .11f * of(from, 2));
    float least = 999, most = -999, part = 1;
    for (int i = 0; i < 3; ++i) least = std::min(least, of(from, i) + move), most = std::max(most, of(from, i) + move);
    if (least < 0) part = std::min(part, grey / (grey - least));
    if (most > 255) part = std::min(part, (255 - grey) / (most - grey));
    auto one = [&](int i) { return static_cast<BYTE>(grey + (of(from, i) + move - grey) * part * (1 - tint) + .5f); };
    return RGB(one(0), one(1), one(2));
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW k{};
    k.lpfnWndProc = proc, k.lpszClassName = L"SystemBackdrop", k.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&k);
    auto low = [&](int x, int y, int w, int h) {
        HWND n = CreateWindowExW(kAll | WS_EX_TOOLWINDOW, L"SystemBackdrop", L"", WS_POPUP, kLeft + x, kTop + y, w, h, nullptr, nullptr, nullptr, nullptr);
        return SetWindowLongPtrW(n, GWLP_USERDATA, 1), ShowWindow(n, SW_SHOWNOACTIVATE), n;
    };
    g_low = low(0, 0, kWide, kHigh);

    HWND w = make(0);
    for (DWORD type : {0u, 2u, 3u, 4u, 1u, 9u, 0u}) {
        DWORD back = 77;
        if (type) printf("type %lu: %08lx", type, DwmSetWindowAttribute(w, 38, &type, sizeof type));
        const HRESULT hr = DwmGetWindowAttribute(w, 38, &back, sizeof back);
        printf("%s %08lx %lu\n", type ? "," : "at first:", hr, back);
    }
    DestroyWindow(w);

    printf("-- acrylic\n");
    struct { COLORREF below; unsigned light, dark; } plain[] = {{RGB(0, 0, 0), 0x878787, 0x363636}, {RGB(255, 255, 255), 0xe3e3e3, 0x929292},
        {RGB(128, 128, 128), 0xb5b5b5, 0x646464}, {RGB(255, 0, 0), 0xff7b7b, 0xff0707}, {RGB(0, 255, 0), 0x5fff5f, 0x00b700}, {RGB(0, 0, 255), 0x8484ff, 0x2828ff},
        {RGB(255, 255, 0), 0xf4f400, 0x989800}, {RGB(128, 64, 32), 0xd19577, 0x834323}, {RGB(64, 128, 192), 0x8bbae8, 0x2c6cac}};
    for (int dark = 0; dark < 2; ++dark) {
        w = make(3, dark), wait(600);  // it opens slowly
        for (auto& p : plain) under(p.below, p.below), see(dark ? "dark" : "light", {{200, 230, dark ? p.dark : p.light}, {500, 230, dark ? p.dark : p.light}});
        DestroyWindow(w);
    }
    under(RGB(0, 0, 0), RGB(255, 255, 255)), w = make(3);
    see("blurred", {{230, 230, 0x878787}, {302, 230, 0x8c8c8c}, {326, 230, 0x9b9b9b}, {350, 230, 0xb5b5b5}, {374, 230, 0xd0d0d0}, {398, 230, 0xdfdfdf}, {470, 230, 0xe3e3e3}});
    under(RGB(255, 0, 0), RGB(0, 0, 255)), see("another colour", {{200, 230, 0xff7b7b}, {500, 230, 0x8484ff}});
    under(RGB(255, 0, 0), RGB(0, 0, 255), 550), see("another place", {{200, 230, 0xff7b7b}, {400, 230, 0xff7b7b}, {640, 230, 0x8484ff}});
    under(RGB(255, 0, 0), RGB(0, 0, 255), 30), see("only beside it", {{52, 230, 0x8484ff}, {60, 230, 0x8484ff}, {200, 230, 0x8484ff}});
    under(RGB(255, 0, 0), RGB(0, 0, 255), 350);
    HWND top = low(150, 10, 200, 320);  // not all of it is below the other one
    SetWindowPos(top, w, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE), g_edge = 0, InvalidateRect(top, nullptr, FALSE), UpdateWindow(top);
    see("one between them", {{250, 230, 0x8484ff}, {560, 230, 0x8484ff}}), argc > 1 ? SetWindowPos(top, nullptr, kLeft + 150, kTop + 130, 200, 200, SWP_NOZORDER | SWP_NOACTIVATE), see("all of it is below", {{250, 230, 0x8484ff}}) : void();
    DestroyWindow(top), g_edge = 350, see("gone", {{200, 230, 0xff7b7b}, {560, 230, 0x8484ff}});
    SetWindowPos(w, nullptr, kLeft - 300, kTop + 30, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE), see("moved", {{100, 230, 0xff7b7b}, {200, 230, 0xff7b7b}});
    DestroyWindow(w);

    printf("-- which windows, and where: the caption, 50 below the top, in the middle\n");
    under(RGB(255, 0, 0), RGB(255, 0, 0));
    struct { const char* what; DWORD style; const MARGINS* m; bool caption; unsigned on[3], off[3]; } kinds[] = {
        {"its caption", kFramed, &kNone, true, {0xff7b7b, 0, 0}, {0xd3d3d3, 0, 0}}, {"caption and all of it", kFramed, &kEvery, true, {0xff7b7b, 0xff7b7b, 0xff7b7b}, {0xd3d3d3, 0xd3d3d3, 0xd3d3d3}},
        {"a caption of its own", kFramed, &kTop60, false, {0xff7b7b, 0xff7b7b, 0}, {0xd3d3d3, 0xd3d3d3, 0}},
        {"no frame", WS_POPUP, &kEvery, false, {0xd3d3d3, 0xd3d3d3, 0xd3d3d3}, {0xd3d3d3, 0xd3d3d3, 0xd3d3d3}},
        {"only a border", WS_POPUP | WS_THICKFRAME, &kEvery, false, {0xff7b7b, 0xff7b7b, 0xff7b7b}, {0xd3d3d3, 0xd3d3d3, 0xd3d3d3}}};
    for (auto& o : kinds) {
        g_caption = o.caption, w = make(3, false, *o.m, o.style);
        see(o.what, {{300, 42, o.on[0]}, {300, 75, o.on[1]}, {300, 300, o.on[2]}});
        active(w, false), see("  not active", {{300, 42, o.off[0]}, {300, 75, o.off[1]}, {300, 300, o.off[2]}}), DestroyWindow(w);
    }
    g_caption = true, w = make(3, false, kNone, kFramed, L"MMMMMMMMMMMMMMMM"), wait(450);
    int dark_ones = 0;
    for (int x = 70; x < 200; ++x) dark_ones += of(at(x, 46), 0) < 128;
    printf("there is a title: %d\n", dark_ones > 20), DestroyWindow(w), g_caption = false;
    w = make(1), see("none", {{300, 75, 0xffffff}, {300, 300, 0xffffff}}), set(w, 38, 3), see("asked for later", {{300, 75, 0xff7b7b}, {300, 300, 0xff7b7b}});
    DwmExtendFrameIntoClientArea(w, &kNone), see("the frame taken back", {{300, 300, 0}}), DestroyWindow(w);

    printf("-- Mica\n");
    std::vector<COLORREF> wall;
    const POINT places[] = {{60, 60}, {340, 60}, {640, 60}, {60, 400}, {340, 400}, {640, 400}};
    w = CreateWindowExW(kAll | WS_EX_TOOLWINDOW, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, kLeft + 40, kTop + 30, 620, 400, nullptr, nullptr, nullptr, nullptr);
    if (!start(w)) return 1;
    void *brush = nullptr, *visual = nullptr;
    call(as(g_any, kWallpaper), 6, &brush), call(g_compositor, 22, &visual), call(visual, 7, as(brush, kBrush));
    call(as(visual, kVisual), 36, Size{620, 400}), call(g_all, 9, as(visual, kVisual)), wait(700);
    for (const POINT& p : places) wall.push_back(at(p.x, p.y));
    DestroyWindow(w);
    struct { DWORD type; bool dark; float grey, tint; unsigned off; } micas[] = {{2, false, 0xF3, .5f, 0xf3f3f3}, {2, true, 0x20, .8f, 0x202020}, {4, false, 0xDA, .5f, 0xe8e8e8}, {4, true, 0x0A, 0, 0x202020}};
    for (auto& o : micas) {
        w = make(o.type, o.dark), wait(500);
        int same = 0;
        for (size_t i = 0; i < wall.size(); ++i) {
            const COLORREF c = at(places[i].x, places[i].y), want = mica(wall[i], o.grey, o.tint);
            same += near_to(c, want);
            if (!near_to(c, want)) printf("%06lx of %06lx, not %06lx\n", c, wall[i], want);
        }
        printf("type %lu%s: %d of 6 as the wallpaper makes it\n", o.type, o.dark ? ", dark" : "", same);
        active(w, false), see("  not active", {{60, 60, o.off}, {340, 400, o.off}}), DestroyWindow(w);
    }
}
