// How fast a program gets that presents with a sync interval and does nothing else: as many frames as the display shows, 60 a
// second. pace.exe w: with WARP, g: with the GPU, and with nothing else if there is none. With another argument: the numbers, too.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <initializer_list>

static double seconds() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return double(t.QuadPart) / double(f.QuadPart);
}

static bool g_warp, g_numbers;
// It takes a little longer than a picture of the display; it waits for a semaphore of its own, too; its swap chain has an
// object to wait for, and it does not.
enum { kWork = 1, kOwn = 2, kIgnores = 4 };

static void run(const char* what, bool window, UINT interval, int frames, int how, double least, double most) {
    HWND h = CreateWindowA("static", "pace", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 340, 280, nullptr, nullptr, nullptr, nullptr);
    ID3D11Device* d = nullptr;
    ID3D11DeviceContext* c = nullptr;
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* a = nullptr;
    IDXGIFactory2* f = nullptr;
    IDXGISwapChain1* sc = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, g_warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &d, nullptr, &c);
    if (SUCCEEDED(hr)) hr = d->QueryInterface(IID_PPV_ARGS(&dx));
    if (SUCCEEDED(hr)) hr = dx->GetAdapter(&a);
    if (SUCCEEDED(hr)) hr = a->GetParent(IID_PPV_ARGS(&f));
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Width = 320, sd.Height = 240;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 3;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    if (how & kIgnores) sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (SUCCEEDED(hr)) hr = window ? f->CreateSwapChainForHwnd(d, h, &sd, nullptr, nullptr, &sc) : f->CreateSwapChainForComposition(d, &sd, nullptr, &sc);
    if (FAILED(hr)) {
        printf("%s: %08lx\n", what, hr);
        return;
    }
    HANDLE own = CreateSemaphoreA(nullptr, 16, 16, nullptr);  // as large as those of DXGI
    int touched = 0;
    double t = 0;
    for (int i = -20; i < frames && SUCCEEDED(hr); ++i) {  // the first ones fill the queue
        if (i == 0) t = seconds();
        ID3D11Texture2D* b;
        ID3D11RenderTargetView* v;
        if (FAILED(hr = sc->GetBuffer(0, IID_PPV_ARGS(&b))) || FAILED(hr = d->CreateRenderTargetView(b, nullptr, &v))) break;
        const float color[4] = {i & 1 ? 1.f : 0.f, 0, 0, 1};
        c->ClearRenderTargetView(v, color);
        v->Release();
        b->Release();
        if (how & kWork) Sleep(18);
        if (how & kOwn) WaitForSingleObject(own, INFINITE);
        hr = sc->Present(interval, 0);
        LONG before = 0;
        if (how & kOwn) ReleaseSemaphore(own, 1, &before), touched += before != 15;
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    }
    t = seconds() - t;
    printf("%s, interval %u%s: %lx, %s%s\n", what, interval, how & kWork ? ", with work" : how & kOwn ? ", with a semaphore" : how & kIgnores ? ", with an object nobody waits for" : "", hr,
           t >= least && t <= most ? "in time" : t < least ? "too fast" : "too slow", touched ? ", and the semaphore is not as it was" : "");
    if (g_numbers) printf("    %d frames in %.3f s, %.1f a second\n", frames, t, frames / t);
    CloseHandle(own);
    sc->Release();
    f->Release();
    a->Release();
    dx->Release();
    c->Release();
    d->Release();
    DestroyWindow(h);
}

int main(int argc, char** argv) {
    g_warp = argc > 1 && argv[1][0] == 'w';
    g_numbers = argc > 2;  // to see how fast
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("%s\n", g_warp ? "WARP" : "GPU");
    for (bool window : {true, false}) {
        const char* what = window ? "window" : "composition";
        run(what, window, 1, 60, 0, 0.7, 1.4);
        run(what, window, 2, 30, 0, 0.7, 1.4);
        run(what, window, 0, 60, 0, 0, 0.7);
        run(what, window, 1, 50, kWork, 0.9, 1.6);  // a little slower than the display: not half as fast as it, that would be 1.67
        run(what, window, 1, 60, kOwn, 0.7, 1.4);
        run(what, window, 1, 60, kIgnores, 0.7, 1.4);
    }
}
