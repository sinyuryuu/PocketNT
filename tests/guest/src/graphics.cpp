// Direct3D 11 through WARP, Direct2D with DirectWrite, DirectComposition and Windows.UI.Composition: draws in a window
// and looks at the pixels that arrive.
#include <windows.h>
#include <initguid.h>
#include <asyncinfo.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <stdio.h>
#include <string.h>

#define CK(x) \
    do { \
        HRESULT hr_ = (x); \
        if (FAILED(hr_)) { \
            printf("%s: %08lx\n", #x, hr_); \
            return 1; \
        } \
    } while (0)

static HWND make(const char* title) {
    RECT r = {0, 0, 320, 240};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, 0);
    HWND h = CreateWindowA("graphics", title, WS_OVERLAPPEDWINDOW, 40, 40, r.right - r.left, r.bottom - r.top, 0, 0, 0, 0);
    // What is on the screen is read at once: the window is not to grow there first.
    const BOOL still = TRUE;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &still, sizeof still);
    ShowWindow(h, SW_SHOW);
    GetClientRect(h, &r);
    printf("%s: client area %ldx%ld\n", title, r.right, r.bottom);
    return h;
}
static D3D_DRIVER_TYPE g_driver = D3D_DRIVER_TYPE_WARP;  // the GPU's with an argument

static void look(HWND h, int x, int y) {
    HDC dc = GetDC(h);
    printf("  pixel %d,%d is %06lx\n", x, y, GetPixel(dc, x, y));
    ReleaseDC(h, dc);
}

static const char kShaders[] =
    "float4 vs(uint i : SV_VertexID) : SV_Position { float2 p[3] = {float2(-1, -1), float2(-1, 3), float2(3, -1)}; return float4(p[i] * float2(0.5, 1), 0, 1); }"
    "float4 ps(float4 p : SV_Position) : SV_Target { return p.y < 120 ? float4(1, 0, 0, 1) : float4(0, 0, 1, 1); }";

static int direct3d(DXGI_SWAP_EFFECT effect) {
    const bool parts = effect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    HWND h = make(effect == DXGI_SWAP_EFFECT_DISCARD ? "Direct3D, blt model" : parts ? "Direct3D, frames that change in parts" : "Direct3D, flip model");
    DXGI_SWAP_CHAIN_DESC sd = {{320, 240, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM}, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, h, TRUE, effect, 0};
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    IDXGISwapChain* sc;
    D3D_FEATURE_LEVEL level;
    CK(D3D11CreateDeviceAndSwapChain(0, g_driver, 0, 0, 0, 0, D3D11_SDK_VERSION, &sd, &sc, &d, &level, &c));
    printf("  feature level %x\n", level);
    ID3D11Texture2D* back;
    CK(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back));
    ID3D11RenderTargetView* view;
    CK(d->CreateRenderTargetView(back, 0, &view));
    ID3DBlob *vb, *pb;
    CK(D3DCompile(kShaders, sizeof kShaders - 1, 0, 0, 0, "vs", "vs_4_0", 0, 0, &vb, 0));
    CK(D3DCompile(kShaders, sizeof kShaders - 1, 0, 0, 0, "ps", "ps_4_0", 0, 0, &pb, 0));
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    CK(d->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), 0, &vs));
    CK(d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), 0, &ps));
    D3D11_VIEWPORT vp = {0, 0, 320, 240, 0, 1};
    const float green[4] = {0, 1, 0, 1};
    c->OMSetRenderTargets(1, &view, 0);
    c->RSSetViewports(1, &vp);
    c->ClearRenderTargetView(view, green);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs, 0, 0);
    c->PSSetShader(ps, 0, 0);
    c->Draw(3, 0);
    CK(sc->Present(0, 0));
    if (parts) {
        IDXGISwapChain1* sc1;
        ID3D11DeviceContext1* c1;
        CK(sc->QueryInterface(IID_PPV_ARGS(&sc1)));
        CK(c->QueryInterface(IID_PPV_ARGS(&c1)));
        const RECT part[] = {{80, 50, 100, 70}, {300, 0, 320, 20}};
        const float colour[][4] = {{1, 1, 0, 1}, {1, 0, 1, 1}};
        for (int i = 0; i < 2; ++i) {
            RECT changed = part[i];
            DXGI_PRESENT_PARAMETERS pp = {1, &changed};
            c1->ClearView(view, colour[i], &changed, 1);
            CK(sc1->Present1(0, 0, &pp));
        }
    }
    look(h, 90, 60);
    look(h, 90, 180);
    look(h, 310, 10);
    DestroyWindow(h);
    return 0;
}

static int selected(IDWriteGdiInterop* gdi, HDC dc, const WCHAR* name) {
    SelectObject(dc, CreateFontW(-24, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, name));
    IDWriteFontFace* face;
    CK(gdi->CreateFontFaceFromHdc(dc, &face));
    BYTE count[2] = {};
    GetFontData(dc, 0x7078616D /*maxp*/, 4, count, 2);
    printf("  %ls of GDI's: %s, face %u, %s\n", name, face->GetType() == DWRITE_FONT_FACE_TYPE_TRUETYPE_COLLECTION ? "a collection" : "a file",
           face->GetIndex(), face->GetGlyphCount() == count[0] * 256 + count[1] ? "the same" : "another one");
    return 0;
}

static int direct2d() {
    HWND h = make("Direct2D");
    ID2D1Factory* f;
    CK(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, 0, (void**)&f));
    D2D1_RENDER_TARGET_PROPERTIES p = {};
    D2D1_HWND_RENDER_TARGET_PROPERTIES hp = {h, {320, 240}, D2D1_PRESENT_OPTIONS_NONE};
    ID2D1HwndRenderTarget* rt;
    CK(f->CreateHwndRenderTarget(&p, &hp, &rt));
    IDWriteFactory* dw;
    CK(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw));
    IDWriteTextFormat* tf;
    CK(dw->CreateTextFormat(L"Segoe UI", 0, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 32, L"en-us", &tf));
    D2D1_COLOR_F white = {1, 1, 1, 1}, black = {0, 0, 0, 1}, blue = {0, 0, 1, 1};
    ID2D1SolidColorBrush *b1, *b2;
    CK(rt->CreateSolidColorBrush(&black, 0, &b1));
    CK(rt->CreateSolidColorBrush(&blue, 0, &b2));
    rt->BeginDraw();
    rt->Clear(&white);
    D2D1_RECT_F box = {10, 10, 310, 60};
    rt->DrawText(L"PocketNT", 8, tf, &box, b1, D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
    D2D1_ELLIPSE e = {{160, 150}, 80, 50};
    rt->FillEllipse(&e, b2);
    CK(rt->EndDraw(0, 0));
    look(h, 160, 150);
    look(h, 85, 105);
    HDC dc = GetDC(h);
    int ink = 0;
    for (int y = 10; y < 60; ++y)
        for (int x = 10; x < 310; ++x) ink += (GetPixel(dc, x, y) & 0xFF) < 128;
    ReleaseDC(h, dc);
    printf("  the text has %s\n", ink > 400 && ink < 2500 ? "a plausible amount of ink" : "too little or too much ink");
    // Text on a bitmap of GDI's, as Windows' own dialogs draw it.
    IDWriteGdiInterop* gdi;
    IDWriteBitmapRenderTarget* bitmap;
    CK(dw->GetGdiInterop(&gdi));
    CK(gdi->CreateBitmapRenderTarget(0, 200, 40, &bitmap));
    LOGFONTW lf = {};
    lf.lfHeight = -24;
    lstrcpyW(lf.lfFaceName, L"Segoe UI");
    IDWriteFont* font;
    IDWriteFontFace* face;
    IDWriteRenderingParams* params;
    CK(gdi->CreateFontFromLOGFONT(&lf, &font));
    CK(font->CreateFontFace(&face));
    CK(dw->CreateRenderingParams(&params));
    UINT32 code = 'H';
    UINT16 glyph;
    CK(face->GetGlyphIndices(&code, 1, &glyph));
    FLOAT advance = 20;
    DWRITE_GLYPH_RUN run = {face, 24, 1, &glyph, &advance, 0, FALSE, 0};
    CK(bitmap->DrawGlyphRun(10, 30, DWRITE_MEASURING_MODE_NATURAL, &run, params, RGB(255, 255, 255), 0));
    ink = 0;
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 200; ++x) ink += (GetPixel(bitmap->GetMemoryDC(), x, y) & 0xFF) > 128;
    printf("  on a bitmap of GDI's: %s\n", ink > 30 && ink < 400 ? "text" : "no text");
    // The font that GDI has selected, as Word asks for each: of a file, of a collection, and of memory, where Arial gets another name.
    HDC dc2 = bitmap->GetMemoryDC();
    if (selected(gdi, dc2, L"Cambria Math") || selected(gdi, dc2, L"Arial")) return 1;
    static char file[4 << 20];
    DWORD size = GetFontData(dc2, 0, 0, file, sizeof file), added = 0;
    for (DWORD i = 0; i + 10 < size && size != GDI_ERROR; ++i)
        if (!memcmp(file + i, "\0A\0r\0i\0a\0l", 10)) file[i + 9] = 'x';
    AddFontMemResourceEx(file, size, 0, &added);
    printf("  added from memory: %lu\n", added);
    if (selected(gdi, dc2, L"Ariax")) return 1;
    DestroyWindow(h);
    return 0;
}

static int composition() {
    HWND h = make("DirectComposition");
    ID3D11Device* d;
    CK(D3D11CreateDevice(0, g_driver, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &d, 0, 0));
    IDXGIDevice* xd;
    CK(d->QueryInterface(__uuidof(IDXGIDevice), (void**)&xd));
    IDXGIFactory2* f;
    CK(CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), (void**)&f));
    DXGI_SWAP_CHAIN_DESC1 sd = {100, 100, DXGI_FORMAT_B8G8R8A8_UNORM, 0, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    IDXGISwapChain1* sc;
    CK(f->CreateSwapChainForComposition(d, &sd, 0, &sc));
    IDCompositionDevice* dc;
    CK(DCompositionCreateDevice(xd, __uuidof(IDCompositionDevice), (void**)&dc));
    IDCompositionTarget* t;
    CK(dc->CreateTargetForHwnd(h, TRUE, &t));
    IDCompositionVisual *root, *a;
    CK(dc->CreateVisual(&root));
    CK(dc->CreateVisual(&a));
    CK(a->SetContent(sc));
    CK(a->SetOffsetX(20.f));
    CK(root->AddVisual(a, FALSE, 0));
    IDCompositionSurface* s;
    CK(dc->CreateSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s));
    CK(root->SetContent(s));
    ID3D11Texture2D* tx;
    POINT at;
    CK(s->BeginDraw(0, __uuidof(ID3D11Texture2D), (void**)&tx, &at));
    tx->Release();
    CK(s->EndDraw());
    CK(t->SetRoot(root));
    CK(dc->Commit());
    CK(dc->WaitForCommitCompletion());
    for (int i = 0; i < 5; ++i) CK(sc->Present(0, 0));
    printf("  five frames shown\n");

    // More in one call than dcomp.dll hands over at once.
    auto create = (HRESULT(WINAPI*)(IUnknown*, const IID&, void**))GetProcAddress(GetModuleHandleA("dcomp.dll"), "DCompositionCreateDevice3");
    IDCompositionDesktopDevice* newer;
    IDCompositionDevice3* effects;
    IDCompositionTableTransferEffect* e;
    static float table[100000];
    CK(create(xd, __uuidof(IDCompositionDesktopDevice), (void**)&newer));
    CK(newer->QueryInterface(__uuidof(IDCompositionDevice3), (void**)&effects));
    CK(effects->CreateTableTransferEffect(&e));
    CK(e->SetRedTable(table, 100000));
    CK(newer->Commit());
    printf("  a large effect\n");
    DestroyWindow(h);
    return 0;
}

// Windows.UI.Composition, by hand: mingw has no header for it. A method is called by its place in the interface.
struct Color2 { BYTE a, r, g, b; };
using V2 = D2D_VECTOR_2F;
using V3 = D2D_VECTOR_3F;
template <typename... A> static HRESULT call(void* object, int n, A... a) {
    return object ? (*static_cast<HRESULT(STDMETHODCALLTYPE***)(void*, A...)>(object))[n](object, a...) : E_POINTER;
}
static void* as(void* object, const GUID& id) {
    void* to = 0;
    if (object) static_cast<IUnknown*>(object)->QueryInterface(id, &to);
    return to;
}
static HRESULT(WINAPI* g_name)(const WCHAR*, UINT32, void*, void**);
struct Name {  // an HSTRING
    void *header[5], *text = 0;
    Name(const WCHAR* s) { g_name(s, lstrlenW(s), header, &text); }
    operator void*() const { return text; }
};
static const GUID kCompositor = {0xB403CA50, 0x7F8C, 0x4E83, {0x98, 0x5F, 0xCC, 0x45, 0x06, 0x00, 0x36, 0xD8}};
static const GUID kCompositor2 = {0x735081DC, 0x5E24, 0x45DA, {0xA3, 0x8F, 0xE3, 0x2C, 0xC3, 0x49, 0xA9, 0xA0}};
static const GUID kCompositor5 = {0x48EA31AD, 0x7FCD, 0x4076, {0xA7, 0x9C, 0x90, 0xCC, 0x4B, 0x85, 0x2C, 0x9B}};
static const GUID kDesktopInterop = {0x29E691FA, 0x4567, 0x4DCA, {0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07}};
static const GUID kInterop = {0x25297D5C, 0x3AD4, 0x4C9C, {0xB5, 0xCF, 0xE3, 0x6A, 0x38, 0x51, 0x23, 0x30}};
static const GUID kGraphics2 = {0x0FB8BDF6, 0xC0F0, 0x4BCC, {0x9F, 0xB8, 0x08, 0x49, 0x82, 0x49, 0x0D, 0x7D}};
static const GUID kTarget = {0xA1BEA8BA, 0xD726, 0x4663, {0x81, 0x29, 0x6B, 0x5E, 0x79, 0x27, 0xFF, 0xA6}};
static const GUID kContainer = {0x02F6BC74, 0xED20, 0x4773, {0xAF, 0xE6, 0xD4, 0x9B, 0x4A, 0x93, 0xDB, 0x32}};
static const GUID kVisual = {0x117E202D, 0xA859, 0x4C89, {0x87, 0x3B, 0xC2, 0xAA, 0x56, 0x67, 0x88, 0xE3}};
static const GUID kVisual2 = {0x3052B611, 0x56C3, 0x4C3E, {0x8B, 0xF3, 0xF6, 0xE1, 0xAD, 0x47, 0x3F, 0x06}};
static const GUID kBrush = {0xAB0D7608, 0x30C0, 0x40E9, {0xB5, 0x68, 0xB6, 0x0A, 0x6B, 0xD1, 0xFB, 0x46}};
static const GUID kClip = {0x1CCD2A52, 0xCFC7, 0x4ACE, {0x99, 0x83, 0x14, 0x6B, 0xB8, 0xEB, 0x6A, 0x3C}};
static const GUID kSurface = {0x1527540D, 0x42C7, 0x47A6, {0xA4, 0x08, 0x66, 0x8F, 0x79, 0xA9, 0x0D, 0xFB}};
static const GUID kSurfaceInterop = {0xFD04E6E3, 0xFE0C, 0x4C3C, {0xAB, 0x19, 0xA0, 0x76, 0x01, 0xA5, 0x76, 0xEE}};
static const GUID kObject = {0xBCB4AD45, 0x7609, 0x4550, {0x93, 0x4F, 0x16, 0x00, 0x2A, 0x68, 0xFD, 0xED}};
static const GUID kAnimation = {0x464C4C2C, 0x1CAA, 0x4061, {0x9B, 0x40, 0xE1, 0x3F, 0xDE, 0x15, 0x03, 0xCA}};
static const GUID kTracker = {0x2A8E8CB1, 0x1000, 0x4416, {0x83, 0x63, 0xCC, 0x27, 0xFB, 0x87, 0x73, 0x08}};
static const GUID kTrackers = {0xBBA5D7B7, 0x6590, 0x4498, {0x8D, 0x6C, 0xEB, 0x62, 0xB5, 0x14, 0xC9, 0x2A}};
static const GUID kTrackers2 = {0x35E53720, 0x46B7, 0x5CB0, {0xB5, 0x05, 0xF3, 0xD6, 0x88, 0x4A, 0x61, 0x63}};
static const GUID kOwner = {0xDB2E8AF3, 0x4DEB, 0x4E53, {0xB2, 0x9C, 0xB0, 0x6C, 0x9F, 0x96, 0xD6, 0x51}};

struct Owner : IUnknown {  // of a tracker: it is told where that is
    char heard[60] = "nothing";
    HRESULT STDMETHODCALLTYPE QueryInterface(const GUID& id, void** out) override {
        const bool mine = id == __uuidof(IUnknown) || id == __uuidof(IAgileObject) || id == kOwner;
        return *out = mine ? this : 0, mine ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    virtual void of_any_object_1() {}
    virtual void of_any_object_2() {}
    virtual void of_any_object_3() {}
    virtual void CustomAnimationStateEntered() {}
    virtual void IdleStateEntered() {}
    virtual void InertiaStateEntered() {}
    virtual void InteractingStateEntered() {}
    virtual void RequestIgnored() {}
    virtual HRESULT STDMETHODCALLTYPE ValuesChanged(void*, void* args) {
        V3 p = {};
        float scale = 0;
        int request = 0;
        call(args, 6, &p), call(args, 7, &request), call(args, 8, &scale);
        sprintf(heard, "%g,%g times %g%s", p.x, p.y, scale, request ? " as asked" : "");
        return S_OK;
    }
};

static int compositor(const char* mode = nullptr) {
    const auto only = [&](const char* name) { return mode && !strcmp(mode, name); };
    HWND h = make("Windows.UI.Composition");
    struct Options { DWORD size, thread, apartment; };
    HMODULE base = LoadLibraryA("combase.dll");
    g_name = (decltype(g_name))GetProcAddress(base, "WindowsCreateStringReference");
    auto activate = (HRESULT(WINAPI*)(void*, void**))GetProcAddress(base, "RoActivateInstance");
    auto factory = (HRESULT(WINAPI*)(void*, const GUID&, void**))GetProcAddress(base, "RoGetActivationFactory");
    auto initialize = (HRESULT(WINAPI*)(int))GetProcAddress(base, "RoInitialize");
    auto queue = (HRESULT(WINAPI*)(Options, void**))GetProcAddress(LoadLibraryA("CoreMessaging.dll"), "CreateDispatcherQueueController");
    void *controller, *c, *all;
    CK(initialize(0));
    CK(queue({sizeof(Options), 2 /*this thread*/, 0}, &controller));
    CK(activate(Name(L"Windows.UI.Composition.Compositor"), &c));
    void* const c1 = as(c, kCompositor);
    auto window = [&](HWND to, void** children) {
        void *target, *root;
        CK(call(as(c, kDesktopInterop), 3, to, TRUE, &target));  // CreateDesktopWindowTarget
        CK(call(c1, 9, &root));                                  // CreateContainerVisual
        CK(call(as(root, kVisual2), 11, V2{1, 1}));              // RelativeSizeAdjustment
        CK(call(as(target, kTarget), 7, as(root, kVisual)));     // Root
        CK(call(as(root, kContainer), 6, children));             // Children
        return 0;
    };
    if (window(h, &all)) return 1;

    // A picture of 40x20: red, green in the middle half, blue.
    ID3D11Device* d;
    ID3D11DeviceContext* dc;
    CK(D3D11CreateDevice(0, g_driver, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &d, 0, &dc));
    void *graphics, *drawn;
    CK(call(as(c, kInterop), 5, (IUnknown*)d, &graphics));                            // CreateGraphicsDevice
    CK(call(graphics, 6, V2{40, 20}, 87 /*B8G8R8A8*/, 1 /*premultiplied*/, &drawn));  // CreateDrawingSurface
    static DWORD bits[300 * 900];
    auto draw = [&](void* surface, RECT r) {  // what is in `bits`
        void* const on = as(surface, kSurfaceInterop);
        ID3D11Texture2D* tx;
        POINT at;
        CK(call(on, 3, (const RECT*)&r, &__uuidof(ID3D11Texture2D), (void**)&tx, &at));  // BeginDraw
        const UINT w = r.right - r.left, y = r.bottom - r.top;
        const D3D11_BOX box = {UINT(at.x), UINT(at.y), 0, UINT(at.x) + w, UINT(at.y) + y, 1};
        dc->UpdateSubresource(tx, 0, &box, bits, w * 4, 0);
        tx->Release();
        CK(call(on, 4));  // EndDraw
        return 0;
    };
    for (int i = 0; i < 20 * 40; ++i) bits[i] = i % 40 < 10 ? 0xFFFF0000 : i % 40 < 30 ? 0xFF00FF00 : 0xFF0000FF;
    if (draw(drawn, {0, 0, 40, 20})) return 1;

    // Sprites above each other, each with a brush.
    auto sprite = [&](void* brush, void* in) {
        void* v = 0;
        call(c1, 22, &v);                    // CreateSpriteVisual
        call(v, 7, as(brush, kBrush));       // Brush
        call(in, 9, as(v, kVisual));         // InsertAtTop
        return as(v, kVisual);
    };
    auto place = [&](void* v, float x, float y, float size = 60) {
        call(v, 21, V3{x, y, 0});      // Offset
        call(v, 36, V2{size, size});   // Size
        return v;
    };
    auto colour = [&](Color2 q) {
        void* b = 0;
        call(c1, 8, q, &b);  // CreateColorBrush
        return b;
    };
    auto picture = [&](void* of, int stretch) {
        void* b = 0;
        call(c1, 24, as(of, kSurface), &b);  // CreateSurfaceBrush
        call(b, 11, stretch);                // Stretch
        return b;
    };
    CK(call(as(sprite(colour({255, 255, 255, 255}), all), kVisual2), 11, V2{1, 1}));  // white behind all
    void* const quarter = as(sprite(colour({255, 255, 0, 255}), all), kVisual2);      // the lower right one
    CK(call(quarter, 9, V3{.5f, .5f, 0}));                                            // RelativeOffsetAdjustment
    CK(call(quarter, 11, V2{.5f, .5f}));
    for (int stretch = 0; stretch < 4; ++stretch) place(sprite(picture(drawn, stretch), all), 10 + 70.f * stretch, 10);
    auto nine = [&](void* source, BYTE hollow) {
        void* b = 0;
        call(as(c, kCompositor2), 14, &b);           // CreateNineGridBrush
        call(b, 21, as(source, kBrush));             // Source
        call(b, 27, 10.f, 5.f, 10.f, 5.f);           // SetInsets
        call(b, 11, hollow);                         // IsCenterHollow
        return b;
    };
    void* const tiles = nine(picture(drawn, 1), 0);
    void* const rim = nine(colour({255, 0, 0, 255}), 1);
    place(sprite(tiles, all), 10, 80);
    place(sprite(rim, all), 150, 80);
    void* const clipped = place(sprite(colour({255, 0, 0, 0}), all), 80, 80);
    void *inset, *exact;
    CK(call(c1, 16, 20.f, 10.f, 5.f, 10.f, &inset));  // CreateInsetClip
    CK(call(clipped, 15, as(inset, kClip)));          // Clip

    auto commit = [&] {  // CoreMessaging hears of it, and then this thread
        void* done = 0;
        int status = 0;
        call(as(c, kCompositor5), 25, &done);  // RequestCommitAsync
        for (int i = 0; i < 100 && !status; ++i) {
            for (MSG m; PeekMessageA(&m, 0, 0, 0, PM_REMOVE);) DispatchMessageA(&m);
            call(as(done, __uuidof(IAsyncInfo)), 7, &status);  // Status
            if (!status) Sleep(10);
        }
        return status == 1 ? "complete" : "not heard of";
    };
    if (only("--brush-matrix")) {
        const GUID brush2 = {0xd27174d5, 0x64f5, 0x4692, {0x9d, 0xc7, 0x71, 0xb6, 0x1d, 0x7e, 0x58, 0x80}};
        place(sprite(colour({255,255,255,255}), all), 218, 70, 86);
        void* b = picture(drawn, 0);  // center a 40x20 texture at (10,20) in a 60x60 sprite
        place(sprite(b, all), 225, 80);
        HDC screen = GetDC(0);
        POINT origin{225, 80};
        ClientToScreen(h, &origin);
        const auto at = [&](int x, int y) { return GetPixel(screen, origin.x + x, origin.y + y); };
        constexpr COLORREF red = RGB(255,0,0), green = RGB(0,255,0), blue = RGB(0,0,255), white = RGB(255,255,255);
        bool ok = true;
        auto sample = [&](const char* name, D2D1_MATRIX_3X2_F matrix, auto matches) {
            HRESULT hr = call(as(b, brush2), 19, matrix);  // ICompositionSurfaceBrush2::put_TransformMatrix
            bool pass = SUCCEEDED(hr) && !strcmp(commit(), "complete") && matches();
            printf("%s: %s\n", name, pass ? "PASS" : "FAIL");
            ok &= pass;
        };
        const auto identity = [&] { return at(15,28) == red && at(35,28) == green && at(47,28) == blue && at(55,28) == white; };
        sample("identity", {1,0,0,1,0,0}, identity);
        sample("scale and translate", {2,0,0,.5f,-10,15}, [&] {
            return at(15,28) == red && at(48,28) == green && at(55,28) == green && at(63,28) == white && at(15,22) == white;
        });
        sample("quarter turn", {0,1,-1,0,60,0}, [&] {
            return at(30,15) == red && at(30,30) == green && at(30,47) == blue && at(15,30) == white;
        });
        sample("identity again", {1,0,0,1,0,0}, identity);
        ReleaseDC(0, screen);
        DestroyWindow(h);
        return !ok;
    }
    if (only("--nine-grid-narrow")) {
        // Insets that leave no middle: the left one is whole if there is room for it, and the right one is pressed into the rest.
        place(sprite(colour({255,255,255,255}), all), 218, 70, 86);
        void* b = nine(picture(drawn, 1), 0);  // a texture of 40x20
        void* const shown = place(sprite(b, all), 225, 80);
        HDC screen = GetDC(0);
        POINT origin{225, 80};
        ClientToScreen(h, &origin);
        bool ok = true;
        // `want` has a letter for the pixels 2, 7, 12 … of a row.
        auto sample = [&](const char* name, float left, float right, float width, const char* want) {
            char got[13] = {};
            CK(call(b, 27, left, 5.f, right, 5.f));    // SetInsets
            CK(call(shown, 36, V2{width, 60}));        // Size
            const char* committed = commit();
            for (int i = 0; i < 12; ++i) {
                const COLORREF q = GetPixel(screen, origin.x + 2 + i * 5, origin.y + 30);
                got[i] = q == RGB(255,0,0) ? 'r' : q == RGB(0,255,0) ? 'g' : q == RGB(0,0,255) ? 'b' : q == RGB(255,255,255) ? '.' : '?';
            }
            const bool pass = !strcmp(got, want) && !strcmp(committed, "complete");
            printf("%s: %s", name, pass ? "PASS\n" : "FAIL ");
            if (!pass) printf("%s\n", got), ok = false;
            return 0;
        };
        sample("room for all", 10, 10, 60, "rrggggggggbb");
        sample("no room for a middle", 20, 20, 30, "rrgggb......");
        sample("nor for the right one", 20, 20, 10, "rg..........");
        ReleaseDC(0, screen);
        DestroyWindow(h);
        return !ok;
    }
    if (only("--matrix-expression")) {
        // These two matrices do not commute: changing only the order moves a different pair of pixels.
        struct M4 { float a[16]; };
        const M4 translate{{1,0,0,0, 0,1,0,0, 0,0,1,0, 10,5,0,1}}, scale{{2,0,0,0, 0,2,0,0, 0,0,1,0, 0,0,0,1}};
        place(sprite(colour({255,255,255,255}), all), 212, 75, 92);
        void* v = place(sprite(colour({255,255,0,0}), all), 218, 85, 10);
        void *set = nullptr, *expression = nullptr;
        CK(call(c1, 18, &set));  // CreatePropertySet
        CK(call(set, 8, (void*)Name(L"First"), translate));  // InsertMatrix4x4
        CK(call(set, 8, (void*)Name(L"Second"), scale));
        CK(call(c1, 14, (void*)Name(L"p.First * p.Second"), &expression));
        CK(call(as(expression, kAnimation), 12, (void*)Name(L"p"), as(set, kObject)));
        CK(call(as(v, kObject), 9, (void*)Name(L"TransformMatrix"), as(expression, kAnimation)));
        HDC screen = GetDC(0);
        POINT origin{218, 85};
        ClientToScreen(h, &origin);
        auto read = [&](int x, int y) { return GetPixel(screen, origin.x + x, origin.y + y); };
        auto check = [&](const char* name, bool reversed) {
            bool done = !strcmp(commit(), "complete");
            const COLORREF red = RGB(255,0,0), white = RGB(255,255,255);
            bool ok = done && read(2,2) == white && read(25,15) == red &&
                      read(12,8) == (reversed ? red : white) && read(35,25) == (reversed ? white : red);
            printf("%s: %s\n", name, ok ? "PASS" : "FAIL");
            if (!ok) printf("  sampled pixels: %06lx %06lx %06lx %06lx\n", read(2,2), read(25,15), read(12,8), read(35,25));
            return ok;
        };
        bool ok = check("translation then scale", false);
        CK(call(set, 8, (void*)Name(L"First"), scale));
        CK(call(set, 8, (void*)Name(L"Second"), translate));
        ok &= check("scale then translation", true);
        ReleaseDC(0, screen);
        DestroyWindow(h);
        return !ok;
    }
    if (only("--a8-redraw")) {
        // An A8 drawing surface is a coverage atlas, not the pixels of the window. Do not attach it to a color brush.
        void* alpha = nullptr;
        CK(call(graphics, 6, V2{40, 20}, 65 /* A8_UNORM */, 1 /* premultiplied */, &alpha));
        void* const on = as(alpha, kSurfaceInterop);
        auto update = [&](BYTE value) {
            RECT part{0, 0, 40, 20};
            POINT offset{};
            ID3D11Texture2D* tx = nullptr;
            CK(call(on, 3, &part, &__uuidof(ID3D11Texture2D), (void**)&tx, &offset));
            D3D11_TEXTURE2D_DESC desc{};
            tx->GetDesc(&desc);
            if (desc.Format != DXGI_FORMAT_A8_UNORM || offset.x < 0 || offset.y < 0 ||
                UINT(offset.x) + 40 > desc.Width || UINT(offset.y) + 20 > desc.Height) {
                tx->Release();
                call(on, 4);
                return 1;
            }
            BYTE row[40 * 20];
            memset(row, value, sizeof row);
            D3D11_BOX box{UINT(offset.x), UINT(offset.y), 0, UINT(offset.x) + 40, UINT(offset.y) + 20, 1};
            dc->UpdateSubresource(tx, 0, &box, row, 40, 0);
            tx->Release();
            CK(call(on, 4));  // EndDraw
            const char* completion = commit();
            HRESULT reason = d->GetDeviceRemovedReason();
            printf("A8 draw %u on format %u: commit %s, device %08lx\n", UINT(value), UINT(desc.Format), completion, DWORD(reason));
            return strcmp(completion, "complete") != 0 || FAILED(reason) ? 1 : 0;
        };
        bool ok = !update(128) && !update(255);
        DestroyWindow(h);
        return !ok;
    }
    if (only("--solid-mask")) {
        // Paint on blue with a mask whose RGB bytes differ but whose right two stripes have the same alpha.
        void *mask_surface = nullptr, *masked = nullptr;
        CK(call(graphics, 6, V2{40, 20}, 87 /*B8G8R8A8*/, 1 /*premultiplied*/, &mask_surface));
        for (int i = 0; i < 40 * 20; ++i) {
            const DWORD stripes[]{0, 0x80800000, 0xff00ff00, 0xff0000ff};
            bits[i] = stripes[i % 40 / 10];
        }
        if (draw(mask_surface, {0, 0, 40, 20})) return 1;
        place(sprite(colour({255,0,0,255}), all), 218, 70, 86);
        CK(call(as(c, kCompositor2), 13, &masked));  // CreateMaskBrush
        CK(call(masked, 7, as(picture(mask_surface, 1), kBrush)));  // Mask, Stretch=Fill
        place(sprite(masked, all), 225, 80, 60);
        HDC screen = GetDC(0);
        POINT origin{225, 80};
        ClientToScreen(h, &origin);
        auto at = [&](int x) { return GetPixel(screen, origin.x + x, origin.y + 30); };
        auto sample = [&](const char* name, Color2 tint) {
            HRESULT hr = call(masked, 9, as(colour(tint), kBrush));  // Source
            bool committed = SUCCEEDED(hr) && !strcmp(commit(), "complete");
            const COLORREF half = at(22), solid = RGB(tint.r, tint.g, tint.b);
            const BYTE channel = tint.r ? GetRValue(half) : GetGValue(half);
            bool pass = committed && at(7) == RGB(0,0,255) && channel > 60 && channel < 205 &&
                        GetBValue(half) > 60 && GetBValue(half) < 205 && (tint.r ? GetGValue(half) : GetRValue(half)) == 0 &&
                        at(37) == solid && at(52) == solid && at(63) == RGB(0,0,255);
            printf("%s: %s\n", name, pass ? "PASS" : "FAIL");
            return pass;
        };
        bool ok = sample("red through coverage", {255,255,0,0});
        ok &= sample("green through coverage", {255,0,255,0});
        ReleaseDC(0, screen);
        DestroyWindow(h);
        return !ok;
    }
    printf("  the commit is %s\n", commit());
    HDC screen = GetDC(0);  // it is over the window, not in it
    POINT o = {};
    ClientToScreen(h, &o);
    auto pixel = [&](int x, int y) { return GetPixel(screen, o.x + x, o.y + y); };
    auto row = [&](const char* what, int x, int y) {
        printf("  %s:", what);
        for (int dx = 3; dx < 60; dx += 9) printf(" %06lx", pixel(x + dx, y + 30));
        printf(", above %06lx\n", pixel(x + 30, y + 3));
    };
    row("as it is", 10, 10);
    row("filling", 80, 10);
    row("inside", 150, 10);
    row("around", 220, 10);
    row("nine parts", 10, 80);
    row("a border", 150, 80);
    row("clipped", 80, 80);
    printf("  a quarter: %06lx %06lx\n", pixel(158, 180), pixel(162, 180));

    // Source keeps its 10/5/10/5 pixel cuts. A 60x60 sprite now shows a 20/10/5/2.5 border.
    CK(call(tiles, 29, 2.f, 2.f, .5f, .5f));  // SetInsetScales(left, top, right, bottom)
    CK(call(rim, 29, 2.f, 2.f, .5f, .5f));
    commit();
    const bool textured = pixel(25, 100) == RGB(255, 0, 0) && pixel(63, 100) == RGB(0, 255, 0);
    const auto blue = RGB(0, 0, 255);
    const bool border = pixel(165, 100) == blue && pixel(203, 100) != blue && pixel(175, 87) == blue && pixel(175, 136) != blue;
    printf("  scaled nine-grid: %s texture, %s border\n", textured ? "expected" : "wrong", border ? "expected" : "wrong");

    if (only("--nine-grid")) {
        ReleaseDC(0, screen);
        DestroyWindow(h);
        return textured && border ? 0 : 1;
    }

    // A view of 60x60 onto a large surface that has something in three places, in more than one texture. A tracker moves and scales it,
    // up and down by another one that is bound to it.
    void *big, *trackers, *two[2], *view, *layer, *in, *on;
    static Owner owners[2];
    CK(call(as(graphics, kGraphics2), 7, SIZE{1000, 1000}, 87, 1, &big));  // CreateVirtualDrawingSurface
    CK(factory(Name(L"Windows.UI.Composition.Interactions.InteractionTracker"), kTrackers, &trackers));
    for (void*& p : two) {
        CK(call(trackers, 7, c1, &owners[&p - two], &p));  // CreateWithOwner
        p = as(p, kTracker);
        CK(call(p, 9, V3{2000, 2000, 0}));  // MaxPosition
        CK(call(p, 11, 4.f));               // MaxScale
    }
    auto [t, u] = two;
    CK(call(as(trackers, kTrackers2), 6, t, u, 2 | 4));  // SetBindingMode: Y and the scale
    CK(call(c1, 9, &view));
    CK(call(c1, 9, &layer));
    CK(call(as(view, kContainer), 6, &in));
    CK(call(as(layer, kContainer), 6, &on));
    CK(call(all, 9, place(as(view, kVisual), 10, 150)));
    CK(call(c1, 15, &exact));
    CK(call(as(view, kVisual), 15, as(exact, kClip)));
    CK(call(in, 9, as(layer, kVisual)));
    place(sprite(picture(big, 1), on), 0, 0, 1000);
    auto follow = [&, t = t, u = u](const WCHAR* property, const WCHAR* text) {
        void* e = 0;
        call(c1, 14, (void*)Name(text), &e);                                           // CreateExpressionAnimation
        call(as(e, kAnimation), 12, (void*)Name(L"t"), as(t, kObject));                // SetReferenceParameter
        call(as(e, kAnimation), 12, (void*)Name(L"u"), as(u, kObject));
        return call(as(layer, kObject), 9, (void*)Name(property), as(e, kAnimation));  // StartAnimation
    };
    CK(follow(L"Offset.X", L"t.IsPositionRoundingSuggested ? Round(-t.Position.X) : 7"));
    CK(follow(L"Offset.Y", L"-u.Position.Y"));
    CK(follow(L"Scale", L"Vector3(t.Scale, t.Scale, 1)"));
    CK(follow(L"Opacity", L"Clamp(u.Scale * 0.5, 0, 1)"));
    const struct { DWORD colour; RECT at; } parts[] = {
        {0xFFFF0000, {0, 0, 40, 40}}, {0xFF0000FF, {0, 100, 900, 400}}, {0xFF0000FF, {0, 600, 900, 900}}, {0xFF00FF00, {500, 500, 540, 540}}};
    for (auto& k : parts) {
        for (auto& b : bits) b = k.colour;
        if (draw(big, k.at)) return 1;
    }
    for (auto& b : bits) b = 0xFF00FFFF;  // and the first picture gets another middle
    if (draw(drawn, {15, 5, 25, 15})) return 1;
    commit();
    row("another middle", 80, 10);
    int id;
    auto told = [&] {
        commit();
        V3 p = {};
        call(two[1], 19, &p);  // Position
        printf("  told of the trackers: %s; %s, now at %g,%g\n", owners[0].heard, owners[1].heard, p.x, p.y);
    };
    row("at the start", 10, 150);
    CK(call(t, 32, V3{490, 490, 0}, &id));  // TryUpdatePosition
    told();
    row("further on", 10, 150);
    CK(call(t, 36, 2.f, V3{10, 10, 0}, &id));  // TryUpdateScale
    told();
    row("twice as large", 10, 150);
    CK(call(u, 9, V3{2000, 300, 0}));  // a limit, and then one by a formula
    void* e;
    CK(call(c1, 14, (void*)Name(L"Vector3(2000, 1000, 0)"), &e));
    CK(call(as(u, kObject), 9, (void*)Name(L"MaxPosition"), as(e, kAnimation)));
    CK(call(t, 32, V3{990, 990, 0}, &id));
    commit();
    row("a limit by a formula", 10, 150);

    // What is behind, half covered and inverted; and something around its middle: four times as wide, then upright. And a window that is
    // shown after its picture was made.
    HWND child = CreateWindowA("graphics", "", WS_CHILD, 80, 150, 60, 60, h, 0, 0, 0);
    void* inside;
    if (window(child, &inside)) return 1;
    place(sprite(colour({255, 255, 0, 0}), inside), 0, 0);
    CK(call(place(sprite(colour({255, 0, 0, 0}), all), 220, 80, 30), 23, .5f));             // Opacity
    CK(call(place(sprite(colour({255, 255, 255, 255}), all), 250, 150), 17, 2 /*DestinationInvert*/));  // CompositeMode
    void* const turned = place(sprite(colour({255, 255, 255, 0}), all), 180, 180);
    CK(call(turned, 36, V2{10, 20}));   // Size
    CK(call(turned, 7, V2{.5f, .5f}));  // AnchorPoint
    CK(call(turned, 34, V3{4, 1, 1}));  // Scale
    CK(call(turned, 30, 90.f));         // RotationAngleInDegrees
    commit();
    printf("  half: %06lx, inverted: %06lx, turned: %06lx %06lx\n", pixel(230, 90), pixel(280, 180), pixel(180, 163), pixel(163, 180));
    printf("  a hidden window: %06lx", pixel(110, 180));
    ShowWindow(child, SW_SHOWNA);
    printf(", shown: %06lx\n", pixel(110, 180));
    ReleaseDC(0, screen);
    DestroyWindow(h);
    return 0;
}

// A redirected drawing update is not a flip-model swap chain. Leave A8 out of the latter.
static int alpha_flip_formats() {
    ID3D11Device* d = nullptr;
    IDXGIFactory2* factory = nullptr;
    CK(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                         nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, nullptr));
    CK(CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), (void**)&factory));
    auto create = [&](DXGI_FORMAT format) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = desc.Height = 64;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        IDXGISwapChain1* chain = nullptr;
        HRESULT hr = factory->CreateSwapChainForComposition(d, &desc, nullptr, &chain);
        if (chain) chain->Release();
        printf("flip swap chain format %u: %08lx\n", UINT(format), DWORD(hr));
        return hr;
    };
    HRESULT bgra = create(DXGI_FORMAT_B8G8R8A8_UNORM), alpha = create(DXGI_FORMAT_A8_UNORM);
    factory->Release();
    d->Release();
    return bgra == S_OK && alpha == DXGI_ERROR_INVALID_CALL ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "--a8-flip-formats")) return alpha_flip_formats();
    const char* const mode = argc == 2 && !strncmp(argv[1], "--", 2) ? argv[1] : nullptr;  // one part alone
    if (argc > 1 && !mode) g_driver = D3D_DRIVER_TYPE_HARDWARE;
    setvbuf(stdout, 0, _IONBF, 0);
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.lpszClassName = "graphics";
    RegisterClassA(&wc);
    if (mode) return compositor(mode);
    return direct3d(DXGI_SWAP_EFFECT_DISCARD) || direct3d(DXGI_SWAP_EFFECT_FLIP_DISCARD) || direct3d(DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) || direct2d() || composition() || compositor();
}
