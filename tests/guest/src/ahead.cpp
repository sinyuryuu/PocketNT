// Whether the processor and the GPU work side by side: a scene that takes the processor some milliseconds a frame and the GPU
// as long, presented to a window as large as it gets. If a present waits for the GPU, a frame takes both times, one after the
// other. Each frame shows its number, as 16 bars (the highest bit left) and as one colour, and three corners that differ, so
// that order and content can be seen in the window. Another thread looks when each frame gets there: where the GPU is the
// slower one, a frame that is recorded ahead must not wait a frame's time before it is sent.
//   ahead.exe [cpu=MS] [gpu=MS] [w=N h=N] [frames=N | seconds=N] [interval=N] [blt] [buffers=N] [passes=N] [rest=SECONDS] [numbers]
// seconds: frames for that long, however fast. rest: stays open that long after them, drawing nothing, for whoever measures its memory.
//   ahead.exe warp   a second device draws with the processor: its frame is shown at once, whatever the GPU still draws
//   ahead.exe lost   frames until the GPU's process is gone, which whoever runs this ends: the second device still shows its frame
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static double g_per_ms;
static double now() {  // in milliseconds
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * g_per_ms;
}
static void spin(double ms) {
    for (const double end = now() + ms; now() < end;) {}
}

static const char kShaders[] = R"(
cbuffer C : register(b0) { uint frame; uint rounds; uint picture; uint unused; float2 size; float2 unused2; };
float4 vs(uint id : SV_VertexID) : SV_Position { return float4(float(id >> 1) * 4 - 1, float(id & 1) * 4 - 1, 0, 1); }
float4 ps(float4 p : SV_Position) : SV_Target {
    float3 v = float3(p.xy / size, 0.5);
    for (uint i = 0; i < rounds; ++i) v = frac(v * 1.618 + sin(v.yzx * 6.283 + float(i)));
    if (picture == 0) return float4(v / 64, 1);  // added to what is there, so that no pass can be left out
    uint x = uint(p.x), y = uint(p.y), w = uint(size.x), h = uint(size.y);
    float4 c = float4(0.25 + 0.25 * v.x, 0.25 * p.x / size.x, 0.25 * p.y / size.y, 1);
    if (y < 32 && x < 256) c = ((frame >> (15 - x / 16)) & 1) != 0 ? float4(1, 1, 1, 1) : float4(0, 0, 0, 1);
    if (y >= 32 && y < 64 && x < 64) c = float4(float(frame & 255) / 255, float((frame >> 8) & 255) / 255, 90.0 / 255, 1);
    if (x >= w - 32 && y < 32) c = float4(0, 0, 1, 1);
    if (x < 32 && y >= h - 32) c = float4(0, 1, 0, 1);
    if (x >= w - 16 && y >= h - 16) c = float4(1, 0, 0, 1);
    return c;
}
)";
struct Constants {
    UINT frame, rounds, picture, unused;
    float w, h, unused2[2];
};

// Another thread looks at the window some thousand times a second: when each frame got there, and whether one came after a later one.
static volatile LONG g_stop, g_back, g_reads;
static double g_seen[65536];
static int number_at(HDC dc) {
    const COLORREF c = GetPixel(dc, 20, 48);
    return c >> 16 == 90 ? int(c & 0xFFFF) : -1;
}
static DWORD WINAPI watch(void* window) {
    HDC dc = GetDC(static_cast<HWND>(window));
    for (int last = -1; !g_stop;) {
        InterlockedIncrement(&g_reads);
        if (const int n = number_at(dc); n >= 0 && n != last) {
            if (n < last) InterlockedIncrement(&g_back);
            else g_seen[n] = now();
            last = n;
        }
        for (const double end = now() + 0.2; now() < end;) YieldProcessor();
    }
    ReleaseDC(static_cast<HWND>(window), dc);
    return 0;
}

// A device that draws with the processor (WARP), with a small window and a chain of its own that flips.
struct Software {
    HDC dc = nullptr;
    ID3D11Device* d = nullptr;
    ID3D11DeviceContext* c = nullptr;
    IDXGISwapChain* sc = nullptr;
    HRESULT make() {
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferDesc.Width = sd.BufferDesc.Height = 64;
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.OutputWindow = CreateWindowA("static", "ahead warp", WS_POPUP | WS_VISIBLE, 400, 400, 64, 64, nullptr, nullptr, nullptr, nullptr);
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        dc = GetDC(sd.OutputWindow);
        return D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &d, nullptr, &c);
    }
    // One frame of one colour, and whether the window has it when the present returns.
    bool shows(float r, float g, float b) {
        ID3D11Texture2D* t = nullptr;
        ID3D11RenderTargetView* v = nullptr;
        if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&t))) || FAILED(d->CreateRenderTargetView(t, nullptr, &v))) return false;
        const float colour[4] = {r, g, b, 1};
        c->ClearRenderTargetView(v, colour);
        v->Release();
        t->Release();
        return SUCCEEDED(sc->Present(0, 0)) && GetPixel(dc, 32, 32) == RGB(int(r * 255), int(g * 255), int(b * 255));
    }
};

static double median(std::vector<double> v, double part = 0.5) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(double(v.size()) * part))];
}

int main(int argc, char** argv) {
    double cpu = 8, gpu = 8;
    int w = 0, h = 0, frames = 200, interval = 0, buffers = 2, passes = -1, seconds = 0, rest = 0;
    bool blt = false, numbers = false, warp = false, lost = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (!strncmp(a, "cpu=", 4)) cpu = atof(a + 4);
        else if (!strncmp(a, "gpu=", 4)) gpu = atof(a + 4);
        else if (!strncmp(a, "w=", 2)) w = atoi(a + 2);
        else if (!strncmp(a, "h=", 2)) h = atoi(a + 2);
        else if (!strncmp(a, "frames=", 7)) frames = atoi(a + 7);
        else if (!strncmp(a, "seconds=", 8)) seconds = atoi(a + 8);
        else if (!strncmp(a, "rest=", 5)) rest = atoi(a + 5);
        else if (!strncmp(a, "interval=", 9)) interval = atoi(a + 9);
        else if (!strncmp(a, "buffers=", 8)) buffers = atoi(a + 8);
        else if (!strncmp(a, "passes=", 7)) passes = atoi(a + 7);
        else if (!strcmp(a, "blt")) blt = true;
        else if (!strcmp(a, "numbers")) numbers = true;
        else if (!strcmp(a, "warp")) warp = true;
        else if (!strcmp(a, "lost")) lost = true;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_per_ms = 1000.0 / double(f.QuadPart);

    if (!w) w = GetSystemMetrics(SM_CXSCREEN);
    if (!h) h = GetSystemMetrics(SM_CYSCREEN);
    HWND window = CreateWindowA("static", "ahead", WS_POPUP | WS_VISIBLE, 0, 0, w, h, nullptr, nullptr, nullptr, nullptr);
    RECT r;
    GetClientRect(window, &r);
    w = r.right, h = r.bottom;

    ID3D11Device* d = nullptr;
    ID3D11DeviceContext* c = nullptr;
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* ad = nullptr;
    IDXGIFactory2* fa = nullptr;
    IDXGISwapChain1* sc = nullptr;
    ID3DBlob *vb = nullptr, *pb = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11BlendState* add = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    if (SUCCEEDED(hr)) hr = d->QueryInterface(IID_PPV_ARGS(&dx));
    if (SUCCEEDED(hr)) hr = dx->GetAdapter(&ad);
    if (SUCCEEDED(hr)) hr = ad->GetParent(IID_PPV_ARGS(&fa));
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Width = UINT(w), sd.Height = UINT(h);
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = UINT(blt ? std::min(buffers, 1) : std::max(buffers, 2));
    sd.SwapEffect = blt ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (SUCCEEDED(hr)) hr = fa->CreateSwapChainForHwnd(d, window, &sd, nullptr, nullptr, &sc);
    if (SUCCEEDED(hr)) hr = D3DCompile(kShaders, sizeof kShaders - 1, nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, nullptr);
    if (SUCCEEDED(hr)) hr = D3DCompile(kShaders, sizeof kShaders - 1, nullptr, nullptr, nullptr, "ps", "ps_4_0", 0, 0, &pb, nullptr);
    if (SUCCEEDED(hr)) hr = d->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
    if (SUCCEEDED(hr)) hr = d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps);
    D3D11_BUFFER_DESC bd = {sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = d->CreateBuffer(&bd, nullptr, &cb);
    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if (SUCCEEDED(hr)) hr = d->CreateBlendState(&blend, &add);
    if (FAILED(hr)) {
        printf("no scene: %08lx\n", hr);
        return 1;
    }

    UINT frame = 0, rounds = 32;
    std::vector<double> called(65536), returned(65536), drawing, pumping;
    auto show = [&](int with, double work) {  // one frame: the processor's part, the GPU's, the present
        spin(work);
        const double from = now();
        ID3D11Texture2D* b = nullptr;
        ID3D11RenderTargetView* v = nullptr;
        if (FAILED(hr = sc->GetBuffer(0, IID_PPV_ARGS(&b))) || FAILED(hr = d->CreateRenderTargetView(b, nullptr, &v))) return;
        const D3D11_VIEWPORT vp = {0, 0, float(w), float(h), 0, 1};
        c->OMSetRenderTargets(1, &v, nullptr);
        c->RSSetViewports(1, &vp);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs, nullptr, 0);
        c->PSSetShader(ps, nullptr, 0);
        c->PSSetConstantBuffers(0, 1, &cb);
        ++frame;
        for (int i = 0; i <= with; ++i) {
            const Constants k = {frame, i < with ? rounds : 4, i == with, 0, float(w), float(h), {}};
            c->UpdateSubresource(cb, 0, nullptr, &k, 0, 0);
            c->OMSetBlendState(i < with ? add : nullptr, nullptr, ~0u);
            c->Draw(3, 0);
        }
        v->Release();
        b->Release();
        called[frame] = now();
        drawing.push_back(called[frame] - from);
        hr = sc->Present(UINT(interval), 0);
        returned[frame] = now();
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        pumping.push_back(now() - returned[frame]);
    };
    auto frame_ms = [&](int with, int count, double work, double until = 0) {
        std::vector<double> t;
        for (int i = -3; (until ? now() < until && frame < 65000 : i < count) && SUCCEEDED(hr); ++i) {
            const double before = returned[frame];
            show(with, work);
            if (i >= 0) t.push_back(returned[frame] - before);
        }
        return t;
    };

    if (warp || lost) {
        Software s;
        if (FAILED(hr = s.make())) {
            printf("no WARP: %08lx\n", hr);
            return 1;
        }
        if (lost) {
            for (const double end = now() + 30000; SUCCEEDED(hr) && now() < end;) show(0, 2);
            printf("the GPU's device: %08lx\n", hr);
            printf("WARP's frame after that: %s\n", s.shows(0, 1, 0) ? "shown" : "missing");
            return 0;
        }
        HDC dc = GetDC(window);
        auto arrived = [&] {  // waits for the GPU's last frame in its window: how long it took from its present
            while (number_at(dc) != int(frame & 0xFFFF) && now() - called[frame] < 5000) Sleep(1);
            return now() - called[frame];
        };
        // A frame that takes the GPU a good while, and WARP's beside it: that one is ready, and must not wait for the GPU's.
        frame_ms(0, 0, 0);  // the window paints itself once, over the first frame
        int heavy = 8;
        double gpu_ms = 0;
        do show(heavy *= 2, 0), gpu_ms = arrived();
        while (gpu_ms < 150 && heavy < 4096 && SUCCEEDED(hr));
        const bool alone = s.shows(0, 1, 0);
        show(heavy, 0);
        const double from = now();
        const bool beside = s.shows(1, 0, 1);
        const double warp_ms = now() - from;
        // Where even that many passes are short work for the GPU, there is nothing to tell by.
        printf("WARP's frame beside the GPU's: %s\n", !alone || !beside || gpu_ms >= 5000 || arrived() >= 5000 ? "missing"
               : gpu_ms < 150 || warp_ms * 2 < gpu_ms ? "at once" : "after the GPU's");
        if (numbers) printf("    the GPU's frame took %.1f ms with %d passes, WARP's beside it %.1f ms\n", gpu_ms, heavy, warp_ms);
        return 0;
    }

    // How many passes take the GPU that long: from two measurements with an idle processor.
    double one = 0, base = 0;
    if (passes < 0) {
        for (;;) {
            const double few = median(frame_ms(1, 12, 0)), many = median(frame_ms(9, 12, 0));
            one = (many - few) / 8, base = few - one;
            if (one < 1.5 || rounds <= 2) break;
            rounds /= 2;
        }
        passes = one > 0.01 ? std::max(0, int(std::lround((gpu - base) / one))) : 0;
        // A GPU that changes its clock meanwhile makes one pass look like nothing, and then there are far too many of them.
        for (int i = 0; i < 6 && passes > 0; ++i) {
            const double is = median(frame_ms(passes, 6, 0));
            if (is < gpu * 1.5) break;
            passes = int(passes * gpu / is);
        }
    }
    const double gpu_is = median(frame_ms(passes, 20, 0));

    drawing.clear(), pumping.clear();
    HANDLE watcher = CreateThread(nullptr, 0, watch, window, 0, nullptr);
    const UINT first = frame + 1;
    const std::vector<double> times = frame_ms(passes, frames, cpu, seconds ? now() + seconds * 1000.0 : 0);
    const LONG reads = g_reads;  // of the other thread, while frames came
    const double took = now() - returned[first + 2];  // without the three that frame_ms leaves out

    // The last frame has to arrive by itself, and be the picture that was drawn.
    HDC dc = GetDC(window);
    bool shown = false;
    for (const double end = now() + 2000; !(shown = number_at(dc) == int(frame & 0xFFFF)) && now() < end;) Sleep(1);
    InterlockedExchange(&g_stop, 1);
    WaitForSingleObject(watcher, INFINITE);
    int wrong = 0;
    for (int i = 0; i < 16; ++i) wrong += GetPixel(dc, i * 16 + 8, 16) != ((frame >> (15 - i)) & 1 ? 0xFFFFFFu : 0u);
    wrong += GetPixel(dc, w - 16, 16) != 0xFF0000u;
    wrong += GetPixel(dc, 16, h - 16) != 0x00FF00u;
    wrong += GetPixel(dc, w - 8, h - 8) != 0x0000FFu;
    wrong += GetPixel(dc, w - 24, h - 24) == 0x0000FFu;
    ReleaseDC(window, dc);

    std::vector<double> calls, delays;
    for (UINT n = first + 3; n <= frame; ++n) {
        calls.push_back(returned[n] - called[n]);
        if (g_seen[n] > 0) delays.push_back(g_seen[n] - called[n]);
    }
    const double mid = median(times);
    printf("result: %lx\n", hr);
    printf("last frame: %s\n", shown ? "shown" : "missing");
    printf("picture: %s\n", wrong ? "wrong" : "right");
    printf("order: %s\n", g_back ? "mixed" : "kept");
    // Where the GPU is much the slower one there is little to gain, and nothing to tell by. Beside other work the GPU's part takes
    // longer than it did alone before these frames: then it is the time that a frame took from its present to the window.
    if (cpu * 2 >= gpu) printf("processor and GPU: %s\n", mid < 0.8 * (cpu + std::max(gpu_is, median(delays))) ? "side by side" : "in turns");
    // A frame that is recorded while the one before is drawn must not wait for it: it would be seen a frame later.
    printf("a frame is seen: %s\n", delays.size() * 2 < calls.size() ? "not at all" : median(delays) < 1.5 * mid ? "as soon as it is drawn" : "a frame later");
    if (numbers) {
        printf("    %dx%d, %s, %u buffers, interval %d; processor %.1f ms, GPU %.1f ms (%d passes of %.2f ms, %u rounds, rest %.2f)\n", w, h, blt ? "blt" : "flip",
               sd.BufferCount, interval, cpu, gpu_is, passes, one, rounds, base);
        printf("    %d frames in %.3f s: %.1f a second\n", int(times.size()), took / 1000, double(times.size()) * 1000 / took);
        printf("    frame: median %.2f ms, slowest 1 %% from %.2f ms, slowest %.2f ms\n", mid, median(times, 0.99), median(times, 1));
        printf("    drawing calls: median %.2f ms; present call: median %.2f ms; messages: median %.2f ms\n", median(drawing), median(calls), median(pumping));
        printf("    from the present call to the window: median %.2f ms, slowest 1 %% from %.2f ms, %d of %d frames seen, %ld out of order\n", median(delays),
               median(delays, 0.99), int(delays.size()), int(calls.size()), g_back);
        printf("    the other thread read the window %.0f times a second\n", reads * 1000.0 / (returned[frame] - returned[first - 1]));
    }
    Sleep(DWORD(rest) * 1000);
    return 0;
}
