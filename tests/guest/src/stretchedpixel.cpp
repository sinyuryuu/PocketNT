// One pixel of a surface of DirectComposition, stretched over the whole window, as browsers have it behind what they show. They draw it
// again with each frame: another colour is seen then, and the same one costs no more than a small picture does.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>

#include <cstdio>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }
static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDCompositionDevice* g_comp;

static HRESULT draw(IDCompositionSurface* s, float r, float g, float b, float a) {
    ID3D11Texture2D* t = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    POINT at;
    HRESULT hr = s->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&t), &at);
    if (FAILED(hr)) return hr;
    const float colour[4] = {r * a, g * a, b * a, a};
    hr = g_d3d->CreateRenderTargetView(t, nullptr, &view);
    if (SUCCEEDED(hr)) g_context->ClearRenderTargetView(view, colour), view->Release();
    t->Release();
    s->EndDraw();
    return hr;
}
static const char* name_of(COLORREF c) {
    const int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    auto near_to = [](int a, int b) { return a >= b - 3 && a <= b + 3; };
    if (near_to(r, 255) && near_to(g, 128) && near_to(b, 0)) return "orange";
    if (near_to(r, 0) && near_to(g, 128) && near_to(b, 255)) return "blue";
    if (near_to(r, 128) && near_to(g, 191) && near_to(b, 255)) return "light blue";
    return c == 0xFFFFFF ? "nothing" : "another colour";
}
// At two places of the window, and beside what is stretched.
static void seen(HWND w, const char* what) {
    g_comp->Commit();
    for (const DWORD end = GetTickCount() + 200; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP b = CreateCompatibleBitmap(screen, 200, 200);
    HGDIOBJ before = SelectObject(dc, b);
    PrintWindow(w, dc, 2 /* PW_RENDERFULLCONTENT */);
    printf("  %s: %s, %s, beside it %s\n", what, name_of(GetPixel(dc, 1, 1)), name_of(GetPixel(dc, 148, 148)), name_of(GetPixel(dc, 152, 152)));
    SelectObject(dc, before), DeleteObject(b), DeleteDC(dc), ReleaseDC(nullptr, screen);
}
static HWND window(int cx, int cy) {
    return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 50, 50, cx, cy, nullptr, nullptr, nullptr,
                           nullptr);
}
// How long forty frames take in which the pixel gets the colour that it has.
static double frames(float cx, float cy) {
    HWND w = window(6000, 4000);
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* v = nullptr;
    IDCompositionSurface* s = nullptr;
    g_comp->CreateTargetForHwnd(w, TRUE, &target);
    g_comp->CreateVisual(&v);
    g_comp->CreateSurface(1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
    v->SetContent(s), v->SetTransform(D2D_MATRIX_3X2_F{cx, 0, 0, cy, 0, 0}), target->SetRoot(v);
    draw(s, 0, .5f, 1, 1), g_comp->Commit(), g_comp->WaitForCommitCompletion();
    LARGE_INTEGER from, to, second;
    QueryPerformanceCounter(&from);
    for (int i = 0; i < 40; ++i) draw(s, 0, .5f, 1, 1), g_comp->Commit(), g_comp->WaitForCommitCompletion();
    QueryPerformanceCounter(&to), QueryPerformanceFrequency(&second);
    s->Release(), v->Release(), target->Release();
    g_comp->Commit();
    DestroyWindow(w);
    return double(to.QuadPart - from.QuadPart) * 1000 / double(second.QuadPart);
}

int main(int argc, char**) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    IDXGIDevice* dxgi = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    if (SUCCEEDED(hr)) hr = g_d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), out(&g_comp));
    if (FAILED(hr)) return printf("no composition: %08lx\n", hr), 1;
    HWND w = window(200, 200);
    IDCompositionTarget* target = nullptr;
    g_comp->CreateTargetForHwnd(w, TRUE, &target);
    static const struct {
        const char* name;
        DXGI_FORMAT format;
    } kFormats[] = {{"B8G8R8A8", DXGI_FORMAT_B8G8R8A8_UNORM}, {"R8G8B8A8", DXGI_FORMAT_R8G8B8A8_UNORM}};
    for (const auto& f : kFormats) {
        IDCompositionSurface* s = nullptr;
        IDCompositionVisual* v = nullptr;
        IDCompositionEffectGroup* e = nullptr;
        hr = g_comp->CreateSurface(1, 1, f.format, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
        printf("%s: %08lx\n", f.name, hr);
        if (FAILED(hr)) continue;
        g_comp->CreateVisual(&v), g_comp->CreateEffectGroup(&e);
        v->SetContent(s), v->SetTransform(D2D_MATRIX_3X2_F{150, 0, 0, 150, 0, 0}), target->SetRoot(v);
        draw(s, 1, .5f, 0, 1), seen(w, "a colour");
        draw(s, 1, .5f, 0, 1), seen(w, "the same one again");
        draw(s, 0, .5f, 1, 1), seen(w, "another one");
        draw(s, 0, .5f, 1, .5f), seen(w, "half transparent");
        draw(s, 0, .5f, 1, 1), e->SetOpacity(.5f), v->SetEffect(e), seen(w, "in a visual that is");
        draw(s, 0, 0, 0, 0), seen(w, "without any");
        e->Release(), v->Release(), s->Release();
    }
    target->Release();
    g_comp->Commit();
    DestroyWindow(w);
    const double small = frames(32, 32), large = frames(6000, 4000);
    if (argc > 1) printf("%.0f ms and %.0f ms\n", small, large);
    printf("drawn again over a large window as fast as over a small part of it: %s\n", large < small * 1.5 + 100 ? "yes" : "no");
}
