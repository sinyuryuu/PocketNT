// The filters of DirectComposition as effects of a visual: what the visual and the ones in it show is blurred, or is a shadow, or has
// other colours, or is combined with a texture. They see what a clip cuts off, and work with the pixels of the window.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <initializer_list>

// What mingw's dcomp.h leaves out. Of two functions with one name the later one has the first place.
#define NUMBER(name)                                          \
    virtual HRESULT WINAPI name(IDCompositionAnimation*) = 0; \
    virtual HRESULT WINAPI name(float) = 0
struct Shadow : IDCompositionFilterEffect {
    NUMBER(SetStandardDeviation);
    virtual HRESULT WINAPI SetColor(const D2D1_VECTOR_4F&) = 0;
};
struct Hue : IDCompositionFilterEffect {
    NUMBER(SetAngle);
};
struct Affine : IDCompositionFilterEffect {
    virtual HRESULT WINAPI SetInterpolationMode(int) = 0;
    virtual HRESULT WINAPI SetBorderMode(int) = 0;
    virtual HRESULT WINAPI SetTransformMatrix(const D2D1_MATRIX_3X2_F&) = 0;
};
struct Mode : IDCompositionFilterEffect {
    virtual HRESULT WINAPI SetMode(int) = 0;
};
struct Arithmetic : IDCompositionFilterEffect {
    virtual HRESULT WINAPI SetCoefficients(const D2D1_VECTOR_4F&) = 0;
};

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static HWND g_window;
static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDCompositionDevice2* g_device;
static IDCompositionDevice3* g_filters;

// Pixels of the window. In shades of 20: each way to draw has its own last bits. The window is asked for its picture, as the screen of a
// remote desktop is not drawn while nobody looks at it.
static void see(const char* what, std::initializer_list<int> across, int y = 10) {
    g_device->Commit();
    for (const DWORD end = GetTickCount() + 130; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 200);
    ReleaseDC(nullptr, screen);
    SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    printf("%s:", what);
    for (int x : across) {
        const COLORREF p = GetPixel(dc, x, y);
        printf("  %d,%d,%d", (GetRValue(p) + 3) / 20, (GetGValue(p) + 3) / 20, (GetBValue(p) + 3) / 20);
    }
    printf("\n");
    DeleteDC(dc), DeleteObject(bitmap);
}

static IDCompositionSurface* surface(float r, float g, float b, float a, int size = 40) {
    IDCompositionSurface* s = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    POINT at;
    g_device->CreateSurface(size, size, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
    if (FAILED(s->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at))) printf("no surface\n"), ExitProcess(1);
    g_d3d->CreateRenderTargetView(texture, nullptr, &view);
    const float colour[]{r * a, g * a, b * a, a};
    g_context->ClearRenderTargetView(view, colour);
    view->Release(), texture->Release(), s->EndDraw();
    return s;
}
static IDCompositionVisual2* visual(IUnknown* content, float x, IDCompositionVisual2* in) {
    IDCompositionVisual2* v = nullptr;
    g_device->CreateVisual(&v);
    v->SetContent(content), v->SetOffsetX(x), in->AddVisual(v, TRUE, nullptr);
    return v;
}
template <typename T> static T* make(HRESULT (WINAPI IDCompositionDevice3::*create)(void**)) {
    void* p = nullptr;
    if (FAILED((g_filters->*create)(&p))) printf("no filter\n"), ExitProcess(1);
    return static_cast<T*>(p);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    IDXGIDevice* dxgi = nullptr;
    IDCompositionDesktopDevice* device = nullptr;
    IDCompositionTarget* target = nullptr;
    const auto create = reinterpret_cast<HRESULT (WINAPI*)(IUnknown*, REFIID, void**)>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"dcomp"), "DCompositionCreateDevice3")));
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = g_d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = create(dxgi, __uuidof(IDCompositionDesktopDevice), out(&device));
    if (SUCCEEDED(hr)) hr = device->QueryInterface(__uuidof(IDCompositionDevice3), out(&g_filters));
    if (SUCCEEDED(hr)) hr = device->CreateTargetForHwnd(g_window, TRUE, &target);
    if (FAILED(hr)) return printf("no device: %08lx\n", hr), 1;
    g_device = device;
    IDCompositionVisual2* root = nullptr;
    device->CreateVisual(&root), target->SetRoot(root);

    // Orange from 20 to 60.
    IDCompositionVisual2* v = visual(surface(1, .5f, 0, 1), 20, root);
    IDCompositionGaussianBlurEffect* blur = nullptr;
    g_filters->CreateGaussianBlurEffect(&blur);
    v->SetEffect(blur), see("blurred", {9, 14, 17, 19, 20, 22, 25, 31, 40, 62, 75});
    blur->SetStandardDeviation(5.f), see("more", {3, 9, 14, 19, 20, 27, 40});
    blur->SetBorderMode(D2D1_BORDER_MODE_HARD), see("with hard edges", {18, 19, 20, 59, 60});
    blur->SetStandardDeviation(3.f), blur->SetBorderMode(D2D1_BORDER_MODE_SOFT);
    v->SetTransform(D2D1::Matrix3x2F(2, 0, 0, 2, 0, 0)), see("twice as large, not more blurred", {14, 17, 19, 20, 22, 25, 97, 102});
    v->SetTransform(static_cast<IDCompositionTransform*>(nullptr));
    v->SetClip(D2D1::RectF(-3, 0, 37, 40)), see("with a clip", {14, 16, 17, 19, 20, 56, 57});
    v->SetClip(static_cast<IDCompositionClip*>(nullptr));
    v->SetOffsetX(-10.f), see("at the edge of the window", {0, 5, 27, 29, 30, 33});
    v->SetOffsetX(-45.f), see("what is outside of it", {0, 1, 3, 5});
    v->SetOffsetX(20.f);
    IDCompositionVisual2* child = visual(surface(0, 0, 1, 1, 20), 10, v);
    see("with another one in it", {17, 20, 24, 30, 32, 40, 48, 50, 62});
    blur->SetStandardDeviation(0.f), see("not blurred", {19, 20, 29, 30, 49, 50, 60});
    child->SetContent(nullptr);

    Shadow* shadow = make<Shadow>(&IDCompositionDevice3::CreateShadowEffect);
    v->SetEffect(shadow), see("a shadow", {9, 14, 17, 19, 20, 22, 25, 40});
    shadow->SetColor({1, 0, 0, .5f}), see("a red one", {14, 17, 19, 20, 22, 25, 40});

    v->SetContent(surface(.8f, .4f, .2f, 1)), child->SetContent(surface(.2f, .6f, 1, .5f, 20));
    const std::initializer_list<int> both{25, 40, 65};
    IDCompositionSaturationEffect* saturation = nullptr;
    g_filters->CreateSaturationEffect(&saturation);
    v->SetEffect(saturation), see("half as colourful", both);
    saturation->SetSaturation(0.f), see("grey", both);
    Hue* hue = make<Hue>(&IDCompositionDevice3::CreateHueRotationEffect);
    hue->SetAngle(90.f), v->SetEffect(hue), see("other hues", both);
    IDCompositionColorMatrixEffect* matrix = nullptr;
    g_filters->CreateColorMatrixEffect(&matrix);
    v->SetEffect(matrix), see("a matrix that changes nothing", both);
    matrix->SetMatrix(D2D1::Matrix5x4F(0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0)), see("red for blue", both);
    matrix->SetMatrix(D2D1::Matrix5x4F(-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 1, 1, 1, 0)), see("the opposite", both);
    IDCompositionTableTransferEffect* table = nullptr;
    g_filters->CreateTableTransferEffect(&table);
    const float steps[]{1, 0, .5f};
    table->SetRedTable(steps, 3), v->SetEffect(table), see("a table for red", both);

    // With a green texture, half transparent, that begins where the visual does and is larger.
    child->SetContent(nullptr);
    IDCompositionSurface* green = surface(.1f, .7f, .3f, .5f, 60);
    Mode* composite = make<Mode>(&IDCompositionDevice3::CreateCompositeEffect);
    composite->SetInput(0, nullptr, 0), composite->SetInput(1, green, 0), v->SetEffect(composite);
    const std::initializer_list<int> three{25, 70, 85};
    for (int mode = 0; mode < 13; ++mode) {
        char what[20];
        composite->SetMode(mode), sprintf(what, "composite %d", mode), see(what, three);
    }
    Mode* blend = make<Mode>(&IDCompositionDevice3::CreateBlendEffect);
    blend->SetInput(0, nullptr, 0), blend->SetInput(1, green, 0), v->SetEffect(blend);
    for (int mode = 0; mode < 26; ++mode) {
        char what[20];
        if (mode == 4) continue;  // random pixels
        blend->SetMode(mode), sprintf(what, "blend %d", mode), see(what, three);
    }
    Arithmetic* arithmetic = make<Arithmetic>(&IDCompositionDevice3::CreateArithmeticCompositeEffect);
    arithmetic->SetCoefficients({.3f, .4f, .5f, 0}), arithmetic->SetInput(0, nullptr, 0), arithmetic->SetInput(1, green, 0);
    v->SetEffect(arithmetic), see("arithmetic", three);

    Affine* affine = make<Affine>(&IDCompositionDevice3::CreateAffineTransform2DEffect);
    affine->SetTransformMatrix(D2D1::Matrix3x2F(1.5f, 0, 0, 1, 5.5f, 0)), v->SetEffect(affine), see("moved and stretched", {24, 25, 26, 85, 86});
    saturation->SetInput(0, blur, 0), blur->SetStandardDeviation(3.f), v->SetEffect(saturation), see("grey, of a blurred one", {14, 17, 19, 20, 22, 40});
    IDCompositionEffectGroup* half = nullptr;
    device->CreateEffectGroup(&half), half->SetOpacity(.5f), root->SetEffect(half), see("in a half transparent one", {17, 20, 40});
    v->SetEffect(nullptr), see("without", {19, 20, 40, 60});
    return 0;
}
