// Copies between memory and what a program draws on: no bit of them changes, whatever part, level, layer or size it is, and a picture in
// Windows' usual order of colours (B8G8R8A8) takes no longer than one in the other (R8G8B8A8). With one of Adreno's drivers every copy
// of the first kind took several milliseconds of the processor's time, and a program that showed two things had no 60 frames a second.
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

static ID3D11Device* dev;
static ID3D11DeviceContext* ctx;
static double ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000 / double(f.QuadPart);
}
static UINT next_number() {
    static UINT x = 12345;
    return x ^= x << 13, x ^= x >> 17, x ^= x << 5;
}
static ID3D11Texture2D* texture(DXGI_FORMAT format, UINT w, UINT h, UINT mips, UINT layers, bool staging) {
    D3D11_TEXTURE2D_DESC d{w, h, mips, layers, format, {1, 0}, staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT, UINT(staging ? 0 : D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE), UINT(staging ? D3D11_CPU_ACCESS_READ : 0), 0};
    ID3D11Texture2D* t = nullptr;
    dev->CreateTexture2D(&d, nullptr, &t);
    return t;
}

// Parts of it are written in any order, and all of it is read back and compared with what the program remembers.
static int wrong(DXGI_FORMAT format, UINT w, UINT h, UINT mips, UINT layers) {
    ID3D11Texture2D *t = texture(format, w, h, mips, layers, false), *s = texture(format, w, h, mips, layers, true);
    if (!t || !s) return -1;
    std::vector<std::vector<UINT>> have(mips * layers);
    for (UINT i = 0; i < mips * layers; ++i) have[i].assign(size_t(std::max(1u, w >> i % mips)) * std::max(1u, h >> i % mips), 0);
    for (int k = 0; k < 40; ++k) {
        const UINT sub = next_number() % (mips * layers), sw = std::max(1u, w >> sub % mips), sh = std::max(1u, h >> sub % mips);
        const UINT l = next_number() % sw, u = next_number() % sh, pw = 1 + next_number() % (sw - l), ph = 1 + next_number() % (sh - u), pitch = pw + next_number() % 8;
        std::vector<UINT> in(size_t(pitch) * ph);
        for (UINT& p : in) p = next_number();
        const D3D11_BOX b{l, u, 0, l + pw, u + ph, 1};
        ctx->UpdateSubresource(t, sub, &b, in.data(), pitch * 4, 0);
        for (UINT y = 0; y < ph; ++y) std::copy_n(in.data() + size_t(y) * pitch, pw, have[sub].data() + size_t(u + y) * sw + l);
    }
    ctx->CopyResource(s, t);
    int bad = 0;
    for (UINT i = 0; i < mips * layers; ++i) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(s, i, D3D11_MAP_READ, 0, &m))) return -1;
        const UINT sw = std::max(1u, w >> i % mips), sh = std::max(1u, h >> i % mips);
        for (UINT y = 0; y < sh; ++y) bad += memcmp(static_cast<BYTE*>(m.pData) + size_t(y) * m.RowPitch, have[i].data() + size_t(y) * sw, sw * 4) != 0;
        ctx->Unmap(s, i);
    }
    s->Release(), t->Release();
    return bad;
}

// What a picture takes from the GPU's memory to the program's, in the middle of many.
static double cost(DXGI_FORMAT format) {
    ID3D11Texture2D *t = texture(format, 1920, 1080, 1, 1, false), *s = texture(format, 1920, 1080, 1, 1, true);
    ID3D11RenderTargetView* v = nullptr;
    dev->CreateRenderTargetView(t, nullptr, &v);
    std::vector<double> all;
    for (int k = -5; k < 40; ++k) {
        const float c[4] = {k & 1 ? 1.f : 0.f, 0.5f, 0, 1};
        ctx->ClearRenderTargetView(v, c);
        const double from = ms();
        ctx->CopyResource(s, t);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) ctx->Unmap(s, 0);
        if (k >= 0) all.push_back(ms() - from);
        Sleep(4);
    }
    v->Release(), s->Release(), t->Release();
    std::sort(all.begin(), all.end());
    return all[all.size() / 2];
}

int main(int argc, char**) {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
        return puts("no device"), 1;
    const struct { const char* name; DXGI_FORMAT format; } kinds[] = {{"B8G8R8A8", DXGI_FORMAT_B8G8R8A8_UNORM}, {"B8G8R8A8, sRGB", DXGI_FORMAT_B8G8R8A8_UNORM_SRGB}, {"B8G8R8A8, no type", DXGI_FORMAT_B8G8R8A8_TYPELESS},
                                                                      {"R8G8B8A8", DXGI_FORMAT_R8G8B8A8_UNORM}};
    for (auto& k : kinds) {
        int bad = 0;
        for (UINT w : {300u, 64u, 1000u, 17u})  // larger and smaller than the one before
            bad |= wrong(k.format, w, w * 3 / 4 + 1, 1, 1) | wrong(k.format, w, w / 2 + 3, 4, 3);
        printf("%s: %s\n", k.name, bad ? "changed on the way" : "every bit as written");
    }
    double usual = 1e9, other = 1e9;
    for (int k = 0; k < 2; ++k) usual = std::min(usual, cost(DXGI_FORMAT_B8G8R8A8_UNORM)), other = std::min(other, cost(DXGI_FORMAT_R8G8B8A8_UNORM));
    if (argc > 1) printf("%.2f ms and %.2f ms\n", usual, other);
    printf("the usual order takes as long as the other: %s\n", usual < other * 1.8 + 0.5 ? "yes" : "no");
}
