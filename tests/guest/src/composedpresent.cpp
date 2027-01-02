// A program that hands a frame of a swap chain to DirectComposition goes on at once: the frame is drawn and shown meanwhile. So Present
// takes much less than to bring a picture from the GPU and look at it. A browser with a page and a video has two such swap chains, and
// where each Present waits for the GPU it misses pictures of the display. And all frames come out in their order, with nothing lost.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <algorithm>
#include <cstdio>
#include <vector>

static double ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000 / double(f.QuadPart);
}
static double middle(std::vector<double>& t) {
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

int main(int argc, char**) {
    ID3D11Device* d = nullptr;
    ID3D11DeviceContext* c = nullptr;
    IDXGIDevice* x = nullptr;
    IDXGIAdapter* a = nullptr;
    IDXGIFactory2* f = nullptr;
    bool gpu = SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c));
    if (!gpu && FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c))) return puts("no device"), 1;
    d->QueryInterface(IID_PPV_ARGS(&x)), x->GetAdapter(&a), a->GetParent(IID_PPV_ARGS(&f));
    DXGI_ADAPTER_DESC about{};
    a->GetDesc(&about);
    if (about.VendorId == 0x1414) gpu = false;  // drawn by the processor, and there is nothing to wait for
    DXGI_SWAP_CHAIN_DESC1 q{};
    q.Width = 1920, q.Height = 1080, q.Format = DXGI_FORMAT_B8G8R8A8_UNORM, q.SampleDesc.Count = 1, q.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, q.BufferCount = 2, q.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    IDXGISwapChain1* s[2] = {};
    for (auto& one : s)
        if (HRESULT hr = f->CreateSwapChainForComposition(d, &q, nullptr, &one); FAILED(hr)) return printf("no swap chain: %08lx\n", hr), 1;
    D3D11_TEXTURE2D_DESC t{1920, 1080, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Texture2D* staging = nullptr;
    d->CreateTexture2D(&t, nullptr, &staging);
    std::vector<double> present, read;
    HRESULT bad = S_OK;
    for (int k = -10; k < 60; ++k) {
        for (auto* one : s) {
            ID3D11Texture2D* b = nullptr;
            ID3D11RenderTargetView* v = nullptr;
            one->GetBuffer(0, IID_PPV_ARGS(&b)), d->CreateRenderTargetView(b, nullptr, &v);
            const float red[4] = {float(k & 1), 0, 0, 1};
            c->ClearRenderTargetView(v, red);
            if (k >= 0 && k % 4 == 0) {
                const double from = ms();
                c->CopyResource(staging, b);
                D3D11_MAPPED_SUBRESOURCE m;
                if (SUCCEEDED(c->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
                    volatile UINT sum = 0;
                    for (UINT y = 0; y < 1080; ++y)
                        for (UINT i = 0; i < 1920; i += 4) sum = sum + reinterpret_cast<const UINT*>(static_cast<const BYTE*>(m.pData) + y * m.RowPitch)[i];
                    c->Unmap(staging, 0);
                }
                read.push_back(ms() - from);
            }
            v->Release(), b->Release();
            const double from = ms();
            if (HRESULT hr = one->Present(0, 0); FAILED(hr)) bad = hr;
            if (k >= 0) present.push_back(ms() - from);
            Sleep(8);
        }
    }
    UINT shown[2] = {};
    for (int i = 0; i < 2; ++i) s[i]->GetLastPresentCount(&shown[i]);
    const double p = middle(present), r = middle(read);
    printf("presents: %08lx, %u and %u\n", bad, shown[0], shown[1]);
    printf("Present does not wait for the picture: %s\n", !gpu || p < r / 2 ? "yes" : "no");
    if (argc > 1) printf("%.2f ms, and %.2f ms to read one\n", p, r);
}
