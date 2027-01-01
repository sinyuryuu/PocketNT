// Surfaces of DirectComposition whose pixels begin with blue and with red, shown as they are, stretched, turned and half transparent.
// WinUI 3 (Windows App SDK) draws on ones that begin with red.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }
static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDCompositionDevice* g_comp;

static HRESULT fill(ID3D11Texture2D* t) {
    ID3D11RenderTargetView* view = nullptr;
    const HRESULT hr = g_d3d->CreateRenderTargetView(t, nullptr, &view);
    const float orange[4] = {1, .5f, 0, 1};
    if (SUCCEEDED(hr)) g_context->ClearRenderTargetView(view, orange), view->Release();
    t->Release();
    return hr;
}

static const char* name_of(COLORREF c) {
    const int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    auto near_to = [](int a, int b) { return a >= b - 3 && a <= b + 3; };
    if (near_to(r, 255) && near_to(g, 128) && near_to(b, 0)) return "orange";
    if (near_to(r, 0) && near_to(g, 128) && near_to(b, 255)) return "blue";
    if (near_to(r, 255) && near_to(g, 191) && near_to(b, 128)) return "light orange";
    if (near_to(r, 128) && near_to(g, 191) && near_to(b, 255)) return "light blue";
    return c == 0xFFFFFF ? "nothing" : "another colour";
}

static const char* seen(HWND w) {
    for (const DWORD end = GetTickCount() + 200; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP b = CreateCompatibleBitmap(screen, 200, 200);
    HGDIOBJ before = SelectObject(dc, b);
    PrintWindow(w, dc, 2 /* PW_RENDERFULLCONTENT */);
    const COLORREF c = GetPixel(dc, 100, 100);
    SelectObject(dc, before), DeleteObject(b), DeleteDC(dc), ReleaseDC(nullptr, screen);
    return name_of(c);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = g_d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), out(&g_comp));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory2), out(&factory));
    if (FAILED(hr)) return printf("no composition: %08lx\n", hr), 1;
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr,
                             nullptr, nullptr);
    IDCompositionTarget* target = nullptr;
    g_comp->CreateTargetForHwnd(w, TRUE, &target);

    static const struct {
        const char* name;
        DXGI_FORMAT format;
    } kFormats[] = {{"B8G8R8A8", DXGI_FORMAT_B8G8R8A8_UNORM}, {"R8G8B8A8", DXGI_FORMAT_R8G8B8A8_UNORM}};
    for (const auto& f : kFormats)
        for (int chain = 0; chain < 2; ++chain) {
            IUnknown* content = nullptr;
            ID3D11Texture2D* t = nullptr;
            if (chain) {
                DXGI_SWAP_CHAIN_DESC1 d{160, 160, f.format, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
                                        DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
                IDXGISwapChain1* s = nullptr;
                hr = factory->CreateSwapChainForComposition(g_d3d, &d, nullptr, &s);
                if (SUCCEEDED(hr)) hr = s->GetBuffer(0, __uuidof(ID3D11Texture2D), out(&t));
                if (SUCCEEDED(hr)) hr = fill(t);
                if (SUCCEEDED(hr)) hr = s->Present(0, 0);
                content = s;
            } else {
                IDCompositionSurface* s = nullptr;
                POINT at;
                hr = g_comp->CreateSurface(160, 160, f.format, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
                if (SUCCEEDED(hr)) hr = s->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&t), &at);
                if (SUCCEEDED(hr)) hr = fill(t), s->EndDraw();
                content = s;
            }
            printf("%s, %s: %08lx\n", f.name, chain ? "a swap chain" : "a surface", hr);
            if (FAILED(hr)) continue;
            IDCompositionVisual* v = nullptr;
            g_comp->CreateVisual(&v);
            v->SetContent(content);
            target->SetRoot(v);
            g_comp->Commit();
            printf("  as it is: %s\n", seen(w));
            const D2D_MATRIX_3X2_F larger{1.25f, 0, 0, 1.25f, 0, 0}, turned{.8f, .6f, -.6f, .8f, 60, 0}, as_it_is{1, 0, 0, 1, 0, 0};
            v->SetTransform(larger), g_comp->Commit();
            printf("  stretched: %s\n", seen(w));
            v->SetTransform(turned), g_comp->Commit();
            printf("  turned: %s\n", seen(w));
            v->SetTransform(as_it_is);
            IDCompositionEffectGroup* e = nullptr;
            g_comp->CreateEffectGroup(&e);
            e->SetOpacity(.5f), v->SetEffect(e), g_comp->Commit();
            printf("  half transparent: %s\n", seen(w));
            e->Release(), v->Release(), content->Release();
        }
    target->Release();
    g_comp->Commit();
    DestroyWindow(w);
}
