// Direct3D 11 with a swap chain that says when it takes the next frame, waited for as games do: alone and together
// with an event of their own. And one that does not say it: then Present waits, until fewer frames than the device's three
// are under way.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>

#include <cstdio>

#define CK(x) \
    do { \
        HRESULT hr_ = (x); \
        if (FAILED(hr_)) { \
            printf("%s: %08lx\n", #x, hr_); \
            return 1; \
        } \
    } while (0)

static int run(D3D_DRIVER_TYPE type, UINT latency, DWORD objects) {
    HWND h = CreateWindowA("static", "waitable", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 340, 280, nullptr, nullptr, nullptr, nullptr);
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    HRESULT hr = D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    if (FAILED(hr)) type = D3D_DRIVER_TYPE_WARP, hr = D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    CK(hr);
    IDXGIDevice* dx;
    IDXGIAdapter* a;
    IDXGIFactory2* f;
    CK(d->QueryInterface(IID_PPV_ARGS(&dx)));
    CK(dx->GetAdapter(&a));
    CK(a->GetParent(IID_PPV_ARGS(&f)));
    DXGI_SWAP_CHAIN_DESC1 sd = {320, 240, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 3,
                                DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_UNSPECIFIED,
                                objects ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0u};
    IDXGISwapChain1* sc1;
    IDXGISwapChain2* sc;
    CK(f->CreateSwapChainForHwnd(d, h, &sd, nullptr, nullptr, &sc1));
    CK(sc1->QueryInterface(IID_PPV_ARGS(&sc)));
    if (objects) CK(sc->SetMaximumFrameLatency(latency));
    HANDLE hs[2] = {sc->GetFrameLatencyWaitableObject(), CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    int shown = 0;
    const ULONGLONG start = GetTickCount64();
    for (; shown < 20; ++shown) {
        if (objects ? WaitForMultipleObjectsEx(objects, hs, FALSE, 3000, TRUE) != WAIT_OBJECT_0 : GetTickCount64() - start > 10000) break;
        ID3D11Texture2D* t;
        ID3D11RenderTargetView* v;
        CK(sc->GetBuffer(0, IID_PPV_ARGS(&t)));
        CK(d->CreateRenderTargetView(t, nullptr, &v));
        const float red[4] = {1, 0, 0, 1};
        c->ClearRenderTargetView(v, red);
        v->Release();
        t->Release();
        CK(sc->Present(0, 0));
    }
    printf("latency %u, %lu object%s: %d frames\n", latency, objects, objects == 1 ? "" : "s", shown);
    sc->Release();
    sc1->Release();
    DestroyWindow(h);
    return 0;
}

int main() {
    if (run(D3D_DRIVER_TYPE_HARDWARE, 1, 1) || run(D3D_DRIVER_TYPE_HARDWARE, 2, 2) || run(D3D_DRIVER_TYPE_WARP, 1, 2) || run(D3D_DRIVER_TYPE_WARP, 3, 0)) return 1;
}
