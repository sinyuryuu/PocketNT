// Visuals of DirectComposition with effects of three dimensions, one in the other: each of them is flat for its parent, so a depth that the
// parent has does nothing to it. And visuals that are not seen from behind, which is asked before that. (Those of Windows.UI.Composition
// are not flat in between: see spacevisuals.)
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cstdio>
#include <initializer_list>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static HWND g_window;
static IDCompositionDesktopDevice* g_device;

// The window's picture: it is asked for that, as the screen of a remote desktop is not drawn while nobody looks at it.
struct Seen {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap;
    Seen() {
        g_device->Commit();
        for (const DWORD end = GetTickCount() + 130; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
            for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        HDC screen = GetDC(nullptr);
        bitmap = CreateCompatibleBitmap(screen, 200, 200);
        ReleaseDC(nullptr, screen);
        SelectObject(dc, bitmap);
        PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    }
    ~Seen() { DeleteDC(dc), DeleteObject(bitmap); }
    COLORREF at(int x, int y) const { return GetPixel(dc, x, y); }
};

// The rectangle that is not white, and the colour in its middle.
static void see(const char* what, HRESULT hr = S_OK) {
    if (FAILED(hr)) return static_cast<void>(printf("%s: %08lx\n", what, hr));
    Seen s;
    RECT r{200, 200, -1, -1};
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            if (s.at(x, y) != RGB(255, 255, 255)) r = {std::min<LONG>(r.left, x), std::min<LONG>(r.top, y), std::max<LONG>(r.right, x), std::max<LONG>(r.bottom, y)};
    if (r.right < 0) return static_cast<void>(printf("%s: nothing\n", what));
    printf("%s: %ld,%ld to %ld,%ld, %06lx\n", what, r.left, r.top, r.right, r.bottom, s.at((r.left + r.right) / 2, (r.top + r.bottom) / 2));
}

static IDCompositionEffect* turn(float degrees, float x, float y) {
    IDCompositionRotateTransform3D* r;
    g_device->CreateRotateTransform3D(&r);
    return r->SetAngle(degrees), r->SetAxisX(0.f), r->SetAxisY(1.f), r->SetAxisZ(0.f), r->SetCenterX(x), r->SetCenterY(y), r;
}
static IDCompositionEffect* nearer(float z) {
    IDCompositionTranslateTransform3D* r;
    g_device->CreateTranslateTransform3D(&r);
    return r->SetOffsetX(0.f), r->SetOffsetY(0.f), r->SetOffsetZ(z), r;
}
static IDCompositionEffect* depth(float d) {
    IDCompositionMatrixTransform3D* r;
    D3DMATRIX m{};
    g_device->CreateMatrixTransform3D(&r);
    return m._11 = m._22 = m._33 = m._44 = 1, m._34 = -1 / d, r->SetMatrix(m), r;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionSurface* square = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    IDCompositionVisual2 *a = nullptr, *b = nullptr;
    POINT at;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &context);
    if (SUCCEEDED(hr)) hr = d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice2(dxgi, __uuidof(IDCompositionDesktopDevice), out(&g_device));
    if (SUCCEEDED(hr)) hr = g_device->CreateTargetForHwnd(g_window, TRUE, &target);
    if (SUCCEEDED(hr)) hr = g_device->CreateVisual(&a);
    if (SUCCEEDED(hr)) hr = g_device->CreateVisual(&b);
    if (SUCCEEDED(hr)) hr = g_device->CreateSurface(40, 40, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &square);
    if (SUCCEEDED(hr)) hr = square->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at);
    if (SUCCEEDED(hr)) hr = d3d->CreateRenderTargetView(texture, nullptr, &view);
    if (FAILED(hr)) return printf("no surface: %08lx\n", hr), 1;
    const float orange[4] = {1, .5f, 0, 1};
    context->ClearRenderTargetView(view, orange);
    view->Release(), texture->Release(), square->EndDraw();
    target->SetRoot(a), a->AddVisual(b, FALSE, nullptr), b->SetContent(square), b->SetOffsetX(60.f), b->SetOffsetY(60.f);

    see("as it is");
    b->SetEffect(turn(60, 20, 20)), see("by 60");
    a->SetEffect(turn(-60, 80, 80)), see("  and the parent back");
    a->SetEffect(nullptr), b->SetEffect(nearer(50)), see("nearer");
    a->SetEffect(depth(200)), see("  and the parent has depth");
    b->SetEffect(nullptr), see("only the parent has depth");
    b->SetEffect(turn(60, 20, 20)), see("by 60, and the parent has depth");
    a->SetEffect(nullptr);

    b->SetBackFaceVisibility(DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN), see("not seen from behind: by 60");
    b->SetEffect(turn(120, 20, 20)), see("  by 120");
    b->SetEffect(turn(180, 20, 20)), see("  by 180");
    b->SetEffect(nullptr), a->SetEffect(turn(180, 80, 80)), see("  the parent by 180");
    b->SetEffect(turn(180, 20, 20)), see("  both by 180");
    b->SetBackFaceVisibility(DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT), a->SetBackFaceVisibility(DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN);
    a->SetEffect(nullptr), see("the parent says so: by 180");
    b->SetEffect(nullptr), a->SetEffect(turn(180, 80, 80)), see("  the parent by 180");
}
