// Textures that the processor maps: their rows begin at multiples of 64 bytes, whatever their width, and what is written
// there, given at the start or copied from another texture is where it belongs. The multiples are what drivers of GPUs do:
// WARP, which draws where there is no GPU, has rows of its own size, and only its bytes are looked at.
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>

typedef unsigned char u8;
static ID3D11Device* d;
static ID3D11DeviceContext* c;
static bool warp;
struct Kind { const char* name; DXGI_FORMAT format; UINT bytes, block; };
static u8 value(UINT level, UINT x, UINT y) { return u8(x * 7 + y * 13 + level * 50 + 1); }
static UINT row_of(const Kind& k, UINT w) { return (w + k.block - 1) / k.block * k.bytes; }
static UINT least(UINT v) { return v ? v : 1; }

static ID3D11Texture2D* make(const Kind& k, UINT w, UINT h, UINT levels, D3D11_USAGE usage, UINT cpu, const D3D11_SUBRESOURCE_DATA* first) {
    D3D11_TEXTURE2D_DESC t = {w, h, levels, 1, k.format, {1, 0}, usage, UINT(usage == D3D11_USAGE_STAGING ? 0 : D3D11_BIND_SHADER_RESOURCE), cpu, 0};
    ID3D11Texture2D* r = nullptr;
    HRESULT hr = d->CreateTexture2D(&t, first, &r);
    if (FAILED(hr)) printf("  CreateTexture2D: %08lx\n", hr);
    return r;
}
// How many bytes of a texture are not what was written, by way of a staging one if it is not one.
static int wrong(const Kind& k, ID3D11Texture2D* t, UINT w, UINT h, UINT levels, bool* even) {
    D3D11_TEXTURE2D_DESC a;
    t->GetDesc(&a);
    ID3D11Texture2D* s = a.Usage == D3D11_USAGE_STAGING ? t : make(k, w, h, levels, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ, nullptr);
    if (!s) return -1;
    if (s != t) c->CopyResource(s, t);
    int n = 0;
    for (UINT l = 0; l < levels; ++l) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(c->Map(s, l, D3D11_MAP_READ, 0, &m))) return -1;
        const UINT row = row_of(k, least(w >> l)), rows = (least(h >> l) + k.block - 1) / k.block;
        if ((m.RowPitch % 64 && !warp) || m.RowPitch < row) *even = false;
        for (UINT y = 0; y < rows; ++y)
            for (UINT x = 0; x < row; ++x) n += ((u8*)m.pData)[y * m.RowPitch + x] != value(l, x, y);
        c->Unmap(s, l);
    }
    if (s != t) s->Release();
    return n;
}
static void one(const Kind& k, UINT w, UINT h, UINT levels) {
    static u8 bytes[4][20000];
    D3D11_SUBRESOURCE_DATA first[4];
    for (UINT l = 0; l < levels; ++l) {
        const UINT row = row_of(k, least(w >> l)), rows = (least(h >> l) + k.block - 1) / k.block;
        for (UINT y = 0; y < rows; ++y)
            for (UINT x = 0; x < row; ++x) bytes[l][y * (row + 5) + x] = value(l, x, y);
        first[l] = {bytes[l], row + 5, 0};
    }
    bool even = true;
    int n[4] = {-1, -1, -1, -1};
    // As it was made, in memory and on the GPU.
    ID3D11Texture2D* s = make(k, w, h, levels, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, first);
    ID3D11Texture2D* g = make(k, w, h, levels, D3D11_USAGE_DEFAULT, 0, first);
    if (s) n[0] = wrong(k, s, w, h, levels, &even);
    if (g) n[1] = wrong(k, g, w, h, levels, &even);
    // Written while it was mapped, then copied to the GPU and back.
    ID3D11Texture2D* e = make(k, w, h, levels, D3D11_USAGE_DEFAULT, 0, nullptr);
    ID3D11Texture2D* m = make(k, w, h, levels, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_WRITE, nullptr);
    ID3D11Texture2D* y = levels == 1 ? make(k, w, h, 1, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE, nullptr) : nullptr;
    for (ID3D11Texture2D* t : {m, y}) {
        if (!t) continue;
        for (UINT l = 0; l < levels; ++l) {
            D3D11_MAPPED_SUBRESOURCE at;
            if (FAILED(c->Map(t, l, t == y ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE, 0, &at))) continue;
            if (at.RowPitch % 64 && !warp) even = false;
            const UINT row = row_of(k, least(w >> l)), rows = (least(h >> l) + k.block - 1) / k.block;
            for (UINT j = 0; j < rows; ++j) memcpy((u8*)at.pData + j * at.RowPitch, bytes[l] + j * (row + 5), row);
            c->Unmap(t, l);
        }
    }
    if (e && m) c->CopyResource(e, m), n[2] = wrong(k, e, w, h, levels, &even);
    n[3] = y ? wrong(k, y, w, h, 1, &even) : 0;
    printf(" %s, %ux%u, %u level%s: %s, wrong %d %d %d %d\n", k.name, w, h, levels, levels > 1 ? "s" : "", even ? "even" : "NOT EVEN", n[0], n[1], n[2], n[3]);
    for (ID3D11Texture2D* t : {s, g, e, m, y})
        if (t) t->Release();
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    if (FAILED(hr)) return printf("no device: %08lx\n", hr), 1;
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    DXGI_ADAPTER_DESC desc = {};
    if (SUCCEEDED(d->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter))) adapter->GetDesc(&desc);
    warp = desc.VendorId == 0x1414;
    const Kind kinds[] = {{"one byte", DXGI_FORMAT_R8_UNORM, 1, 1}, {"four bytes", DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1}, {"BGRA", DXGI_FORMAT_B8G8R8A8_UNORM, 4, 1},
                          {"twelve bytes", DXGI_FORMAT_R32G32B32_UINT, 12, 1}, {"sixteen bytes", DXGI_FORMAT_R32G32B32A32_UINT, 16, 1}};
    for (const Kind& k : kinds) one(k, 43, 9, 1), one(k, 45, 21, 4), one(k, 64, 8, 1), one(k, 1, 1, 1);
}
