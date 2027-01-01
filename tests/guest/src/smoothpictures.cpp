// A picture that DirectComposition moves by a part of a pixel, or that it stretches or turns, is a mixture of its pixels, unless the
// visual or one around it asks for the nearest ones. And with DCOMPOSITION_BORDER_MODE_SOFT its edges are mixed with what is behind.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static HWND g_window;
static IDCompositionDevice2* g_device;

// The window's first pixels: the red and the blue of each, which are across and down in the picture. In shades of `by`, as soft edges are
// not the same to the last bit with each way to draw. The window is asked for its picture, as the screen of a remote desktop is not
// drawn while nobody looks at it.
static void see(const char* what, int across, int down, int by = 1) {
    g_device->Commit();
    for (const DWORD end = GetTickCount() + 130; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 200);
    ReleaseDC(nullptr, screen);
    SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    printf("%s\n", what);
    for (int y = 0; y < down; ++y) {
        for (int x = 0; x < across; ++x) {
            const COLORREF p = GetPixel(dc, x, y);
            if (p == RGB(255, 255, 255)) printf("       -");
            else printf(" %3d,%-3d", (GetRValue(p) + by / 2) / by, (GetBValue(p) + by / 2) / by);
        }
        printf("\n");
    }
    DeleteDC(dc), DeleteObject(bitmap);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDCompositionDesktopDevice* device = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionSurface* surface = nullptr;
    ID3D11Texture2D* texture = nullptr;
    POINT at;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &context);
    if (SUCCEEDED(hr)) hr = d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice2(dxgi, __uuidof(IDCompositionDesktopDevice), out(&device));
    if (SUCCEEDED(hr)) hr = device->CreateTargetForHwnd(g_window, TRUE, &target);
    if (SUCCEEDED(hr)) hr = device->CreateSurface(4, 4, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    if (SUCCEEDED(hr)) hr = surface->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at);
    if (FAILED(hr)) return printf("no surface: %08lx\n", hr), 1;
    g_device = device;
    DWORD pixels[16];
    for (DWORD i = 0; i < 16; ++i) pixels[i] = 0xFF000000 | (i % 4 * 80) << 16 | i / 4 * 80;
    const D3D11_BOX box{static_cast<UINT>(at.x), static_cast<UINT>(at.y), 0, static_cast<UINT>(at.x + 4), static_cast<UINT>(at.y + 4), 1};
    context->UpdateSubresource(texture, 0, &box, pixels, 16, 0);
    texture->Release(), surface->EndDraw();
    IDCompositionVisual2 *root, *v;
    device->CreateVisual(&root), device->CreateVisual(&v);
    target->SetRoot(root), root->AddVisual(v, TRUE, nullptr), v->SetContent(surface);

    auto transform = [&](float a, float b, float c, float d, float x, float y) { v->SetTransform(D2D1::Matrix3x2F(a, b, c, d, x, y)); };
    see("plain", 5, 5);
    v->SetOffsetX(.5f), v->SetOffsetY(.25f), see("moved by a part of a pixel", 5, 5);
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR), see("the nearest pixels", 5, 5);
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT), v->SetOffsetX(.01f), v->SetOffsetY(0.f), see("moved by very little", 5, 2);
    v->SetOffsetX(0.f), transform(2, 0, 0, 2, 0, 0), see("twice as large", 9, 9);
    transform(1.5f, 0, 0, 1.25f, .25f, .5f), see("stretched", 7, 6);
    transform(-2, 0, 0, 2, 8, 0), see("mirrored", 9, 3);
    transform(.5f, 0, 0, .5f, 0, 0), see("half as large", 3, 3);
    transform(.25f, 0, 0, .25f, 0, 0), see("a quarter", 2, 2);
    transform(1.2f, .9f, -.9f, 1.2f, 4.2f, .1f), see("turned", 9, 9, 74);
    root->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR), see("the nearest pixels, by the parent", 9, 9);
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR), see("but not itself", 9, 3, 68);

    v->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT), see("turned, with soft edges", 9, 9, 74);
    transform(1, 0, 0, 1, .5f, 0), see("moved by half a pixel, with soft edges", 6, 5, 125);
    transform(1, 0, 0, 1, 1, 0), see("moved by a pixel, with soft edges", 6, 5);
    transform(1, 0, 0, 1, 0, 0), v->SetClip(D2D1::RectF(.5f, .25f, 2.5f, 3.75f)), see("a clip has none", 5, 5);
    v->SetBorderMode(DCOMPOSITION_BORDER_MODE_INHERIT), v->SetClip(static_cast<IDCompositionClip*>(nullptr)), transform(1, 0, 0, 1, .5f, 0);
    root->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT), see("soft by the parent", 6, 5, 125);
    return 0;
}
