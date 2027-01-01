// The effect brushes of Windows.UI.Composition, which acrylic and much else of WinUI are made of: each effect of Direct2D that such a
// brush takes, effects of effects, properties that have a name and are set later, and the brush that is what is behind its visual. mingw
// has no header for this, so a method is called by its place in the interface.
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000010
#include <initguid.h>
#include <windows.h>

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d2d1effects_2.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <inspectable.h>

#include <cstdio>
#include <initializer_list>
#include <vector>

struct Size {
    float x, y;
};
struct Place {
    float x, y, z;
};
struct Colour {
    BYTE a, r, g, b;
};

static const GUID kCompositor{0xB403CA50, 0x7F8C, 0x4E83, {0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8}};
static const GUID kCompositor2{0x735081DC, 0x5E24, 0x45DA, {0xA3, 0x8F, 0xE3, 0x2C, 0xC3, 0x49, 0xA9, 0xA0}};
static const GUID kDesktop{0x29E691FA, 0x4567, 0x4DCA, {0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07}};
static const GUID kGraphics{0x25297D5C, 0x3AD4, 0x4C9C, {0xB5, 0xCF, 0xE3, 0x6A, 0x38, 0x51, 0x23, 0x30}};
static const GUID kTarget{0xA1BEA8BA, 0xD726, 0x4663, {0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6}};
static const GUID kContainer{0x02F6BC74, 0xED20, 0x4773, {0xAF, 0xE6, 0xD4, 0x9B, 0x4A, 0x93, 0xDB, 0x32}};
static const GUID kVisual{0x117E202D, 0xA859, 0x4C89, {0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3}};
static const GUID kVisual2{0x3052B611, 0x56C3, 0x4C3E, {0x8B, 0xF3, 0xF6, 0xE1, 0xAD, 0x47, 0x3F, 0x06}};
static const GUID kBrush{0xAB0D7608, 0x30C0, 0x40E9, {0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46}};
static const GUID kSurfaceBrush{0xAD016D79, 0x1E4C, 0x4C0D, {0x9C, 0x29, 0x83, 0x33, 0x8C, 0x87, 0xC1, 0x62}};
static const GUID kSurface{0x1527540D, 0x42C7, 0x47A6, {0xA4, 0x08, 0x66, 0x8F, 0x79, 0xA9, 0x0D, 0xFB}};
static const GUID kDrawing{0xFD04E6E3, 0xFE0C, 0x4C3C, {0xAB, 0x19, 0xA0, 0x76, 0x01, 0xA5, 0x76, 0xEE}};
static const GUID kObject{0xBCB4AD45, 0x7609, 0x4550, {0x93, 0x4F, 0x16, 0x00, 0x2A, 0x68, 0xFD, 0xED}};
static const GUID kEffect{0xCB51C0CE, 0x8FE6, 0x4636, {0xB2, 0x02, 0x86, 0x1F, 0xAA, 0x07, 0xD8, 0xF3}};
static const GUID kSource{0x2D8F9DDC, 0x4339, 0x4EB9, {0x92, 0x16, 0xF9, 0xDE, 0xB7, 0x56, 0x58, 0xA2}};
static const GUID kEffectD2D{0x2FC57384, 0xA068, 0x44D7, {0xA3, 0x31, 0x30, 0x98, 0x2F, 0xCF, 0x71, 0x77}};
static const GUID kParameters{0xB3D9F276, 0xABA3, 0x4724, {0xAC, 0xF3, 0xD0, 0x39, 0x74, 0x64, 0xDB, 0x1C}};
static const GUID kValues{0x629BDBC8, 0xD932, 0x4FF4, {0x96, 0xB9, 0x8D, 0x96, 0xC5, 0xC1, 0xE8, 0x58}};
static const GUID kSet{0xC9D6D202, 0x5F67, 0x4453, {0x91, 0x17, 0x9E, 0xAD, 0xD4, 0x30, 0xD3, 0xC2}};
static const GUID kNames{0xE2FCC7C1, 0x3BFC, 0x5A0B, {0xB2, 0xB0, 0x72, 0xE7, 0x69, 0xD1, 0xCB, 0x7E}};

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

static HWND g_window;
static ID3D11DeviceContext* g_context;
static void *g_compositor, *g_any, *g_graphics, *g_all, *g_values, *g_parameters;

// The values of an effect's properties.
static void* value(float v) { void* p = nullptr; return call(g_values, 14, v, &p), p; }
static void* value(UINT32 v) { void* p = nullptr; return call(g_values, 11, v, &p), p; }
static void* value(int v) { return value(UINT32(v)); }
static void* value(bool v) { void* p = nullptr; return call(g_values, 17, BYTE(v), &p), p; }
static void* value(std::initializer_list<float> v) { void* p = nullptr; return call(g_values, 33, UINT32(v.size()), v.begin(), &p), p; }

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
// An effect of Direct2D with its properties in their order and what goes into it. Its first property can have the name "p" after its own.
struct Effect : Inspectable {
    struct D2D : Own<IUnknown> {
        Effect* of;
        HRESULT WINAPI QueryInterface(REFIID id, void** p) override { return of->QueryInterface(id, p); }
        virtual HRESULT WINAPI GetEffectId(GUID* id) { return *id = of->id, S_OK; }
        virtual HRESULT WINAPI GetNamedPropertyMapping(const WCHAR*, UINT* i, int* how) { return *i = UINT(of->number), *how = of->how, S_OK; }
        virtual HRESULT WINAPI GetPropertyCount(UINT* n) { return *n = UINT(of->values.size()), S_OK; }
        virtual HRESULT WINAPI GetProperty(UINT i, void** p) { return of->give(of->values, i, p); }
        virtual HRESULT WINAPI GetSource(UINT i, void** p) { return of->give(of->from, i, p); }
        virtual HRESULT WINAPI GetSourceCount(UINT* n) { return *n = UINT(of->from.size()), S_OK; }
    } d2d;
    GUID id;
    std::vector<void*> values, from;
    const WCHAR* name;
    int number, how;
    Effect(const GUID& id, std::vector<void*> values, std::vector<void*> from, const WCHAR* name = L"", int number = 0, int how = 1)
        : id(id), values(values), from(from), name(name), number(number), how(how) {
        d2d.of = this;
    }
    static HRESULT give(const std::vector<void*>& all, UINT i, void** p) {
        if (i >= all.size()) return E_BOUNDS;
        return *p = all[i], static_cast<IUnknown*>(all[i])->AddRef(), S_OK;
    }
    HRESULT WINAPI QueryInterface(REFIID i, void** p) override {
        const bool me = i == __uuidof(IUnknown) || i == __uuidof(IInspectable) || i == __uuidof(IAgileObject) || i == kEffect || i == kSource;
        *p = i == kEffectD2D ? static_cast<void*>(&d2d) : me ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    virtual HRESULT WINAPI get_Name(void** p) { return g_string(name, lstrlenW(name), p); }
    virtual HRESULT WINAPI put_Name(void*) { return S_OK; }
};
// The names of the properties that can be set later.
struct Names : Inspectable {
    std::vector<const WCHAR*> all;
    struct Each : Inspectable {
        const Names* of;
        size_t at = 0;
        HRESULT WINAPI QueryInterface(REFIID, void** p) override { return *p = this, S_OK; }
        virtual HRESULT WINAPI get_Current(void** p) { return g_string(of->all[at], lstrlenW(of->all[at]), p); }
        virtual HRESULT WINAPI get_HasCurrent(BYTE* is) { return *is = at < of->all.size(), S_OK; }
        virtual HRESULT WINAPI MoveNext(BYTE* is) { return ++at, get_HasCurrent(is); }
    };
    HRESULT WINAPI QueryInterface(REFIID i, void** p) override {
        return *p = i == __uuidof(IUnknown) || i == __uuidof(IInspectable) || i == kNames ? this : nullptr, *p ? S_OK : E_NOINTERFACE;
    }
    virtual HRESULT WINAPI First(void** p) {
        auto* e = new Each;
        return e->of = this, *p = e, S_OK;
    }
};
static void* source(const WCHAR* name) {
    void* p = nullptr;
    call(g_parameters, 6, static_cast<void*>(Name(name)), &p);
    return as(p, kSource);
}

// Pixels of the window, in shades of 30: each way to draw has its own last bits. The window is asked for its picture, as the screen of a
// remote desktop is not drawn while nobody looks at it.
static void see(const char* what, std::initializer_list<int> across, int y = 20) {
    for (const DWORD end = GetTickCount() + 150; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 300, 200);
    ReleaseDC(nullptr, screen);
    SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    printf("%s:", what);
    for (int x : across) {
        const COLORREF p = GetPixel(dc, x, y);
        printf("  %d,%d,%d", (GetRValue(p) + 12) / 30, (GetGValue(p) + 12) / 30, (GetBValue(p) + 12) / 30);
    }
    printf("\n");
    DeleteDC(dc), DeleteObject(bitmap);
}

// Brushes: a picture with stripes of 20, one colour, an effect with its sources by name.
static void* picture(std::initializer_list<DWORD> stripes) {
    const int w = static_cast<int>(stripes.size()) * 20;
    std::vector<DWORD> px(size_t(w * 40));
    for (int i = 0; i < w * 40; ++i) px[size_t(i)] = stripes.begin()[i % w / 20];
    void *s = nullptr, *b = nullptr;
    ID3D11Texture2D* texture = nullptr;
    POINT at;
    call(g_graphics, 6, Size{float(w), 40}, int(DXGI_FORMAT_B8G8R8A8_UNORM), 1 /* premultiplied */, &s);
    void* drawing = as(s, kDrawing);
    if (FAILED(call(drawing, 3, static_cast<const RECT*>(nullptr), &__uuidof(ID3D11Texture2D), &texture, &at))) printf("no surface\n"), ExitProcess(1);
    const D3D11_BOX box{UINT(at.x), UINT(at.y), 0, UINT(at.x + w), UINT(at.y + 40), 1};
    g_context->UpdateSubresource(texture, 0, &box, px.data(), UINT(w * 4), 0);
    texture->Release(), call(drawing, 4), call(g_compositor, 24, as(s, kSurface), &b);
    return b;
}
static void* colour(Colour c) { void* b = nullptr; return call(g_compositor, 8, c, &b), b; }
static void* brush(const char* what, Effect* e, std::initializer_list<void*> from, std::initializer_list<const WCHAR*> names = {}) {
    void *factory = nullptr, *b = nullptr;
    auto* n = new Names;
    n->all = names;
    const HRESULT hr = names.size() ? call(g_compositor, 12, static_cast<void*>(e), static_cast<void*>(n), &factory) : call(g_compositor, 11, static_cast<void*>(e), &factory);
    if (FAILED(hr) || FAILED(call(factory, 6, &b))) return printf("%s: no brush, %08lx\n", what, hr), nullptr;
    const WCHAR* name = L"a";
    for (void* k : from) call(b, 7, static_cast<void*>(Name(name)), as(k, kBrush)), name = L"b";
    return b;
}
static void* sprite(void* brush, float x, float y, float w, float h, void* in = g_all) {
    void* v = nullptr;
    call(g_compositor, 22, &v), call(v, 7, as(brush, kBrush));
    void* u = as(v, kVisual);
    call(u, 36, Size{w, h}), call(u, 21, Place{x, y, 0}), call(in, 9, u);
    return v;
}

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
    ID3D11Device* d3d = nullptr;
    HRESULT hr = initialize(0);
    if (SUCCEEDED(hr)) hr = queue({sizeof(Options), 2 /* this thread */, 0}, &controller);
    if (SUCCEEDED(hr)) hr = activate(Name(L"Windows.UI.Composition.Compositor"), &g_any);
    if (SUCCEEDED(hr)) hr = factory(Name(L"Windows.Foundation.PropertyValue"), kValues, &g_values);
    if (SUCCEEDED(hr)) hr = factory(Name(L"Windows.UI.Composition.CompositionEffectSourceParameter"), kParameters, &g_parameters);
    if (SUCCEEDED(hr)) hr = call(as(g_any, kDesktop), 3, g_window, TRUE, &target);
    if (SUCCEEDED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = call(as(g_any, kGraphics), 5, static_cast<IUnknown*>(d3d), &g_graphics);
    if (FAILED(hr)) return printf("no compositor: %08lx\n", hr), false;
    g_compositor = as(g_any, kCompositor);
    call(g_compositor, 9, &root), call(as(root, kVisual2), 11, Size{1, 1}), call(as(target, kTarget), 7, as(root, kVisual)), call(as(root, kContainer), 6, &g_all);
    return true;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 300, 200, nullptr, nullptr, nullptr, nullptr);
    if (!start()) return 1;
    void *a = source(L"a"), *b = source(L"b");

    // Grey, orange, two mixed colours and a half transparent one.
    void* one = picture({0xFF808080, 0xFFFF8000, 0xFF336699, 0xFF66CC33, 0x80804020});
    void* two = picture({0xFF993366, 0x80204080, 0xFFFFFFFF, 0xFF404040, 0xFF00C060});
    void* shown = sprite(one, 0, 0, 100, 40);
    auto effect = [&](const char* what, Effect* e) {
        if (void* k = brush(what, e, {one, two})) call(shown, 7, as(k, kBrush)), see(what, {10, 30, 50, 70, 90});
    };
    see("as it is", {10, 30, 50, 70, 90});
    effect("flood", new Effect(CLSID_D2D1Flood, {value({.2f, .4f, .6f, .5f})}, {}));
    effect("opacity", new Effect(CLSID_D2D1Opacity, {value(.25f)}, {a}));
    effect("saturation", new Effect(CLSID_D2D1Saturation, {value(.3f)}, {a}));
    effect("hue", new Effect(CLSID_D2D1HueRotation, {value(40.f)}, {a}));
    effect("grayscale", new Effect(CLSID_D2D1Grayscale, {}, {a}));
    effect("invert", new Effect(CLSID_D2D1Invert, {}, {a}));
    effect("exposure", new Effect(CLSID_D2D1Exposure, {value(.7f)}, {a}));
    effect("contrast", new Effect(CLSID_D2D1Contrast, {value(.5f), value(true)}, {a}));
    effect("less of it", new Effect(CLSID_D2D1Contrast, {value(-.5f), value(false)}, {a}));
    effect("sepia", new Effect(CLSID_D2D1Sepia, {value(.5f), value(1)}, {a}));
    effect("temperature", new Effect(CLSID_D2D1TemperatureTint, {value(.5f), value(-.3f)}, {a}));
    effect("tint", new Effect(CLSID_D2D1Tint, {value({.5f, 1, .25f, .8f}), value(false)}, {a}));
    effect("luminance", new Effect(CLSID_D2D1LuminanceToAlpha, {}, {a}));
    auto curve = [](float x, float y, float z, bool off) { return std::vector<void*>{value(x), value(y), value(z), value(off)}; };
    auto curves = [](std::initializer_list<std::vector<void*>> all) {
        std::vector<void*> v;
        for (auto& c : all) v.insert(v.end(), c.begin(), c.end());
        return v.push_back(value(false)), v;
    };
    effect("gamma", new Effect(CLSID_D2D1GammaTransfer, curves({curve(1, .5f, 0, false), curve(.8f, 2, .1f, false), curve(1, 1, 0, false), curve(1, 1, 0, true)}), {a}));
    effect("matrix", new Effect(CLSID_D2D1ColorMatrix, {value({0, 0, 1, 0, 0, 1, 0, 0, .5f, 0, 0, 0, 0, 0, 0, 1, .1f, 0, 0, 0}), value(1), value(false)}, {a}));
    effect("crossfade", new Effect(CLSID_D2D1CrossFade, {value(.3f)}, {a, b}));
    effect("mask", new Effect(CLSID_D2D1AlphaMask, {}, {a, b}));
    effect("arithmetic", new Effect(CLSID_D2D1ArithmeticComposite, {value({.3f, .4f, .5f, 0}), value(false)}, {a, b}));
    for (int mode : {0, 1, 6, 9, 12}) {
        char what[32];
        snprintf(what, sizeof what, "composite %d", mode);
        effect(what, new Effect(CLSID_D2D1Composite, {value(mode)}, {a, b}));
    }
    for (int mode : {0, 1, 3, 12, 20, 22, 23}) {
        char what[32];
        snprintf(what, sizeof what, "blend %d", mode);
        effect(what, new Effect(CLSID_D2D1Blend, {value(mode)}, {a, b}));
    }

    // Effects of effects: what is brighter than white in between is not lost.
    auto* brighter = new Effect(CLSID_D2D1Exposure, {value(1.f)}, {a});
    effect("brighter and back", new Effect(CLSID_D2D1Exposure, {value(-1.f)}, {brighter}));
    auto* grey = new Effect(CLSID_D2D1Saturation, {value(0.f)}, {a});
    effect("gray and inverted", new Effect(CLSID_D2D1Invert, {}, {grey}));
    effect("half of each", new Effect(CLSID_D2D1CrossFade, {value(.5f)}, {grey, a}));

    // Places: a picture is blurred up to its edges and no further, goes on around itself, and is turned and moved.
    auto place = [&](const char* what, Effect* e, std::initializer_list<int> across) {
        if (void* k = brush(what, e, {one})) call(shown, 7, as(k, kBrush)), see(what, across);
    };
    call(as(shown, kVisual), 21, Place{20, 0, 0});
    place("blurred", new Effect(CLSID_D2D1GaussianBlur, {value(6.f), value(1), value(1)}, {a}), {17, 21, 34, 40, 46, 78, 84, 119, 123});
    place("moved", new Effect(CLSID_D2D12DAffineTransform, {value(1), value(0), value({1, 0, 0, 1, 30, 0}), value(0.f)}, {a}), {24, 46, 54, 74, 94, 114, 124});
    void* small = picture({0xFFFF8000, 0xFF336699});
    call(as(small, kSurfaceBrush), 11, 0 /* as large as it is */), call(as(shown, kVisual), 36, Size{200, 40});
    for (int mode : {0, 1, 2}) {
        char what[32];
        snprintf(what, sizeof what, "border %d", mode);
        call(shown, 7, as(brush(what, new Effect(CLSID_D2D1Border, {value(mode), value(mode)}, {a}), {small}), kBrush));
        see(what, {30, 50, 70, 90, 110, 130, 150, 170, 190, 210});
    }
    call(as(shown, kVisual), 36, Size{100, 40});

    // Properties with a name.
    auto named = [&](const char* what, Effect* e, std::initializer_list<const WCHAR*> names) {
        void *k = brush(what, e, {one}, names), *p = nullptr;
        call(shown, 7, as(k, kBrush)), see(what, {30, 50, 70, 90, 110}), call(as(k, kObject), 8, &p);
        return as(p, kSet);
    };
    auto* turned = new Effect(CLSID_D2D1HueRotation, {value(0.f)}, {a}, L"h");
    void* set = named("two of them", new Effect(CLSID_D2D1Saturation, {value(1.f)}, {turned}, L"s"), {L"s.p", L"h.p"});
    call(set, 10, static_cast<void*>(Name(L"h.p")), 90.f), see("the hue", {30, 50, 70, 90, 110});
    call(set, 10, static_cast<void*>(Name(L"s.p")), .5f), see("the saturation", {30, 50, 70, 90, 110});
    auto* flood = new Effect(CLSID_D2D1Flood, {value({1, 0, 0, 1})}, {}, L"c", 0, 10 /* a colour */);
    set = named("a colour", new Effect(CLSID_D2D1Composite, {value(0)}, {a, flood}), {L"c.p"});
    call(set, 6, static_cast<void*>(Name(L"c.p")), Colour{128, 0, 255, 0}), see("another one", {30, 50, 70, 90, 110});
    call(g_all, 11, as(shown, kVisual));

    // What is behind the visual: the window's own picture, which is white, and the visuals below.
    void* behind = nullptr;
    call(as(g_any, kCompositor2), 8, &behind);
    auto inverted = [&] { return brush("inverted", new Effect(CLSID_D2D1Invert, {}, {a}), {behind}); };
    void* below = sprite(colour({255, 255, 128, 0}), 20, 0, 40, 40);
    void* above = sprite(behind, 40, 0, 60, 40);
    see("behind", {30, 50, 80, 110});
    call(above, 7, as(inverted(), kBrush)), see("inverted", {30, 50, 80, 110});
    call(as(below, kVisual), 21, Place{50, 0, 0}), see("what is below moves", {30, 45, 60, 80, 95, 110});
    call(above, 7, as(brush("blurred", new Effect(CLSID_D2D1GaussianBlur, {value(6.f), value(1), value(1)}, {a}), {behind}), kBrush));
    see("blurred", {38, 42, 48, 54, 70, 84, 90, 96, 104});
    call(above, 7, as(inverted(), kBrush));
    SetWindowLongW(g_window, GWL_STYLE, WS_POPUP | WS_VISIBLE | SS_BLACKRECT), InvalidateRect(g_window, nullptr, TRUE);
    see("the window turns gray", {30, 45, 60, 80, 95, 110});
    SetWindowLongW(g_window, GWL_STYLE, WS_POPUP | WS_VISIBLE | SS_WHITERECT), InvalidateRect(g_window, nullptr, TRUE);
    see("and white", {30, 45, 60, 80, 95, 110});

    // In a visual that is half transparent: what is in it, as it is seen.
    void *group = nullptr, *in = nullptr;
    call(g_compositor, 9, &group), call(as(group, kContainer), 6, &in), call(g_all, 9, as(group, kVisual));
    void* brother = sprite(colour({255, 0, 0, 255}), 120, 0, 40, 40, in);
    void* inside = sprite(inverted(), 140, 0, 60, 40, in);
    (void)brother, (void)inside;
    see("in a group", {130, 150, 180, 210});
    call(as(group, kVisual), 23, .5f), see("that is half there", {130, 150, 180, 210});
    call(as(above, kVisual), 21, Place{-30, 0, 0}), call(as(below, kVisual), 21, Place{10, 0, 0});
    call(above, 7, as(brush("blurred", new Effect(CLSID_D2D1GaussianBlur, {value(6.f), value(1), value(1)}, {a}), {behind}), kBrush));
    see("over the window's edge", {1, 6, 15, 24, 35});
}
