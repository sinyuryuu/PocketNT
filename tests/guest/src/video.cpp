// What a video player asks of Direct3D: a device for video, its video interface, what it can decode and convert, and the
// calls Direct3D 11.1 added: a part of a view cleared, and constants from the middle of a buffer.
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <stdio.h>
#pragma comment(lib, "d3d11")
#pragma comment(lib, "d3dcompiler_47")

static const char kShaders[] =
    "cbuffer c { float4 color; };"
    "float4 vs(uint i : SV_VertexID) : SV_Position { float2 p[3] = {float2(-1, -1), float2(-1, 3), float2(3, -1)}; return float4(p[i], 0, 1); }"
    "float4 ps(float4 p : SV_Position) : SV_Target { return color; }";

static unsigned pixel(ID3D11DeviceContext* c, ID3D11Resource* from, ID3D11Resource* to, int x, int y) {
    c->CopyResource(to, from);
    D3D11_MAPPED_SUBRESOURCE m;
    if (c->Map(to, 0, D3D11_MAP_READ, 0, &m)) return ~0u;
    unsigned v = *(unsigned*)((char*)m.pData + y * m.RowPitch + x * 4);
    c->Unmap(to, 0);
    return v & 0xFFFFFF;  // blue, green, red
}

// Pictures as decoders make them: the brightness of all pixels, then the two colours of every four.
static void planes(ID3D11Device* d, ID3D11DeviceContext* c, DXGI_FORMAT format, const char* name) {
    static const char kPicture[] =
        "Texture2D<float> y; Texture2D<float2> uv;"
        "float4 ps(float4 p : SV_Position) : SV_Target { return float4(y.Load(int3(p.xy, 0)), uv.Load(int3(p.xy / 2, 0)), 1); }";
    const bool deep = format != DXGI_FORMAT_NV12;
    const UINT w = 32, h = 16, bytes = deep ? 2 : 1, row = w * bytes + 24;
    static unsigned char picture[4096];
    auto put = [&](UINT pitch, unsigned char* to, UINT x, UINT y, unsigned v) {
        if (deep) *(unsigned short*)(to + y * pitch + x * 2) = (unsigned short)(v << 8);
        else to[y * pitch + x] = (unsigned char)v;
    };
    auto fill = [&](UINT pitch, unsigned char* to, unsigned add) {
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x) put(pitch, to, x, y, 0x20 + x + y + add);
        for (UINT y = 0; y < h / 2; ++y)
            for (UINT x = 0; x < w; ++x) put(pitch, to, x, h + y, (x & 1 ? 0xC0 : 0x60) + y + add);
    };
    ID3DBlob *vb = 0, *pb = 0;
    D3DCompile(kShaders, sizeof kShaders - 1, 0, 0, 0, "vs", "vs_4_0", 0, 0, &vb, 0);
    D3DCompile(kPicture, sizeof kPicture - 1, 0, 0, 0, "ps", "ps_4_0", 0, 0, &pb, 0);
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    d->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), 0, &vs);
    d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), 0, &ps);
    D3D11_TEXTURE2D_DESC t = {w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *to, *read, *kinds[4] = {}, *back = 0;
    d->CreateTexture2D(&t, 0, &to);
    t.Usage = D3D11_USAGE_STAGING, t.BindFlags = 0, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d->CreateTexture2D(&t, 0, &read);
    t.Format = format;
    HRESULT made = d->CreateTexture2D(&t, 0, &back);
    t.Usage = D3D11_USAGE_DEFAULT, t.BindFlags = D3D11_BIND_SHADER_RESOURCE, t.CPUAccessFlags = 0;
    fill(row, picture, 0);
    D3D11_SUBRESOURCE_DATA first = {picture, row};
    made |= d->CreateTexture2D(&t, &first, &kinds[0]);
    made |= d->CreateTexture2D(&t, 0, &kinds[1]);
    made |= d->CreateTexture2D(&t, 0, &kinds[2]);
    t.Usage = D3D11_USAGE_DYNAMIC, t.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    made |= d->CreateTexture2D(&t, 0, &kinds[3]);
    printf("%s: made %08lx\n", name, made);
    if (made) return;
    fill(row, picture, 1);
    c->UpdateSubresource(kinds[1], 0, 0, picture, row, 0);
    D3D11_MAPPED_SUBRESOURCE m;
    c->Map(kinds[3], 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    fill(m.RowPitch, (unsigned char*)m.pData, 3);
    c->Unmap(kinds[3], 0);
    c->CopyResource(kinds[2], kinds[0]);
    ID3D11RenderTargetView* view;
    d->CreateRenderTargetView(to, 0, &view);
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    c->OMSetRenderTargets(1, &view, 0);
    c->RSSetViewports(1, &vp);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs, 0, 0);
    c->PSSetShader(ps, 0, 0);
    static const char* const kNames[] = {"from the start", "written later", "a copy", "written by the processor"};
    for (int i = 0; i < 4; ++i) {
        ID3D11ShaderResourceView* in[2] = {};
        for (int k = 0; k < 2; ++k) {
            D3D11_SHADER_RESOURCE_VIEW_DESC v = {k ? deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM : deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D};
            v.Texture2D.MipLevels = 1;
            if (HRESULT r = d->CreateShaderResourceView(kinds[i], &v, &in[k])) printf("no view: %08lx\n", r);
        }
        c->PSSetShaderResources(0, 2, in);
        c->Draw(3, 0);
        printf("  %s: %06x %06x", kNames[i], pixel(c, to, read, 0, 0), pixel(c, to, read, 30, 15));
        c->CopyResource(back, kinds[i]);
        if (!c->Map(back, 0, D3D11_MAP_READ, 0, &m)) {
            auto* p = (unsigned char*)m.pData;
            printf(", in memory %02x %02x %02x\n", p[m.RowPitch * 15 + 30 * bytes + bytes - 1], p[m.RowPitch * (h + 7) + bytes - 1], p[m.RowPitch * (h + 7) + 2 * bytes - 1]);
            c->Unmap(back, 0);
        }
    }
    // A part of a picture, from memory the processor has written.
    D3D11_BOX box = {8, 4, 0, 16, 8, 1};
    fill(row, picture, 0x10);
    c->UpdateSubresource(kinds[1], 0, &box, picture, row, 0);
    ID3D11ShaderResourceView* in[2] = {};
    for (int k = 0; k < 2; ++k) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {k ? deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM : deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D};
        v.Texture2D.MipLevels = 1;
        d->CreateShaderResourceView(kinds[1], &v, &in[k]);
    }
    c->PSSetShaderResources(0, 2, in);
    c->Draw(3, 0);
    printf("  a part: brightness %02x, beside it %02x\n", pixel(c, to, read, 8, 4) >> 16, pixel(c, to, read, 7, 4) >> 16);
}

int main() {
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    D3D_FEATURE_LEVEL got = {};
    HRESULT r = D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &d, &got, &c);
    printf("a device for video: %08lx, feature level %x\n", r, got);
    if (r) return 1;
    ID3D11VideoDevice* v = 0;
    ID3D11VideoContext* vc = 0;
    printf("its video interface: %08lx, its context's: %08lx\n", d->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&v), c->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&vc));
    if (v) {
        UINT n = v->GetVideoDecoderProfileCount(), all = 0;
        for (UINT i = 0; i < n; ++i) {
            GUID g;
            all += v->GetVideoDecoderProfile(i, &g) == S_OK;
        }
        printf("every decoder profile can be read: %s\n", all == n ? "yes" : "no");
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC k = {D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {25, 1}, 64, 64, {25, 1}, 64, 64, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
        ID3D11VideoProcessorEnumerator* e = 0;
        r = v->CreateVideoProcessorEnumerator(&k, &e);
        printf("asking for a video processor ends well: %s\n", r == S_OK || FAILED(r) ? "yes" : "no");
        if (e) e->Release();
    }

    D3D11_TEXTURE2D_DESC t = {64, 64, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *to, *read;
    d->CreateTexture2D(&t, 0, &to);
    t.Usage = D3D11_USAGE_STAGING, t.BindFlags = 0, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d->CreateTexture2D(&t, 0, &read);
    ID3D11RenderTargetView* view;
    d->CreateRenderTargetView(to, 0, &view);
    ID3D11DeviceContext1* c1 = 0;
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1);
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = {};
    d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o);
    printf("part of a view cleared: %s, constants from an offset: %s\n", o.ClearView ? "yes" : "no", o.ConstantBufferOffsetting ? "yes" : "no");

    float red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
    c->ClearRenderTargetView(view, red);
    D3D11_RECT part = {16, 16, 32, 32};
    c1->ClearView(view, blue, &part, 1);
    printf("cleared red, a part blue: %06x %06x\n", pixel(c, to, read, 8, 8), pixel(c, to, read, 20, 20));

    ID3DBlob *vb = 0, *pb = 0;
    D3DCompile(kShaders, sizeof kShaders - 1, 0, 0, 0, "vs", "vs_4_0", 0, 0, &vb, 0);
    D3DCompile(kShaders, sizeof kShaders - 1, 0, 0, 0, "ps", "ps_4_0", 0, 0, &pb, 0);
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    d->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), 0, &vs);
    d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), 0, &ps);
    static float data[256] = {0, 1, 0, 1};  // green at the start, white at constant 16
    data[64] = data[65] = data[66] = data[67] = 1;
    D3D11_BUFFER_DESC b = {sizeof data, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA s = {data};
    ID3D11Buffer* cb;
    d->CreateBuffer(&b, &s, &cb);
    D3D11_VIEWPORT vp = {0, 0, 64, 64, 0, 1};
    c->OMSetRenderTargets(1, &view, 0);
    c->RSSetViewports(1, &vp);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs, 0, 0);
    c->PSSetShader(ps, 0, 0);
    c->PSSetConstantBuffers(0, 1, &cb);
    c->Draw(3, 0);
    unsigned start = pixel(c, to, read, 8, 8);
    UINT first = 16, count = 16;
    c1->PSSetConstantBuffers1(0, 1, &cb, &first, &count);
    c->Draw(3, 0);
    printf("constants from the start, from the middle: %06x %06x\n", start, pixel(c, to, read, 8, 8));
    c->PSSetConstantBuffers(0, 1, &cb);
    c->Draw(3, 0);
    printf("and from the start again: %06x\n", pixel(c, to, read, 8, 8));
    planes(d, c, DXGI_FORMAT_NV12, "NV12");
    return 0;
}
