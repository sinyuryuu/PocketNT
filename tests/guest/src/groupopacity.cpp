// A visual that is half transparent is so as a whole: what lies on each other in it does not shine through. But with
// DCOMPOSITION_OPACITY_MODE_MULTIPLY each of its visuals is half transparent by itself.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <initializer_list>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static HWND g_window;
static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDCompositionDevice2* g_device;

// The colours of the window at some places, of 32 shades: what is rounded is not the same with each way to draw. The window is asked for
// its picture, as the screen of a remote desktop is not drawn while nobody looks at it.
template <typename... X> static void see(const char* what, X... xs) {
    g_device->Commit();
    for (const DWORD end = GetTickCount() + 130; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 200);
    ReleaseDC(nullptr, screen);
    SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    printf("%s:", what);
    for (const int x : {xs...}) {
        const COLORREF p = GetPixel(dc, x, 15);
        auto shade = [](int v) { return (v + 4) / 8; };
        printf(" %d,%d,%d", shade(GetRValue(p)), shade(GetGValue(p)), shade(GetBValue(p)));
    }
    printf("\n");
    DeleteDC(dc), DeleteObject(bitmap);
}
// 40x40 of one colour.
static IDCompositionSurface* square(float r, float g, float b, float a) {
    IDCompositionSurface* s = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    POINT at;
    g_device->CreateSurface(40, 40, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
    if (FAILED(s->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at))) return printf("no surface\n"), s;
    g_d3d->CreateRenderTargetView(texture, nullptr, &view);
    const float colour[4] = {r * a, g * a, b * a, a};
    g_context->ClearRenderTargetView(view, colour);
    view->Release(), texture->Release(), s->EndDraw();
    return s;
}
// On top of the others in there.
static IDCompositionVisual2* visual(IUnknown* content, float x, IDCompositionVisual* in) {
    IDCompositionVisual2* v;
    g_device->CreateVisual(&v);
    return v->SetContent(content), v->SetOffsetX(x), in->AddVisual(v, FALSE, nullptr), v;
}
static IDCompositionEffectGroup* opacity(float o) {
    IDCompositionEffectGroup* e;
    g_device->CreateEffectGroup(&e);
    return e->SetOpacity(o), e;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    IDXGIDevice* dxgi = nullptr;
    IDCompositionDesktopDevice* device = nullptr;
    IDCompositionTarget* target = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = g_d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice2(dxgi, __uuidof(IDCompositionDesktopDevice), out(&device));
    if (SUCCEEDED(hr)) hr = device->CreateTargetForHwnd(g_window, TRUE, &target);
    if (FAILED(hr)) return printf("no target: %08lx\n", hr), 1;
    g_device = device;
    IDCompositionVisual2 *root, *k;
    device->CreateVisual(&root), target->SetRoot(root);
    auto *const red = square(1, 0, 0, 1), *const blue = square(0, 0, 1, 1), *const green = square(0, 1, 0, .5f);
    auto* const group = visual(nullptr, 0, root);
    auto *const a = visual(red, 0, group), *const b = visual(blue, 20, group);
    auto show = [&](const char* what) { see(what, 5, 25, 50); };  // the first, both, the second

    show("as they are");
    group->SetEffect(opacity(.5f)), show("half");
    group->SetEffect(opacity(.25f)), show("a quarter");
    group->SetEffect(opacity(0)), show("nothing");
    group->SetEffect(opacity(.5f)), b->SetEffect(opacity(.5f)), show("and one in it half by itself");
    b->SetEffect(nullptr), b->SetContent(green), show("a content that is half transparent");
    group->SetEffect(nullptr), show("without the group");
    b->SetContent(blue), group->SetEffect(opacity(.5f)), root->SetEffect(opacity(.5f)), show("a group in a group");
    root->SetEffect(nullptr), group->SetContent(green), show("with a content of its own");
    group->SetContent(nullptr), group->SetClip(D2D1::RectF(0, 0, 30, 100)), show("clipped");
    group->SetClip(static_cast<IDCompositionClip*>(nullptr)), b->SetOffsetX(60), see("apart", 5, 25, 50, 70);
    b->SetOffsetX(20), show("and back");

    k = visual(green, 10, root), see("one in front", 5, 15, 25, 45, 55);
    root->RemoveVisual(k), root->AddVisual(k, FALSE, group), see("one behind", 5, 15, 25, 45, 55);
    root->RemoveVisual(k);

    group->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_MULTIPLY), show("multiplied");
    group->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER), show("a layer");
    group->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_INHERIT), root->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_MULTIPLY), show("multiplied, by the parent");
    root->SetEffect(opacity(.5f)), group->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER), show("a layer in a half one that multiplies");
    group->SetEffect(nullptr), show("and it is whole itself");
    group->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_INHERIT), a->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER), show("one of them is a layer");
    return 0;
}
