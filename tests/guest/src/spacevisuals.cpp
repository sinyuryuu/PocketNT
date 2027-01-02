// Visuals of Windows.UI.Composition in three dimensions, as the animations of WinUI have them: turned around any axis, with a matrix of their
// own or one of a parent that gives the depth, one in the other, and seen from behind. mingw has no header for this, so a method is called
// by its place in the interface.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <initguid.h>
#include <windows.h>

#include <inspectable.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>

struct Size {
    float x, y;
};
struct Place {
    float x, y, z;
};
struct Turn {
    float x, y, z, w;
};
struct Matrix {
    float f[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};
struct Colour {
    BYTE a, r, g, b;
};

static const GUID kCompositor{0xB403CA50, 0x7F8C, 0x4E83, {0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8}};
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

static HWND g_window;
static void *g_compositor, *g_all;

// A visual: a box of one colour, or nothing but what is in it.
struct Visual {
    void *v, *u, *in;
    Visual(void* where, float x, float y, float w, float h, int colour = -1) {
        void* b = nullptr;
        call(g_compositor, colour < 0 ? 9 : 22, &v);
        if (colour >= 0) call(g_compositor, 8, Colour{255, BYTE(colour >> 16), BYTE(colour >> 8), BYTE(colour)}, &b), call(v, 7, as(b, kBrush));
        u = as(v, kVisual), call(as(v, kContainer), 6, &in);
        call(u, 36, Size{w, h}), offset(x, y, 0), call(where, 9, u);
    }
    void behind(int mode) { call(u, 9, mode); }  // 1: seen, 2: not
    void centre(float x, float y, float z) { call(u, 13, Place{x, y, z}); }
    void offset(float x, float y, float z) { call(u, 21, Place{x, y, z}); }
    void opacity(float o) { call(u, 23, o); }
    void orientation(float x, float y, float z, float w) { call(u, 25, Turn{x, y, z, w}); }
    void turn(float degrees) { call(u, 30, degrees); }
    void axis(float x, float y, float z) { call(u, 32, Place{x, y, z}); }
    void scale(float x, float y, float z) { call(u, 34, Place{x, y, z}); }
    void matrix(const Matrix& m) { call(u, 38, m); }
    void clip() {
        void* c = nullptr;
        call(g_compositor, 18, &c), call(u, 15, c);
    }
};
static Matrix depth(float d) {
    Matrix m;
    return m.f[11] = -1 / d, m;
}

// Where it is dark in the window: the box, and from where to where in its first row, the one in the middle and the last one (two pixels from
// the edge). And the colour in its middle, or at a place. The window is asked for its picture, as the screen of a remote desktop is not drawn while nobody looks at it.
static void see(const char* what, int across = -1, int down = 0) {
    for (const DWORD end = GetTickCount() + 150; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), 300, -200, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {}};
    DWORD* px = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
    ReleaseDC(nullptr, screen);
    SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */), GdiFlush();
    auto dark = [&](int x, int y) { return (px[y * 300 + x] >> 8 & 0xFF) < 128; };
    int l = 300, t = 200, r = -1, b = -1;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 300; ++x)
            if (dark(x, y)) l = std::min(l, x), r = std::max(r, x), t = std::min(t, y), b = std::max(b, y);
    printf("%s:", what);
    if (r < 0) printf(" nothing");
    else {
        printf(" %d,%d to %d,%d;", l, t, r, b);
        for (int y : {std::min(t + 2, b), (t + b) / 2, std::max(b - 2, t)}) {
            int from = -1, to = -1;
            for (int x = 0; x < 300; ++x)
                if (dark(x, y)) to = x, from = from < 0 ? x : from;
            printf(" %d-%d", from, to);
        }
        const DWORD p = across < 0 ? px[(t + b) / 2 * 300 + (l + r) / 2] : px[down * 300 + across];
        printf(", %lu,%lu,%lu", ((p >> 16 & 0xFF) + 12) / 30, ((p >> 8 & 0xFF) + 12) / 30, ((p & 0xFF) + 12) / 30);
    }
    printf("\n");
    DeleteDC(dc), DeleteObject(bitmap);
}

static bool start() {
    struct Options {
        DWORD size, thread, apartment;
    };
    const HMODULE base = LoadLibraryW(L"combase");
    auto get = [](HMODULE m, const char* name) { return reinterpret_cast<void*>(GetProcAddress(m, name)); };
    const auto refer = reinterpret_cast<HRESULT (WINAPI*)(const WCHAR*, UINT32, void*, void**)>(get(base, "WindowsCreateStringReference"));
    const auto initialize = reinterpret_cast<HRESULT (WINAPI*)(int)>(get(base, "RoInitialize"));
    const auto activate = reinterpret_cast<HRESULT (WINAPI*)(void*, void**)>(get(base, "RoActivateInstance"));
    const auto queue = reinterpret_cast<HRESULT (WINAPI*)(Options, void**)>(get(LoadLibraryW(L"CoreMessaging"), "CreateDispatcherQueueController"));
    void *header[5], *name = nullptr, *controller = nullptr, *any = nullptr, *target = nullptr, *root = nullptr;
    constexpr WCHAR kName[] = L"Windows.UI.Composition.Compositor";
    refer(kName, ARRAYSIZE(kName) - 1, header, &name);
    HRESULT hr = initialize(0);
    if (SUCCEEDED(hr)) hr = queue({sizeof(Options), 2 /* this thread */, 0}, &controller);
    if (SUCCEEDED(hr)) hr = activate(name, &any);
    if (SUCCEEDED(hr)) hr = call(as(any, kDesktop), 3, g_window, TRUE, &target);
    if (FAILED(hr)) return printf("no compositor: %08lx\n", hr), false;
    g_compositor = as(any, kCompositor);
    call(g_compositor, 9, &root), call(as(root, kVisual2), 11, Size{1, 1}), call(as(target, kTarget), 7, as(root, kVisual)), call(as(root, kContainer), 6, &g_all);
    return true;
}
static void clear() { call(g_all, 12); }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 300, 200, nullptr, nullptr, nullptr, nullptr);
    if (!start()) return 1;
    {
        puts("turned around an axis");
        Visual v(g_all, 60, 40, 100, 60, 0);
        see("as it is");
        v.centre(50, 30, 0), v.axis(0, 1, 0), v.turn(60), see("y by 60");
        v.turn(-60), see("y by -60");
        v.turn(120), see("y by 120");
        v.turn(90), see("y by 90");
        v.axis(1, 0, 0), v.turn(60), see("x by 60");
        v.axis(1, 1, 0), v.turn(50), see("x and y by 50");
        v.axis(10, 10, 0), see("the same, longer");
        v.axis(1, 2, 3), v.turn(60), see("all by 60");
        v.axis(0, 0, 2), v.turn(30), see("z by 30");
        v.axis(0, 0, 0), see("around nothing");
        v.turn(0), see("not turned around nothing");
        v.axis(0, 1, 0), v.turn(60), v.centre(0, 0, 0), see("y by 60 around its edge");
        v.centre(50, 30, 40), see("y by 60 around a point behind it");
        v.centre(50, 30, 0), v.scale(.5f, 1, 3), see("made smaller before");
        v.centre(50, 30, 40), see("and the centre behind it");
        v.centre(50, 30, 0), v.scale(1, 1, 1), v.turn(0), v.orientation(0, .5f, 0, std::sqrt(.75f)), see("orientation, y by 60");
        v.orientation(0, 1, 0, std::sqrt(3.f)), see("the same, longer");
        v.axis(1, 0, 0), v.turn(35), see("x by 35 and the orientation");
        v.turn(0), v.orientation(0, 0, 0, 0), see("no orientation");
        v.orientation(0, 0, 0, 1), v.turn(0), v.offset(60, 40, 200), see("nearer, and no depth");
    }
    clear();
    {
        puts("the depth is its own");
        Visual v(g_all, 60, 40, 100, 60, 0);
        v.matrix(depth(200)), see("alone");
        v.axis(0, 1, 0), v.turn(60), see("y by 60");
        v.centre(50, 30, 0), see("y by 60 around its middle");
        v.turn(0), v.offset(60, 40, 50), see("nearer");
        Matrix m;
        m.f[14] = 50, m.f[11] = -1 / 200.f, v.offset(60, 40, 0), v.matrix(m), see("moved and deep");
        m = Matrix{}, m.f[3] = .005f, v.matrix(m), see("slanted in x");
        v.centre(0, 0, 0), see("  around its corner");
        m = Matrix{}, m.f[15] = 2, v.matrix(m), see("halved by the last number");
        m = Matrix{}, m.f[2] = 1, m.f[8] = .5f, v.matrix(m), see("only x and z mixed");
        m = Matrix{}, m.f[0] = 0, m.f[2] = -1, m.f[8] = 1, m.f[10] = 0, v.matrix(m), v.axis(0, 1, 0), v.turn(-90), see("turned by 90 twice");
        v.turn(90), see("  and back");
    }
    clear();
    {
        puts("the depth is the parent's");
        Visual p(g_all, 50, 20, 200, 150), v(p.in, 50, 40, 100, 60, 0);
        p.matrix(depth(200)), see("alone");
        v.offset(50, 40, 50), see("nearer");
        v.offset(50, 40, -100), see("farther");
        v.offset(50, 40, 199), see("almost at the eye");
        v.offset(50, 40, 250), see("behind the eye");
        v.offset(50, 40, 0), v.centre(50, 30, 0), v.axis(0, 1, 0), v.turn(60), see("y by 60");
        v.axis(1, 0, 0), see("x by 60");
        v.turn(80), v.centre(50, 0, 0), v.offset(50, 40, 150), see("in part behind the eye");
        v.offset(50, 40, 0), v.centre(50, 30, 0), v.axis(0, 1, 0), v.turn(60), p.centre(100, 75, 0), see("the parent's centre");
        v.turn(45), p.opacity(.8f), see("the parent is a little transparent");
        p.opacity(1), p.clip(), see("the parent is clipped");
        p.turn(65), see("the parent is turned, too");
    }
    clear();
    {
        puts("one in the other");
        Visual a(g_all, 50, 20, 200, 150), b(a.in, 0, 0, 200, 150), v(b.in, 50, 40, 100, 60, 0);
        a.axis(0, 1, 0), b.axis(0, 1, 0), v.axis(0, 1, 0);
        a.centre(100, 75, 0), b.centre(100, 75, 0), v.centre(50, 30, 0);
        a.turn(90), b.turn(-90), see("by 90 and back");
        a.turn(40), b.turn(20), see("by 40 and 20");
        a.turn(0), b.turn(60), v.turn(-60), see("by 60 and back");
        a.matrix(depth(200)), see("with depth");
        v.turn(0), see("the one in the middle by 60, with depth");
        v.offset(50, 40, 50), see("and nearer");
        b.opacity(.8f), see("the one in the middle is a little transparent");
        b.opacity(1), b.clip(), see("it is clipped");
        b.matrix(depth(300)), see("it is clipped and has depth, too");
    }
    clear();
    {
        puts("from behind");
        Visual a(g_all, 50, 20, 200, 150), v(a.in, 50, 40, 100, 60, 0), k(v.in, 10, 10, 20, 20, 0x0000FF);
        v.centre(50, 30, 0), v.axis(0, 1, 0), v.turn(180), see("seen");
        v.behind(2), see("not seen");
        k.behind(1), see("what is in it is");
        k.behind(0), v.turn(60), see("by 60");
        v.turn(120), see("by 120");
        v.turn(90), see("by 90");
        v.turn(0), v.scale(-1, 1, 1), see("mirrored");
        v.scale(1, 1, 1), a.centre(100, 75, 0), a.axis(0, 1, 0), a.turn(180), see("the parent from behind");
        v.turn(180), see("both");
        a.turn(0), v.turn(0), v.behind(2), v.scale(1, 1, -1), see("turned inside out");
        v.scale(-1, 1, -1), see("  and mirrored");
        v.scale(1, 1, 1), a.centre(0, 0, 0), a.matrix(depth(200)), v.offset(100, 40, 0);
        for (int d : {60, 80, 85, 100, 120, -60, -80, -85, -105, -120}) {
            char what[40];
            sprintf(what, "with depth, by %d", d), v.turn(float(d)), see(what);
        }
        Matrix m;
        m.f[10] = -1, a.matrix(m), v.turn(0), see("the parent's matrix turns the depth");
        m = Matrix{}, m.f[0] = -1, m.f[12] = 200, a.matrix(m), see("the parent's matrix mirrors");
        m = Matrix{}, m.f[10] = -1, a.matrix(Matrix{}), v.matrix(m), see("its own matrix turns the depth");
    }
    clear();
    {
        puts("which one is in front");
        Visual a(g_all, 50, 20, 200, 150), v(a.in, 50, 40, 100, 60, 0x0000FF), w(a.in, 60, 50, 80, 40, 0);
        see("as they are", 150, 90);
        v.offset(50, 40, 100), see("the first one is nearer", 150, 90);
        a.matrix(depth(400)), see("  with depth", 150, 90);
        v.offset(50, 40, 0), w.offset(60, 50, -100), see("the second one is farther", 145, 88);
        w.offset(60, 50, 0), v.centre(50, 30, 0), v.axis(0, 1, 0), v.turn(40);
        see("the first one goes through the second one: on the left", 130, 90);
        see("  on the right", 170, 90);
        a.matrix(Matrix{}), see("  without depth, on the left", 130, 90);
        see("  on the right", 170, 90);
    }
}
