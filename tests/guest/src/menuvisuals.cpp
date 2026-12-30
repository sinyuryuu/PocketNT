// DirectComposition's visuals in a child of a window without a bitmap, as Chromium has its menus: the process that draws makes the
// child, layered and without a bitmap too, and never says how it is to look as a layer. The visuals are seen all the same.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>

#include <cstdio>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static void pump(int ms) {
    for (const DWORD end = GetTickCount() + ms; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static HRESULT show(ID3D11Device* d3d, ID3D11DeviceContext* dc, IDCompositionDevice* comp, HWND w, const float (&colour)[4], IDCompositionTarget** target) {
    IDCompositionVisual* visual = nullptr;
    IDCompositionSurface* surface = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    POINT at;
    HRESULT hr = comp->CreateTargetForHwnd(w, TRUE, target);
    if (SUCCEEDED(hr)) hr = comp->CreateVisual(&visual);
    if (SUCCEEDED(hr)) hr = comp->CreateSurface(100, 100, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    if (SUCCEEDED(hr)) hr = surface->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at);
    if (SUCCEEDED(hr)) hr = d3d->CreateRenderTargetView(texture, nullptr, &view);
    if (FAILED(hr)) return hr;
    dc->ClearRenderTargetView(view, colour);
    view->Release();
    texture->Release();
    hr = surface->EndDraw();
    if (SUCCEEDED(hr)) hr = visual->SetContent(surface);
    if (SUCCEEDED(hr)) hr = (*target)->SetRoot(visual);
    if (SUCCEEDED(hr)) hr = comp->Commit();
    if (SUCCEEDED(hr)) hr = comp->WaitForCommitCompletion();
    return hr;
}

int main() {
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* dc = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDCompositionDevice* comp = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &dc);
    if (SUCCEEDED(hr)) hr = d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), out(&comp));
    if (FAILED(hr)) return printf("no composition: %08lx\n", hr), 1;

    static const struct {
        const char* what;
        DWORD ex;
    } kKinds[] = {
        {"a child without a bitmap", WS_EX_NOREDIRECTIONBITMAP},
        {"a layered one", WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED},
        {"one that the mouse goes through", WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOPARENTNOTIFY},
    };
    static const float kGreen[4] = {0, 1, 0, 1};
    HWND below = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Static", L"", WS_POPUP | WS_VISIBLE, 90, 90, 120, 120, nullptr, nullptr, nullptr, nullptr);
    for (const auto& k : kKinds) {
        HWND top = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, L"Static", L"",
                                   WS_POPUP | WS_CLIPCHILDREN, 100, 100, 100, 100, nullptr, nullptr, nullptr, nullptr);
        ShowWindow(top, SW_SHOWNOACTIVATE);
        HWND child = CreateWindowExW(k.ex, L"Static", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 100, 100, top,
                                     nullptr, nullptr, nullptr);
        IDCompositionTarget* target = nullptr;
        hr = show(d3d, dc, comp, child, kGreen, &target);
        pump(300);
        HDC screen = GetDC(nullptr);
        printf("%s: %08lx, %s\n", k.what, hr, GetPixel(screen, 150, 150) == RGB(0, 255, 0) ? "seen" : "not seen");
        ReleaseDC(nullptr, screen);
        if (target) target->Release();
        DestroyWindow(top);
        pump(50);
    }
    DestroyWindow(below);
}
