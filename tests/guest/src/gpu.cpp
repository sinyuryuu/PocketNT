// Draws the same scenes with WARP and with the GPU's driver and compares what comes out.
//   gpu.exe [scene] [-v]
//   gpu.exe -b    how long a frame takes with each, without showing it
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
static const UINT S = 128;  // the side of the target
static const char* g_where = "";
static bool g_failed;
#define CK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("    %s: %s: %08lx\n", g_where, #x, hr_); fflush(stdout); g_failed = true; return; } } while (0)
#define CK0(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("    %s: %s: %08lx\n", g_where, #x, hr_); fflush(stdout); g_failed = true; return 0; } } while (0)

struct Out {
    u8 pixels[S * S * 4];
    unsigned numbers[64];
    int count;
    void number(unsigned n) { if (count < 64) numbers[count++] = n; }
};
struct Dev {
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    ID3D11Texture2D* target;
    ID3D11RenderTargetView* rtv;
};

static const char kCommon[] =
    "struct V { float4 p : SV_Position; float2 t : T; float4 c : C; };\n"
    "cbuffer K : register(b0) { float4 k0, k1, k2, k3; };\n"
    // The whole target from three vertices, and small triangles from the vertex id.
    "V full(uint i : SV_VertexID) { V o; float2 q = float2((i << 1) & 2, i & 2); o.t = q; o.p = float4(q * float2(2, -2) + float2(-1, 1), k0.w, 1); o.c = k1; return o; }\n"
    "V fed(float3 p : POSITION, float2 t : T, float4 c : C) { V o; o.p = float4(p, 1); o.t = t; o.c = c; return o; }\n"
    "float4 color(V i) : SV_Target { return i.c; }\n";

static ID3DBlob* compile(const char* extra, const char* entry, const char* profile) {
    static char all[16384];
    snprintf(all, sizeof all, "%s%s", kCommon, extra);
    ID3DBlob *b = 0, *e = 0;
    if (FAILED(D3DCompile(all, strlen(all), 0, 0, 0, entry, profile, 0, 0, &b, &e))) {
        printf("    %s: %s\n", g_where, e ? (char*)e->GetBufferPointer() : "?");
        g_failed = true;
    }
    return b;
}
#define SHADER(Kind)                                                                                    \
    static ID3D11##Kind##Shader* make##Kind(Dev& v, const char* x, const char* e, const char* p) {      \
        ID3DBlob* b = compile(x, e, p);                                                                 \
        ID3D11##Kind##Shader* s = 0;                                                                    \
        if (b) CK0(v.d->Create##Kind##Shader(b->GetBufferPointer(), b->GetBufferSize(), 0, &s));        \
        return s;                                                                                       \
    }
SHADER(Vertex) SHADER(Pixel) SHADER(Geometry) SHADER(Hull) SHADER(Domain) SHADER(Compute)

static ID3D11Buffer* buffer(Dev& v, const void* data, UINT size, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT misc = 0, UINT stride = 0) {
    D3D11_BUFFER_DESC b = {size, usage, bind, usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : usage == D3D11_USAGE_STAGING ? D3D11_CPU_ACCESS_READ : 0u, misc, stride};
    D3D11_SUBRESOURCE_DATA s = {data, 0, 0};
    ID3D11Buffer* r = 0;
    CK0(v.d->CreateBuffer(&b, data ? &s : 0, &r));
    return r;
}
static void constants(Dev& v, float a = 0, float b = 0, float c = 0, float z = 0, float r = 1, float g = 1, float bl = 1, float al = 1) {
    float k[16] = {a, b, c, z, r, g, bl, al};
    ID3D11Buffer* cb = buffer(v, k, sizeof k, D3D11_BIND_CONSTANT_BUFFER);
    v.c->VSSetConstantBuffers(0, 1, &cb), v.c->PSSetConstantBuffers(0, 1, &cb), v.c->GSSetConstantBuffers(0, 1, &cb);
    v.c->HSSetConstantBuffers(0, 1, &cb), v.c->DSSetConstantBuffers(0, 1, &cb), v.c->CSSetConstantBuffers(0, 1, &cb);
    cb->Release();
}
static void viewport(Dev& v, float w = S, float h = S) {
    D3D11_VIEWPORT p = {0, 0, w, h, 0, 1};
    v.c->RSSetViewports(1, &p);
}
static void shaders(Dev& v, const char* extra, const char* vs, const char* ps, const char* model = "5_0") {
    char a[8], b[8];
    snprintf(a, 8, "vs_%s", model), snprintf(b, 8, "ps_%s", model);
    v.c->VSSetShader(vs ? makeVertex(v, extra, vs, a) : 0, 0, 0);
    v.c->PSSetShader(ps ? makePixel(v, extra, ps, b) : 0, 0, 0);
    v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
static void sampler(Dev& v, D3D11_FILTER f, D3D11_TEXTURE_ADDRESS_MODE a, D3D11_COMPARISON_FUNC cmp = D3D11_COMPARISON_NEVER) {
    D3D11_SAMPLER_DESC s = {f, a, a, a, 0, 4, cmp, {1, 0.5f, 0, 1}, 0, 1000};
    ID3D11SamplerState* o = 0;
    CK(v.d->CreateSamplerState(&s, &o));
    v.c->PSSetSamplers(0, 1, &o), v.c->CSSetSamplers(0, 1, &o);
}
struct Vertex { float p[3], t[2], c[4]; };
static void feed(Dev& v, const Vertex* q, UINT n) {
    ID3DBlob* b = compile("", "fed", "vs_5_0");
    D3D11_INPUT_ELEMENT_DESC e[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0}, {"T", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12}, {"C", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20}};
    ID3D11InputLayout* l = 0;
    CK(v.d->CreateInputLayout(e, 3, b->GetBufferPointer(), b->GetBufferSize(), &l));
    v.c->IASetInputLayout(l);
    ID3D11Buffer* vb = buffer(v, q, n * sizeof *q, D3D11_BIND_VERTEX_BUFFER);
    UINT stride = sizeof *q, zero = 0;
    v.c->IASetVertexBuffers(0, 1, &vb, &stride, &zero);
}
static unsigned g_seed;
static u8 noise() { g_seed = g_seed * 1103515245 + 12345; return u8(g_seed >> 16); }
static ID3D11Texture2D* texture(Dev& v, UINT w, UINT h, DXGI_FORMAT f, UINT mips, UINT layers, UINT bind, const D3D11_SUBRESOURCE_DATA* data, UINT misc = 0, UINT samples = 1) {
    D3D11_TEXTURE2D_DESC t = {w, h, mips, layers, f, {samples, 0}, D3D11_USAGE_DEFAULT, bind, 0, misc};
    ID3D11Texture2D* r = 0;
    CK0(v.d->CreateTexture2D(&t, data, &r));
    return r;
}
static ID3D11ShaderResourceView* srv(Dev& v, ID3D11Resource* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* d = 0) {
    ID3D11ShaderResourceView* s = 0;
    CK0(v.d->CreateShaderResourceView(r, d, &s));
    v.c->PSSetShaderResources(0, 1, &s), v.c->CSSetShaderResources(0, 1, &s);
    return s;
}
static void checker(u8* p, UINT w, UINT h) {
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x, p += 4) p[0] = u8(x * 255 / w), p[1] = u8(y * 255 / h), p[2] = ((x ^ y) & 8) ? 220 : 30, p[3] = u8(255 - x * 128 / w);
}
static void read_buffer(Dev& v, ID3D11Buffer* b, Out& o, UINT n) {
    D3D11_BUFFER_DESC d;
    b->GetDesc(&d);
    ID3D11Buffer* s = buffer(v, 0, d.ByteWidth, 0, D3D11_USAGE_STAGING);
    v.c->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(s, 0, D3D11_MAP_READ, 0, &m));
    for (UINT i = 0; i < n; ++i) o.number(((unsigned*)m.pData)[i]);
    v.c->Unmap(s, 0);
}

// --- the scenes ---

static void gradient(Dev& v, Out&) {
    static const Vertex q[] = {{{0, .8f, 0}, {0, 0}, {1, 0, 0, 1}}, {{.7f, -.5f, 0}, {0, 0}, {0, 1, 0, 1}}, {{-.7f, -.5f, 0}, {0, 0}, {0, 0, 1, 1}}};
    shaders(v, "", "fed", "color");
    feed(v, q, 3);
    v.c->Draw(3, 0);
}
static const char kTexture[] = "Texture2D<float4> t : register(t0); SamplerState s : register(s0);\n"
    "float4 tex(V i) : SV_Target { return t.Sample(s, i.t * k0.x + k0.y); }\n"
    "float4 lod(V i) : SV_Target { return t.SampleLevel(s, i.t, k0.x); }\n"
    "float4 load(V i) : SV_Target { uint w, h, m; t.GetDimensions(0, w, h, m); return t.Load(int3(i.t * float2(w, h), 0)) * float4(1, 1, 1, m / 8.0); }\n"
    "float4 gath(V i) : SV_Target { return t.GatherGreen(s, i.t, int2(1, -1)); }\n"
    "void two(V i, out float4 a : SV_Target0, out float4 b : SV_Target1) { a = t.Sample(s, i.t); b = i.c.wwww; }\n";
static void sample(Dev& v, DXGI_FORMAT f, D3D11_FILTER filter, D3D11_TEXTURE_ADDRESS_MODE a, const char* ps, float scale, float shift) {
    static u8 p[64 * 64 * 4];
    checker(p, 64, 64);
    D3D11_SUBRESOURCE_DATA d = {p, 256, 0};
    ID3D11Texture2D* t = texture(v, 64, 64, f, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d);
    if (!t) return;
    srv(v, t);
    sampler(v, filter, a);
    shaders(v, kTexture, "full", ps);
    constants(v, scale, shift);
    v.c->Draw(3, 0);
}
static void point(Dev& v, Out&) { sample(v, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, "tex", 1, 0); }
static void linear(Dev& v, Out&) { sample(v, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_MIRROR, "tex", 2.3f, -.4f); }
static void border(Dev& v, Out&) { sample(v, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_BORDER, "tex", 1.5f, -.25f); }
static void srgb(Dev& v, Out&) { sample(v, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, "tex", 1, 0); }
static void four_bits(Dev& v, Out&) { sample(v, DXGI_FORMAT_B4G4R4A4_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, "tex", 1, 0); }
static void load(Dev& v, Out&) { sample(v, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, "load", 1, 0); }
static void gather(Dev& v, Out&) { sample(v, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, "gath", 1, 0); }
static void mips(Dev& v, Out&) {
    static u8 p[64 * 64 * 4];
    checker(p, 64, 64);
    ID3D11Texture2D* t = texture(v, 64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS);
    if (!t) return;
    v.c->UpdateSubresource(t, 0, 0, p, 256, 0);
    v.c->GenerateMips(srv(v, t));
    sampler(v, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP);
    shaders(v, kTexture, "full", "lod");
    constants(v, 2);
    v.c->Draw(3, 0);
}
template <int F, int Bytes> static void blocks(Dev& v, Out&) {
    static u8 p[16 * 16 * 16];
    g_seed = 77;
    for (UINT i = 0; i < sizeof p; ++i) p[i] = noise();
    if (F == DXGI_FORMAT_BC7_UNORM)
        for (UINT i = 0; i < 256; ++i) p[i * 16] = u8((p[i * 16] | 1) << (i % 8));  // every mode as often
    if (F == DXGI_FORMAT_BC6H_UF16)
        for (UINT i = 0; i < 256; ++i) {
            static const u8 m[14] = {0, 1, 2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15};
            p[i * 16] = (p[i * 16] & ~(m[i % 14] < 2 ? 3 : 31)) | m[i % 14];
        }
    D3D11_SUBRESOURCE_DATA d = {p, 16 * Bytes, 0};
    ID3D11Texture2D* t = texture(v, 64, 64, (DXGI_FORMAT)F, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d);
    if (!t) return;
    srv(v, t);
    shaders(v, "Texture2D<float4> t : register(t0); float4 x(V i) : SV_Target { float4 c = t.Load(int3(i.t * 64, 0)); return k0.x > 0 ? float4(c.rgb / (1 + c.rgb), 1) : c; }", "full", "x");
    constants(v, F == DXGI_FORMAT_BC6H_UF16);
    v.c->Draw(3, 0);
}
static const Vertex kTwo[] = {{{-.9f, -.9f, .2f}, {0, 0}, {1, 0, 0, .5f}}, {{0, .9f, .8f}, {0, 1}, {1, 1, 0, .5f}}, {{.9f, -.9f, .2f}, {1, 0}, {1, 0, 1, .5f}},
                              {{-.9f, .7f, .3f}, {0, 0}, {0, 0, 1, .75f}}, {{.9f, .7f, .7f}, {0, 1}, {0, 1, 1, .75f}}, {{0, -.9f, .5f}, {1, 0}, {0, 1, 0, .75f}}};
static ID3D11Texture2D* depth_buffer(Dev& v, DXGI_FORMAT f, DXGI_FORMAT view, UINT bind, UINT samples = 1, ID3D11RenderTargetView* to = 0) {
    ID3D11Texture2D* t = texture(v, S, S, f, 1, 1, D3D11_BIND_DEPTH_STENCIL | bind, 0, 0, samples);
    if (!t) return 0;
    D3D11_DEPTH_STENCIL_VIEW_DESC d = {view, samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D};
    ID3D11DepthStencilView* z = 0;
    CK0(v.d->CreateDepthStencilView(t, &d, &z));
    v.c->ClearDepthStencilView(z, D3D11_CLEAR_DEPTH | (view == DXGI_FORMAT_D24_UNORM_S8_UINT ? D3D11_CLEAR_STENCIL : 0), 1, 3);
    v.c->OMSetRenderTargets(1, to ? &to : &v.rtv, z);
    return t;
}
static void depth(Dev& v, Out&) {
    depth_buffer(v, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT, 0);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->Draw(6, 0);
}
static void stencil(Dev& v, Out&) {
    depth_buffer(v, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_D24_UNORM_S8_UINT, 0);
    D3D11_DEPTH_STENCILOP_DESC up = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_ALWAYS}, eq = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_EQUAL};
    D3D11_DEPTH_STENCIL_DESC a = {FALSE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS, TRUE, 255, 255, up, up}, b = a;
    b.FrontFace = b.BackFace = eq;
    ID3D11DepthStencilState *sa = 0, *sb = 0;
    CK(v.d->CreateDepthStencilState(&a, &sa));
    CK(v.d->CreateDepthStencilState(&b, &sb));
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->OMSetDepthStencilState(sa, 0);
    v.c->Draw(6, 0);
    v.c->OMSetDepthStencilState(sb, 5);  // where both were
    shaders(v, "", "full", "color");
    constants(v, 0, 0, 0, 0, 1, 1, 1, 1);
    v.c->Draw(3, 0);
}
static void depth_read(Dev& v, Out&) {
    ID3D11Texture2D* t = depth_buffer(v, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_BIND_SHADER_RESOURCE);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->Draw(6, 0);
    v.c->OMSetRenderTargets(1, &v.rtv, 0);
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {DXGI_FORMAT_R24_UNORM_X8_TYPELESS, D3D11_SRV_DIMENSION_TEXTURE2D};
    d.Texture2D.MipLevels = 1;
    srv(v, t, &d);
    sampler(v, D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_COMPARISON_LESS);
    shaders(v, "Texture2D<float> t : register(t0); SamplerComparisonState s : register(s0); float4 x(V i) : SV_Target { return float4(t.Load(int3(i.p.xy, 0)), t.SampleCmpLevelZero(s, i.t, 0.45), 0, 1); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void blended(Dev& v, D3D11_BLEND s, D3D11_BLEND d, D3D11_BLEND_OP op, u8 mask) {
    D3D11_BLEND_DESC b = {};
    b.RenderTarget[0] = {TRUE, s, d, op, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, mask};
    ID3D11BlendState* o = 0;
    CK(v.d->CreateBlendState(&b, &o));
    float f[4] = {.25f, .5f, .75f, 1};
    v.c->OMSetBlendState(o, f, ~0u);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->Draw(6, 0);
}
static void alpha(Dev& v, Out&) { blended(v, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, 15); }
static void factor(Dev& v, Out&) { blended(v, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15); }
static void subtract(Dev& v, Out&) { blended(v, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_REV_SUBTRACT, 7); }
static void mask(Dev& v, Out&) { blended(v, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 2); }
static void dual(Dev& v, Out&) {
    D3D11_BLEND_DESC b = {};
    b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_OP_ADD, 15};
    ID3D11BlendState* o = 0;
    CK(v.d->CreateBlendState(&b, &o));
    v.c->OMSetBlendState(o, 0, ~0u);
    shaders(v, "void x(V i, out float4 a : SV_Target0, out float4 b : SV_Target1) { a = float4(i.t * .5, 0, .2); b = float4(.5, .25, 1, .5); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void multisample(Dev& v, Out& o) {
    UINT q = 0;
    CK(v.d->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q));
    ID3D11Texture2D* t = texture(v, S, S, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0, 4);
    ID3D11RenderTargetView* r = 0;
    CK(v.d->CreateRenderTargetView(t, 0, &r));
    float black[4] = {0, 0, 0, 1};
    v.c->ClearRenderTargetView(r, black);
    depth_buffer(v, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT, 0, 4, r);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->Draw(6, 0);
    v.c->ResolveSubresource(v.target, 0, t, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    o.number(q > 0);
}
static void instances(Dev& v, Out&) {
    static const char x[] = "V inst(float2 p : POSITION, float2 at : AT, float4 c : C, uint n : SV_InstanceID) { V o; o.p = float4(p * .15 + at, 0, 1); o.t = p; o.c = c * (1 + n % 2) / 2; return o; }";
    ID3DBlob* b = compile(x, "inst", "vs_5_0");
    // The buffers in slots 3 and 20, and one step for two instances.
    D3D11_INPUT_ELEMENT_DESC e[] = {{"POSITION", 0, DXGI_FORMAT_R16G16_SNORM, 3, 0}, {"AT", 0, DXGI_FORMAT_R32G32_FLOAT, 20, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1}, {"C", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 21, 0, D3D11_INPUT_PER_INSTANCE_DATA, 2}};
    ID3D11InputLayout* l = 0;
    CK(v.d->CreateInputLayout(e, 3, b->GetBufferPointer(), b->GetBufferSize(), &l));
    v.c->IASetInputLayout(l);
    shaders(v, x, "inst", "color");
    static const short quad[] = {99, 99, -32767, -32767, 32767, -32767, 32767, 32767, -32767, 32767};
    static const unsigned short index[] = {7, 7, 0, 1, 2, 0, 2, 3};
    float at[32];
    unsigned colors[8];
    for (int i = 0; i < 16; ++i) at[2 * i] = -.75f + .5f * (i % 4), at[2 * i + 1] = -.75f + .5f * (i / 4);
    for (int i = 0; i < 8; ++i) colors[i] = 0xFF000000 | 0x3F1D07 * (i + 1);
    ID3D11Buffer *a = buffer(v, quad, sizeof quad, D3D11_BIND_VERTEX_BUFFER), *p[2] = {buffer(v, at, sizeof at, D3D11_BIND_VERTEX_BUFFER), buffer(v, colors, sizeof colors, D3D11_BIND_VERTEX_BUFFER)},
                 *n = buffer(v, index, sizeof index, D3D11_BIND_INDEX_BUFFER);
    UINT s0 = 4, o0 = 0, s[2] = {8, 4}, o[2] = {};
    v.c->IASetVertexBuffers(3, 1, &a, &s0, &o0), v.c->IASetVertexBuffers(20, 2, p, s, o);
    v.c->IASetIndexBuffer(n, DXGI_FORMAT_R16_UINT, 2);
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    r.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = 0;
    CK(v.d->CreateRasterizerState(&r, &rs));
    v.c->RSSetState(rs);
    v.c->DrawIndexedInstanced(6, 14, 1, 1, 2);
}
static void raster(Dev& v, Out&) {
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_BACK, TRUE, 0, 0, 0, TRUE, TRUE};
    ID3D11RasterizerState* rs = 0;
    CK(v.d->CreateRasterizerState(&r, &rs));
    v.c->RSSetState(rs);
    D3D11_RECT cut = {20, 30, 100, 90};
    v.c->RSSetScissorRects(1, &cut);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->Draw(6, 0);
}
static void strip(Dev& v, Out&) {  // with a cut in it
    static Vertex q[12];
    for (int i = 0; i < 12; ++i) q[i] = {{-.9f + .15f * i, (i & 1) ? .5f : -.5f, 0}, {0, 0}, {(i % 3) / 2.f, (i % 5) / 4.f, 1, 1}};
    static const unsigned index[] = {0, 1, 2, 3, 4, 0xFFFFFFFF, 6, 7, 8, 9, 10, 11};
    shaders(v, "", "fed", "color");
    feed(v, q, 12);
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    ID3D11RasterizerState* rs = 0;
    CK(v.d->CreateRasterizerState(&r, &rs));
    v.c->RSSetState(rs);
    v.c->IASetIndexBuffer(buffer(v, index, sizeof index, D3D11_BIND_INDEX_BUFFER), DXGI_FORMAT_R32_UINT, 0);
    v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    v.c->DrawIndexed(12, 0, 0);
}
static void geometry(Dev& v, Out&) {
    static const char x[] = "V pts(uint i : SV_VertexID) { V o; o.p = float4(-.75 + .5 * (i % 4), -.75 + .5 * (i / 4), 0, 1); o.t = 0; o.c = float4(i / 16.0, 1 - i / 16.0, .5, 1); return o; }\n"
        "[maxvertexcount(4)] void gs(point V i[1], uint n : SV_PrimitiveID, inout TriangleStream<V> s) { for (uint k = 0; k < 4; ++k) { V o = i[0]; o.p.xy += float2(k & 1 ? .2 : -.2, k & 2 ? -.2 : .2) * (n % 3 + 1) / 3; s.Append(o); } }\n";
    shaders(v, x, "pts", "color");
    v.c->GSSetShader(makeGeometry(v, x, "gs", "gs_5_0"), 0, 0);
    v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    v.c->Draw(16, 0);
}
static void tessellation(Dev& v, Out&) {
    static const char x[] = "struct H { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; }; struct P { float3 p : P; };\n"
        "P corner(uint i : SV_VertexID) { P o; o.p = float3(i & 1 ? .8 : -.8, i & 2 ? -.8 : .8, 0); return o; }\n"
        "H patch(InputPatch<P, 4> p) { H h; h.e[0] = 3; h.e[1] = 4; h.e[2] = 5; h.e[3] = 6; h.i[0] = 4; h.i[1] = 5; return h; }\n"
        "[domain(\"quad\")][partitioning(\"integer\")][outputtopology(\"triangle_cw\")][outputcontrolpoints(4)][patchconstantfunc(\"patch\")] P hs(InputPatch<P, 4> p, uint i : SV_OutputControlPointID) { return p[i]; }\n"
        "[domain(\"quad\")] V ds(H h, float2 u : SV_DomainLocation, const OutputPatch<P, 4> p) { V o; float3 q = lerp(lerp(p[0].p, p[1].p, u.x), lerp(p[2].p, p[3].p, u.x), u.y); q.xy *= 1 - .3 * sin(u.x * 3.14) * sin(u.y * 3.14); o.p = float4(q, 1); o.t = u; o.c = float4(u, h.e[2] / 10, 1); return o; }\n";
    shaders(v, x, "corner", "color");
    v.c->HSSetShader(makeHull(v, x, "hs", "hs_5_0"), 0, 0);
    v.c->DSSetShader(makeDomain(v, x, "ds", "ds_5_0"), 0, 0);
    v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
    v.c->Draw(4, 0);
}
static void compute(Dev& v, Out& o) {
    static const char x[] = "RWTexture2D<unorm float4> im : register(u0); struct E { uint a; float b; }; RWStructuredBuffer<E> sb : register(u1); RWByteAddressBuffer raw : register(u2); groupshared uint total;\n"
        "[numthreads(8, 8, 1)] void cs(uint3 i : SV_DispatchThreadID, uint g : SV_GroupIndex, uint3 q : SV_GroupID) {\n"
        " if (g == 0) total = 0; GroupMemoryBarrierWithGroupSync(); InterlockedAdd(total, g); GroupMemoryBarrierWithGroupSync();\n"
        " im[i.xy] = float4(i.xy / 128.0, total / 4000.0, 1); uint was; raw.InterlockedAdd(0, 1, was); raw.InterlockedMax(4, i.x * 1000 + i.y, was); if (g == 63) { sb[q.x].a = total + q.x; sb[q.x].b = q.x * .5; } }\n";
    ID3D11Texture2D* t = texture(v, S, S, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_UNORDERED_ACCESS, 0);
    static const unsigned zero[64] = {};
    ID3D11Buffer *sb = buffer(v, zero, 256, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8), *raw = buffer(v, zero, 256, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    ID3D11UnorderedAccessView* u[3] = {};
    CK(v.d->CreateUnorderedAccessView(t, 0, &u[0]));
    CK(v.d->CreateUnorderedAccessView(sb, 0, &u[1]));
    D3D11_UNORDERED_ACCESS_VIEW_DESC d = {DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
    d.Buffer = {0, 64, D3D11_BUFFER_UAV_FLAG_RAW};
    CK(v.d->CreateUnorderedAccessView(raw, &d, &u[2]));
    v.c->CSSetShader(makeCompute(v, x, "cs", "cs_5_0"), 0, 0);
    v.c->CSSetUnorderedAccessViews(0, 3, u, 0);
    v.c->Dispatch(S / 8, S / 8, 1);
    v.c->CopyResource(v.target, t);
    read_buffer(v, raw, o, 2);
    read_buffer(v, sb, o, 32);
}
static void append(Dev& v, Out& o) {
    static const char x[] = "AppendStructuredBuffer<uint> a : register(u0); [numthreads(16, 1, 1)] void cs(uint3 i : SV_DispatchThreadID) { if (i.x % 3 == 0) a.Append(i.x); }\n";
    ID3D11Buffer *b = buffer(v, 0, 1024, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4), *n = buffer(v, 0, 16, 0);
    D3D11_UNORDERED_ACCESS_VIEW_DESC d = {DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER};
    d.Buffer = {0, 256, D3D11_BUFFER_UAV_FLAG_APPEND};
    ID3D11UnorderedAccessView* u = 0;
    CK(v.d->CreateUnorderedAccessView(b, &d, &u));
    UINT start = 5;
    v.c->CSSetShader(makeCompute(v, x, "cs", "cs_5_0"), 0, 0);
    v.c->CSSetUnorderedAccessViews(0, 1, &u, &start);
    v.c->Dispatch(4, 1, 1);
    v.c->CopyStructureCount(n, 4, u);
    ID3D11Buffer* s = buffer(v, 0, 16, 0, D3D11_USAGE_STAGING);
    v.c->CopyResource(s, n);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(s, 0, D3D11_MAP_READ, 0, &m));
    o.number(((unsigned*)m.pData)[1]);
    v.c->Unmap(s, 0);
}
static void indirect(Dev& v, Out&) {
    static const unsigned args[] = {0, 3, 1, 3, 0};
    ID3D11Buffer* a = buffer(v, args, sizeof args, 0, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    shaders(v, "", "fed", "color");
    feed(v, kTwo, 6);
    v.c->DrawInstancedIndirect(a, 4);
}
static void stream(Dev& v, Out& o) {
    static const char x[] = "struct O { float4 p : SV_Position; float4 c : C; }; V none(uint i : SV_VertexID) { V o; o.p = float4(i % 3 == 1 ? 0 : i % 3 ? .8 : -.8, i % 3 == 1 ? .8 : -.8, 0, 1); o.t = 0; o.c = float4(i % 3 == 0, i % 3 == 1, i % 3 == 2, 1); return o; }\n"
        "[maxvertexcount(3)] void gs(triangle V i[3], inout TriangleStream<O> s) { for (int k = 0; k < 3; ++k) { O o; o.p = i[k].p * float4(.9, .9, 1, 1); o.c = i[k].c; s.Append(o); } }\n"
        "O again(float4 p : P, float4 c : C) { O o; o.p = p; o.c = c; return o; } float4 show(O i) : SV_Target { return i.c; }\n";
    ID3DBlob* g = compile(x, "gs", "gs_5_0");
    D3D11_SO_DECLARATION_ENTRY e[] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "C", 0, 0, 4, 0}};
    UINT stride = 32, zero = 0;
    ID3D11GeometryShader* gs = 0;
    CK(v.d->CreateGeometryShaderWithStreamOutput(g->GetBufferPointer(), g->GetBufferSize(), e, 2, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, 0, &gs));
    ID3D11Buffer *so = buffer(v, 0, 1024, D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER), *none = 0;
    D3D11_QUERY_DESC qd = {D3D11_QUERY_SO_STATISTICS, 0};
    ID3D11Query* q = 0;
    CK(v.d->CreateQuery(&qd, &q));
    shaders(v, x, "none", 0);
    v.c->GSSetShader(gs, 0, 0);
    v.c->SOSetTargets(1, &so, &zero);
    v.c->Begin(q);
    v.c->Draw(3, 0);
    v.c->End(q);
    v.c->SOSetTargets(1, &none, &zero);
    v.c->GSSetShader(0, 0, 0);
    ID3DBlob* b = compile(x, "again", "vs_5_0");
    D3D11_INPUT_ELEMENT_DESC in[] = {{"P", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0}, {"C", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16}};
    ID3D11InputLayout* l = 0;
    CK(v.d->CreateInputLayout(in, 2, b->GetBufferPointer(), b->GetBufferSize(), &l));
    v.c->IASetInputLayout(l);
    v.c->IASetVertexBuffers(0, 1, &so, &stride, &zero);
    shaders(v, x, "again", "show");
    v.c->DrawAuto();
    D3D11_QUERY_DATA_SO_STATISTICS r = {};
    while (v.c->GetData(q, &r, sizeof r, 0) == S_FALSE) Sleep(1);
    o.number((unsigned)r.NumPrimitivesWritten), o.number((unsigned)r.PrimitivesStorageNeeded);
    read_buffer(v, so, o, 24);
}
// Every topology through a geometry shader, each in a field of its own, from vertices of many formats: once as they come and once with indices,
// where strips begin anew. What a geometry shader gets shows in the colours, the order of the corners in what is culled.
static const char kPrimitives[] = "struct G { float4 p : SV_Position; nointerpolation float4 f : F; float4 c : C; uint n : SV_PrimitiveID; };\n"
    "V packed(float2 p : P, float4 c : C, float2 h : H, float4 q : Q, uint2 u : U, int s : S, float o : O, uint i : SV_VertexID) { V r; r.p = float4(p * .85 + h * .1 + o, 0, 1); r.t = u / 200.0 + s / 3000.0 + i / 100.0; r.c = c * .7 + q * .3; return r; }\n"
    "G corner(V i, float4 f, uint n) { G o; o.p = i.p; o.f = f; o.c = i.c + float4(i.t, 0, 0) * .3; o.n = n * k0.x + 1; return o; }\n"
    "[maxvertexcount(4)] void g1(point V i[1], uint n : SV_PrimitiveID, inout TriangleStream<G> s) { for (uint k = 0; k < 4; ++k) { V o = i[0]; o.p.xy += float2(k & 1 ? .1 : -.1, k & 2 ? -.1 : .1); s.Append(corner(o, i[0].c, n)); } }\n"
    "[maxvertexcount(8)] void g2(line V i[2], uint n : SV_PrimitiveID, inout TriangleStream<G> s) { for (int e = 0; e < 2; ++e) { for (uint k = 0; k < 4; ++k) { V o = i[k >> 1]; o.p.xy += float2(.05, .02) * (k & 1 ? 1 : -1) + e * .06; s.Append(corner(o, i[e].c, n)); } s.RestartStrip(); } }\n"
    "[maxvertexcount(3)][instance(2)] void g3(triangle V i[3], uint n : SV_PrimitiveID, uint w : SV_GSInstanceID, inout TriangleStream<G> s) { for (int k = 0; k < 3; ++k) { V o = i[k]; o.p.xy = lerp(o.p.xy, i[0].p.xy, w * .5); s.Append(corner(o, i[w].c, n + w)); } }\n"
    "[maxvertexcount(4)] void g4(lineadj V i[4], uint n : SV_PrimitiveID, inout LineStream<G> s) { for (int k = 0; k < 4; ++k) { if (k == 2) s.RestartStrip(); V o = i[k]; o.p.y += .1 * (k > 1); s.Append(corner(o, i[3 - k].c, n)); } }\n"
    "[maxvertexcount(12)] void g6(triangleadj V i[6], uint n : SV_PrimitiveID, inout TriangleStream<G> s) { for (int e = 0; e < 4; ++e) { for (int k = 0; k < 3; ++k) { V o = i[e == 3 ? k * 2 : (e * 2 + k) % 6]; if (e < 3) o.p.xy *= .5; s.Append(corner(o, i[(e * 2 + 1) % 6].c, n)); } s.RestartStrip(); } }\n"
    "float4 seen(G i) : SV_Target { return i.f * .5 + i.c * .4 + (i.n % 8) / 80.0; }\n";
struct Packed { short p[2]; u8 c[4]; unsigned short h[2]; unsigned q; unsigned short u[2]; signed char s, pad[3]; };
static const D3D11_INPUT_ELEMENT_DESC kPacked[] = {{"P", 0, DXGI_FORMAT_R16G16_SNORM, 2, 0}, {"C", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 2, 4}, {"H", 0, DXGI_FORMAT_R16G16_FLOAT, 2, 8}, {"Q", 0, DXGI_FORMAT_R10G10B10A2_UNORM, 2, 12},
    {"U", 0, DXGI_FORMAT_R16G16_UINT, 2, 16}, {"S", 0, DXGI_FORMAT_R8_SINT, 2, 20}, {"O", 0, DXGI_FORMAT_R32_FLOAT, 5, 0, D3D11_INPUT_PER_INSTANCE_DATA, 2}};
static void packed(Dev& v, const char* x, ID3D11Buffer** i) {
    g_seed = 77;
    static Packed q[26];
    for (int i = 0; i < 26; ++i) {
        q[i].p[0] = short(-28000 + (i / 2) * 4600), q[i].p[1] = short(((i & 1) ? -20000 : 14000) + noise() * 40);
        for (u8& c : q[i].c) c = noise();
        q[i].h[0] = (unsigned short)(0x3000 + noise() * 8), q[i].h[1] = (unsigned short)(0xB000 + noise() * 8);
        q[i].q = noise() | noise() << 8 | noise() << 16 | unsigned(noise()) << 24;
        q[i].u[0] = noise(), q[i].u[1] = noise(), q[i].s = (signed char)noise();
    }
    static const float steps[] = {9, 0, -.08f, .05f};
    ID3DBlob* b = compile(x, "packed", "vs_5_0");
    ID3D11InputLayout* l = 0;
    CK(v.d->CreateInputLayout(kPacked, 7, b->GetBufferPointer(), b->GetBufferSize(), &l));
    v.c->IASetInputLayout(l);
    ID3D11Buffer *a = buffer(v, q, sizeof q, D3D11_BIND_VERTEX_BUFFER), *c = buffer(v, steps, sizeof steps, D3D11_BIND_VERTEX_BUFFER);
    UINT size = sizeof *q, four = 4, zero = 0;
    v.c->IASetVertexBuffers(2, 1, &a, &size, &zero), v.c->IASetVertexBuffers(5, 1, &c, &four, &zero);
    static const unsigned short turns[] = {9, 9, 0, 1, 2, 3, 4, 5, 0xFFFF, 6, 7, 8, 9, 10, 11, 12, 0xFFFF, 14, 15, 16, 17, 18, 19, 20};
    static const unsigned plain[] = {9, 9, 1, 0, 3, 2, 4, 5, 7, 6, 8, 9, 10, 11, 13, 12, 14, 15, 16, 17, 18, 19, 20};
    i[0] = buffer(v, plain, sizeof plain, D3D11_BIND_INDEX_BUFFER), i[1] = buffer(v, turns, sizeof turns, D3D11_BIND_INDEX_BUFFER);
}
static const struct { D3D11_PRIMITIVE_TOPOLOGY t; const char* g; bool strip; } kTopologies[] = {{D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, "g1"}, {D3D11_PRIMITIVE_TOPOLOGY_LINELIST, "g2"}, {D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, "g2", true},
    {D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, "g3"}, {D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, "g3", true}, {D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ, "g4"}, {D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ, "g4", true},
    {D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ, "g6"}, {D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ, "g6"}};
static void primitives(Dev& v, Out&) {
    shaders(v, kPrimitives, "packed", "seen");
    ID3D11Buffer* indices[2] = {};  // for lists, and for strips
    packed(v, kPrimitives, indices);
    static const unsigned args[] = {9, 3, 1, 1, 2, 12, 2, 1, 2};
    ID3D11Buffer* a = buffer(v, args, sizeof args, 0, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    for (int i = 0; i < 20; ++i) {
        const auto& t = kTopologies[i % 10 == 9 ? 4 : i % 10];
        D3D11_VIEWPORT p = {float(i % 5 * 25), float(i / 5 * 32), 25, 32, 0, 1};
        v.c->RSSetViewports(1, &p);
        v.c->GSSetShader(makeGeometry(v, kPrimitives, t.g, "gs_5_0"), 0, 0);
        v.c->IASetPrimitiveTopology(t.t);
        constants(v, t.strip && i >= 10 ? 0 : 3);  // a merged shader (driver/gpu/dxbc.cpp) counts what a cut leaves out too
        if (t.strip) v.c->IASetIndexBuffer(indices[1], DXGI_FORMAT_R16_UINT, 2);
        else v.c->IASetIndexBuffer(indices[0], DXGI_FORMAT_R32_UINT, 4);
        if (i == 9) v.c->DrawInstancedIndirect(a, 20);
        else if (i == 19) v.c->DrawIndexedInstancedIndirect(a, 0);
        else if (i < 10) v.c->DrawInstanced(14, 2, 3, 1);
        else v.c->DrawIndexedInstanced(20, 2, 1, 2, 3);
    }
}
// Into the layers of a target, or into other viewports, from one draw.
template <int kViewports>
static void layered(Dev& v, Out&) {
    static const char kShaders[] = "struct G { float4 p : SV_Position; float4 c : C; uint l : SV_RenderTargetArrayIndex; %s }; float4 each(G i) : SV_Target { return i.c * (i.l + 1) / 4; }\n"
        "V corner3(uint i : SV_VertexID) { V o; o.p = float4(i == 1 ? 0 : i ? .8 : -.8, i == 1 ? .8 : -.8, 0, 1); o.t = 0; o.c = float4(i == 0, i == 1, i == 2, 1); return o; }\n"
        "[maxvertexcount(12)] void gs(triangle V i[3], inout TriangleStream<G> s) { for (uint l = 0; l < 4; ++l) { for (uint k = 0; k < 3; ++k) { G o; o.p = i[k].p * float4(1 - l * .2, 1, 1, 1); o.c = i[k].c; o.l = l; %s s.Append(o); } s.RestartStrip(); } }\n";
    char x[2048];
    snprintf(x, sizeof x, kShaders, kViewports > 1 ? "uint w : SV_ViewportArrayIndex;" : "", kViewports > 1 ? "o.w = 3 - l;" : "");
    ID3D11Texture2D* t = texture(v, S / 2, S / 2, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 4, D3D11_BIND_RENDER_TARGET, 0);
    ID3D11RenderTargetView* r = 0;
    CK(v.d->CreateRenderTargetView(t, 0, &r));
    float dark[] = {0, .1f, .2f, 1};
    v.c->ClearRenderTargetView(r, dark);
    v.c->OMSetRenderTargets(1, &r, 0);
    shaders(v, x, "corner3", "each");
    v.c->GSSetShader(makeGeometry(v, x, "gs", "gs_5_0"), 0, 0);
    D3D11_VIEWPORT p[4] = {{0, 0, 64, 64, 0, 1}, {8, 8, 40, 50, 0, 1}, {0, 20, 64, 30, 0, 1}, {30, 0, 30, 64, 0, 1}};
    v.c->RSSetViewports(kViewports, p);
    v.c->Draw(3, 0);
    for (UINT i = 0; i < 4; ++i) v.c->CopySubresourceRegion(v.target, 0, i % 2 * 64, i / 2 * 64, 0, t, i, 0);
}
// Distances that clip along slanted lines: by a vertex shader with two in one register, with eight in two, by a geometry shader and by a domain
// shader, each in a corner. The pixel shader reads them too.
static void clipped(Dev& v, Out&) {
    static const char x[] = "struct D { float4 p : SV_Position; float2 d : SV_ClipDistance; }; struct E { float4 p : SV_Position; float4 a : SV_ClipDistance0, b : SV_ClipDistance1; };\n"
        "float2 line2(float2 p) { return float2(p.x + p.y * .5 + .25, .6 - p.y + p.x * .2); } float4 at(uint i) { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }\n"
        "D two(uint i : SV_VertexID) { D o; o.p = at(i); o.d = line2(o.p.xy); return o; } float4 at4(uint i : SV_VertexID) : SV_Position { return at(i); }\n"
        "E eight(uint i : SV_VertexID) { E o; o.p = at(i); o.a = float4(line2(o.p.xy).x, 0, 0, 0); o.b = float4(1, 1, 1, line2(-o.p.xy).y); return o; }\n"
        "float4 seen(D i) : SV_Target { return float4(i.d * .4, .5, 1); } float4 seen8(E i) : SV_Target { return float4(i.a.x * .4, i.b.w * .4, .8, 1); }\n"
        "[maxvertexcount(3)] void gs(triangle float4 i[3] : SV_Position, inout TriangleStream<D> s) { for (int k = 0; k < 3; ++k) { D o; o.p = i[k]; o.d = line2(i[k].yx); s.Append(o); } }\n"
        "struct Q { float4 p : P; }; Q corner(uint i : SV_VertexID) { Q o; o.p = at(i); return o; }\n"
        "struct H { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; }; H patch(InputPatch<Q, 3> p) { H h; h.e[0] = h.e[1] = h.e[2] = h.i = 3; return h; }\n"
        "[domain(\"tri\")][partitioning(\"integer\")][outputtopology(\"triangle_cw\")][outputcontrolpoints(3)][patchconstantfunc(\"patch\")] Q hs(InputPatch<Q, 3> p, uint i : SV_OutputControlPointID) { return p[i]; }\n"
        "[domain(\"tri\")] D ds(H h, float3 u : SV_DomainLocation, const OutputPatch<Q, 3> p) { D o; o.p = p[0].p * u.x + p[1].p * u.y + p[2].p * u.z; o.d = line2(o.p.xy * float2(-1, 1)); return o; }\n";
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    r.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = 0;
    CK(v.d->CreateRasterizerState(&r, &rs));
    v.c->RSSetState(rs);
    for (int i = 0; i < 4; ++i) {
        D3D11_VIEWPORT p = {i % 2 * S / 2.f, i / 2 * S / 2.f, S / 2.f, S / 2.f, 0, 1};
        v.c->RSSetViewports(1, &p);
        shaders(v, x, i == 1 ? "eight" : i == 2 ? "at4" : i == 3 ? "corner" : "two", i == 1 ? "seen8" : "seen");
        v.c->GSSetShader(i == 2 ? makeGeometry(v, x, "gs", "gs_5_0") : 0, 0, 0);
        if (i == 3) {
            v.c->HSSetShader(makeHull(v, x, "hs", "hs_5_0"), 0, 0), v.c->DSSetShader(makeDomain(v, x, "ds", "ds_5_0"), 0, 0);
            v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
        }
        v.c->Draw(3, 0);
    }
}
// Sixteen triangles with two distances that cull and one that clips. One with a corner on the right side stays, and stays whole.
static void culled(Dev& v, Out&) {
    static const char x[] = "struct D { float4 p : SV_Position; float c : SV_ClipDistance; float2 d : SV_CullDistance; float4 t : T; };\n"
        "D many(uint i : SV_VertexID) { uint n = i / 3, k = i % 3; D o; float2 q = float2(k == 1 ? .2 : -.2, k == 2 ? .22 : -.15); o.p = float4(float2(n % 4, n / 4) * .5 - .75 + q, 0, 1);\n"
        " o.d = float2(n >> k & 1 ? 1 : -1, n & 8 && k != 1 ? -.5 : n & 8 ? -.25 : .5); o.d.y += n == 13 ? .3 : 0; o.c = o.p.x * .3 + o.p.y + .9; o.t = float4(n / 16.0, k * .5, 1 - n / 16.0, 1); return o; }\n"
        "float4 seen(D i) : SV_Target { return i.t * .7 + float4(i.d, 0, 0) * .2; }\n";
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    r.DepthClipEnable = TRUE;
    ID3D11RasterizerState* rs = 0;
    CK(v.d->CreateRasterizerState(&r, &rs));
    v.c->RSSetState(rs);
    shaders(v, x, "many", "seen");
    v.c->Draw(48, 0);
}
static void sum_buffer(Dev& v, ID3D11Buffer* b, Out& o, UINT words) {  // all of it in one number
    unsigned h = 2166136261u;
    for (UINT at = 0; at < words; at += 64) {
        D3D11_BUFFER_DESC d = {256, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
        ID3D11Buffer* s = 0;
        CK(v.d->CreateBuffer(&d, 0, &s));
        D3D11_BOX box = {at * 4, 0, 0, at * 4 + 256, 1, 1};
        v.c->CopySubresourceRegion(s, 0, 0, 0, 0, b, 0, &box);
        D3D11_MAPPED_SUBRESOURCE m;
        CK(v.c->Map(s, 0, D3D11_MAP_READ, 0, &m));
        for (int i = 0; i < 64; ++i) {
            float f = ((float*)m.pData)[i];
            h = (h ^ unsigned(int(f * 64 + (f < 0 ? -.5f : .5f)))) * 16777619u;
        }
        v.c->Unmap(s, 0);
        s->Release();
    }
    o.number(h);
}
// Stream output of every topology without a geometry shader, then with one that has two streams and more than there is room for.
static void streamed(Dev& v, Out& o) {
    static const char x[] = "struct A { float4 a : A; }; struct B { float2 b : B; float3 c : C; };\n"
        "V numbered(uint i : SV_VertexID, uint n : SV_InstanceID) { V r; r.p = float4(i, n, i * n, 1); r.t = float2(i * .5, n * .25); r.c = float4(1, 2, 3, i); return r; }\n"
        "[maxvertexcount(5)] void two(point V i[1], uint n : SV_PrimitiveID, inout PointStream<A> a, inout PointStream<B> b) { A p; p.a = i[0].p + n; a.Append(p); B q; q.b = i[0].t; q.c = float3(n, 1, 2); b.Append(q); if (n & 1) { q.c.y = 5; b.Append(q); } p.a.x = -1; a.Append(p); }\n";
    D3D11_SO_DECLARATION_ENTRY plain[] = {{0, "C", 0, 1, 3, 0}, {0, 0, 0, 0, 2, 0}, {0, "T", 0, 0, 2, 0}, {0, "SV_Position", 0, 0, 4, 1}};
    D3D11_SO_DECLARATION_ENTRY two[] = {{0, "A", 0, 0, 4, 0}, {1, "C", 0, 0, 3, 1}, {1, "B", 0, 1, 1, 1}};
    UINT strides[] = {28, 16}, zeros[] = {0, 0}, on[] = {~0u, ~0u};
    D3D11_QUERY_DESC qd = {D3D11_QUERY_SO_STATISTICS, 0};
    shaders(v, x, "numbered", 0);
    static const unsigned short turns[2][14] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, {0, 1, 2, 3, 4, 5, 6, 0xFFFF, 8, 9, 10, 11, 12, 13}};
    ID3D11Buffer* indices = buffer(v, turns, sizeof turns, D3D11_BIND_INDEX_BUFFER);
    ID3DBlob *vs = compile(x, "numbered", "vs_5_0"), *gs = compile(x, "two", "gs_5_0");
    ID3D11GeometryShader *a = 0, *b = 0;
    CK(v.d->CreateGeometryShaderWithStreamOutput(vs->GetBufferPointer(), vs->GetBufferSize(), plain, 4, strides, 2, D3D11_SO_NO_RASTERIZED_STREAM, 0, &a));
    UINT same[] = {16, 16};
    CK(v.d->CreateGeometryShaderWithStreamOutput(gs->GetBufferPointer(), gs->GetBufferSize(), two, 3, same, 2, D3D11_SO_NO_RASTERIZED_STREAM, 0, &b));
    static const char empty[4096] = {};
    for (int i = 0; i < 6; ++i) {
        ID3D11Buffer* so[2] = {buffer(v, empty, 4096, D3D11_BIND_STREAM_OUTPUT), buffer(v, empty, i == 5 ? 256 : 4096, D3D11_BIND_STREAM_OUTPUT)};
        ID3D11Query* q = 0;
        CK(v.d->CreateQuery(&qd, &q));
        v.c->GSSetShader(i == 5 ? b : a, 0, 0);
        v.c->SOSetTargets(2, so, zeros);
        v.c->IASetPrimitiveTopology(i == 5 ? D3D11_PRIMITIVE_TOPOLOGY_POINTLIST : kTopologies[i].t);
        v.c->IASetIndexBuffer(indices, DXGI_FORMAT_R16_UINT, i < 5 && kTopologies[i].strip ? 28 : 0);
        v.c->Begin(q);
        v.c->DrawInstanced(7, 2, 1, 0);
        v.c->SOSetTargets(2, so, on);  // the next goes on behind it
        if (i < 5) v.c->DrawIndexedInstanced(14, 1, 0, 3, 0);
        else v.c->Draw(40, 0);
        v.c->End(q);
        ID3D11Buffer* none[2] = {};
        v.c->SOSetTargets(2, none, zeros);
        D3D11_QUERY_DATA_SO_STATISTICS r = {};
        while (v.c->GetData(q, &r, sizeof r, 0) == S_FALSE) Sleep(1);
        o.number((unsigned)r.NumPrimitivesWritten), o.number((unsigned)r.PrimitivesStorageNeeded);
        sum_buffer(v, so[0], o, 1024), sum_buffer(v, so[1], o, i == 5 ? 64 : 1024);
    }
}
static void queries(Dev& v, Out& o) {
    D3D11_QUERY_DESC a = {D3D11_QUERY_OCCLUSION, 0}, b = {D3D11_QUERY_TIMESTAMP, 0}, c = {D3D11_QUERY_EVENT, 0}, d = {D3D11_QUERY_OCCLUSION_PREDICATE, 0}, e = {D3D11_QUERY_PIPELINE_STATISTICS, 0}, j = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    ID3D11Query *qa = 0, *qb = 0, *qc = 0, *qe = 0, *qj = 0;
    ID3D11Predicate* p = 0;
    CK(v.d->CreateQuery(&a, &qa)); CK(v.d->CreateQuery(&b, &qb)); CK(v.d->CreateQuery(&c, &qc)); CK(v.d->CreatePredicate(&d, &p)); CK(v.d->CreateQuery(&e, &qe)); CK(v.d->CreateQuery(&j, &qj));
    viewport(v, 40, 50);
    shaders(v, "", "full", "color");
    constants(v, 0, 0, 0, 0, 0, 1, 0, 1);
    v.c->Begin(qj);
    v.c->Begin(qe);
    v.c->Begin(qa);
    v.c->Draw(3, 0);
    v.c->End(qa);
    v.c->End(qe);
    v.c->End(qb);
    v.c->End(qj);
    v.c->Begin(p);
    v.c->End(p);
    v.c->End(qc);
    viewport(v);
    constants(v, 0, 0, 0, 0, 1, 0, 0, 1);
    v.c->SetPredication(p, FALSE);  // nothing passed: this is not drawn
    v.c->Draw(3, 0);
    v.c->SetPredication(0, FALSE);
    UINT64 n = 0, t = 0;
    BOOL done = 0;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f = {};
    D3D11_QUERY_DATA_PIPELINE_STATISTICS st = {};
    while (v.c->GetData(qc, &done, sizeof done, 0) == S_FALSE) Sleep(1);
    while (v.c->GetData(qa, &n, sizeof n, 0) == S_FALSE) Sleep(1);
    while (v.c->GetData(qb, &t, sizeof t, 0) == S_FALSE) Sleep(1);
    while (v.c->GetData(qj, &f, sizeof f, 0) == S_FALSE) Sleep(1);
    while (v.c->GetData(qe, &st, sizeof st, 0) == S_FALSE) Sleep(1);
    o.number((unsigned)n), o.number(t != 0), o.number(f.Frequency != 0), o.number(f.Disjoint), o.number(done);
}
static void dynamic(Dev& v, Out&) {  // a buffer written anew for every draw
    ID3D11Buffer *b = buffer(v, 0, 64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC), *q = buffer(v, 0, 4096, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DYNAMIC);
    static const char x[] = "V moved(float2 p : POSITION) { V o; o.p = float4(p * k0.z + k0.xy, 0, 1); o.t = 0; o.c = k1; return o; }";
    ID3DBlob* s = compile(x, "moved", "vs_5_0");
    D3D11_INPUT_ELEMENT_DESC e = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0};
    ID3D11InputLayout* l = 0;
    CK(v.d->CreateInputLayout(&e, 1, s->GetBufferPointer(), s->GetBufferSize(), &l));
    v.c->IASetInputLayout(l);
    shaders(v, x, "moved", "color");
    v.c->VSSetConstantBuffers(0, 1, &b);
    UINT stride = 8, zero = 0;
    v.c->IASetVertexBuffers(0, 1, &q, &stride, &zero);
    for (int i = 0; i < 64; ++i) {
        D3D11_MAPPED_SUBRESOURCE m;
        CK(v.c->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
        float k[8] = {-.9f + .25f * (i % 8), -.9f + .25f * (i / 8), .1f, 0, (i % 8) / 7.f, (i / 8) / 7.f, .5f, 1};
        memcpy(m.pData, k, sizeof k);
        v.c->Unmap(b, 0);
        CK(v.c->Map(q, 0, i % 32 ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m));
        float w = 1 - i / 128.f, t[6] = {-w, -1, 0, 1, w, -1};
        memcpy((char*)m.pData + 24 * (i % 32), t, sizeof t);
        v.c->Unmap(q, 0);
        v.c->Draw(3, 3 * (i % 32));
    }
}
static void copies(Dev& v, Out&) {
    static u8 p[64 * 64 * 4];
    checker(p, 64, 64);
    D3D11_SUBRESOURCE_DATA d = {p, 256, 0};
    ID3D11Texture2D *t = texture(v, 64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d);
    D3D11_BOX box = {10, 20, 0, 50, 60, 1}, up = {70, 70, 0, 102, 90, 1};
    v.c->CopySubresourceRegion(v.target, 0, 5, 7, 0, t, 0, &box);
    v.c->UpdateSubresource(v.target, 0, &up, p, 256, 0);
    // By way of a staging texture that is written and read.
    D3D11_TEXTURE2D_DESC s = {32, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0};
    ID3D11Texture2D* st = 0;
    CK(v.d->CreateTexture2D(&s, 0, &st));
    D3D11_BOX all = {0, 0, 0, 32, 32, 1};
    v.c->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, &all);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(st, 0, D3D11_MAP_READ_WRITE, 0, &m));
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) ((u8*)m.pData)[y * m.RowPitch + x * 4 + 2] ^= 0xFF;
    v.c->Unmap(st, 0);
    v.c->CopySubresourceRegion(v.target, 0, 90, 10, 0, st, 0, 0);
}
static void cube(Dev& v, Out&) {
    static u8 p[6][16 * 16 * 4];
    D3D11_SUBRESOURCE_DATA d[6];
    for (int f = 0; f < 6; ++f) {
        checker(p[f], 16, 16);
        for (int i = 0; i < 256; ++i) p[f][i * 4 + 2] = u8(40 * f);
        d[f] = {p[f], 64, 0};
    }
    ID3D11Texture2D* t = texture(v, 16, 16, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 6, D3D11_BIND_SHADER_RESOURCE, d, D3D11_RESOURCE_MISC_TEXTURECUBE);
    srv(v, t);
    sampler(v, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP);
    shaders(v, "TextureCube t : register(t0); SamplerState s : register(s0); float4 x(V i) : SV_Target { float a = i.t.x * 6.283, b = i.t.y * 3.1415; return t.SampleLevel(s, float3(cos(a) * sin(b), cos(b), sin(a) * sin(b)), 0); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void volume(Dev& v, Out&) {
    static u8 p[16 * 16 * 8 * 4];
    for (int z = 0; z < 8; ++z) {
        checker(p + z * 1024, 16, 16);
        for (int i = 0; i < 256; ++i) p[z * 1024 + i * 4 + 2] = u8(z * 32);
    }
    D3D11_TEXTURE3D_DESC d = {16, 16, 8, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA s = {p, 64, 1024};
    ID3D11Texture3D* t = 0;
    CK(v.d->CreateTexture3D(&d, &s, &t));
    srv(v, t);
    sampler(v, D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP);
    shaders(v, "Texture3D t : register(t0); SamplerState s : register(s0); float4 x(V i) : SV_Target { return t.Sample(s, float3(i.t, i.t.x * i.t.y)); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void layers(Dev& v, Out&) {  // drawn to layer by layer, read as an array
    ID3D11Texture2D* t = texture(v, 32, 32, DXGI_FORMAT_R10G10B10A2_UNORM, 1, 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0);
    for (UINT i = 0; i < 4; ++i) {
        D3D11_RENDER_TARGET_VIEW_DESC d = {DXGI_FORMAT_R10G10B10A2_UNORM, D3D11_RTV_DIMENSION_TEXTURE2DARRAY};
        d.Texture2DArray = {0, i, 1};
        ID3D11RenderTargetView* r = 0;
        CK(v.d->CreateRenderTargetView(t, &d, &r));
        float c[4] = {i / 4.f, 1 - i / 4.f, .3f, 1};
        v.c->ClearRenderTargetView(r, c);
    }
    srv(v, t);
    shaders(v, "Texture2DArray t : register(t0); float4 x(V i) : SV_Target { return t.Load(int4(i.t * 32, i.t.x * 4, 0)); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void targets(Dev& v, Out&) {
    ID3D11Texture2D* t[2] = {texture(v, S, S, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0), texture(v, S, S, DXGI_FORMAT_R32_UINT, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0)};
    ID3D11RenderTargetView* r[3] = {v.rtv};
    CK(v.d->CreateRenderTargetView(t[0], 0, &r[1]));
    CK(v.d->CreateRenderTargetView(t[1], 0, &r[2]));
    v.c->OMSetRenderTargets(3, r, 0);
    static const char x[] = "void many(V i, out float4 a : SV_Target0, out float4 b : SV_Target1, out uint c : SV_Target2) { a = 0; b = float4(i.t * 4, -1, 1); c = (uint)i.p.x * 3 + (uint)i.p.y; }\n"
        "Texture2D<float4> f : register(t0); Texture2D<uint> u : register(t1); float4 both(V i) : SV_Target { int3 p = int3(i.p.xy, 0); return float4(f.Load(p).xy / 4, (u.Load(p) & 255) / 255.0, -f.Load(p).z); }";
    shaders(v, x, "full", "many");
    constants(v);
    v.c->Draw(3, 0);
    v.c->OMSetRenderTargets(1, &v.rtv, 0);
    ID3D11ShaderResourceView* s[2] = {};
    CK(v.d->CreateShaderResourceView(t[0], 0, &s[0]));
    CK(v.d->CreateShaderResourceView(t[1], 0, &s[1]));
    v.c->PSSetShaderResources(0, 2, s);
    shaders(v, x, "full", "both");
    v.c->Draw(3, 0);
}
static void buffers(Dev& v, Out&) {  // the three kinds of buffer in a pixel shader
    static unsigned p[64];
    for (int i = 0; i < 64; ++i) p[i] = 0xFF000000 | i * 0x030201;
    ID3D11Buffer *a = buffer(v, p, 256, D3D11_BIND_SHADER_RESOURCE), *b = buffer(v, p, 256, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16), *c = buffer(v, p, 256, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    ID3D11ShaderResourceView* s[3] = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_SRV_DIMENSION_BUFFER};
    d.Buffer.FirstElement = 8, d.Buffer.NumElements = 56;
    CK(v.d->CreateShaderResourceView(a, &d, &s[0]));
    CK(v.d->CreateShaderResourceView(b, 0, &s[1]));
    d = {DXGI_FORMAT_R32_TYPELESS, D3D11_SRV_DIMENSION_BUFFEREX};
    d.BufferEx = {0, 64, D3D11_BUFFEREX_SRV_FLAG_RAW};
    CK(v.d->CreateShaderResourceView(c, &d, &s[2]));
    v.c->PSSetShaderResources(0, 3, s);
    shaders(v, "Buffer<float4> a : register(t0); StructuredBuffer<uint4> b : register(t1); ByteAddressBuffer c : register(t2);\n"
        "float4 x(V i) : SV_Target { uint n = (uint)i.p.x / 2; uint l, m; b.GetDimensions(l, m); if (i.p.y < 40) { uint len; a.GetDimensions(len); if (len != 56) return 1; return a[n]; } if (i.p.y < 80) return float4((b[n / 4][n % 4] >> uint3(0, 8, 16) & 255) / 255.0, l / 16.0); return float4((c.Load(n * 4) >> uint3(16, 8, 0) & 255) / 255.0, m / 16.0); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void large_buffer(Dev& v, Out&) {  // more texels than a phone's GPU may see at once: Direct2D's glyphs come from such
    const UINT count = 240000;
    u8* p = (u8*)malloc(count);
    for (UINT i = 0; i < count; ++i) p[i] = u8(i * 7 + (i >> 12) * 31);
    ID3D11Buffer* b = buffer(v, p, count, D3D11_BIND_SHADER_RESOURCE);
    free(p);
    ID3D11ShaderResourceView* s[2] = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {DXGI_FORMAT_R8_UNORM, D3D11_SRV_DIMENSION_BUFFER};
    d.Buffer.NumElements = count;
    CK(v.d->CreateShaderResourceView(b, &d, &s[0]));
    d.Buffer.FirstElement = 9, d.Buffer.NumElements = 150000;
    CK(v.d->CreateShaderResourceView(b, &d, &s[1]));
    v.c->PSSetShaderResources(0, 2, s);
    shaders(v, "Buffer<float> a : register(t0); Buffer<float> b : register(t1);\n"
        "float4 x(V i) : SV_Target { uint2 q = (uint2)i.p.xy; uint n = q.y * 2000 + q.x, l, m; a.GetDimensions(l); b.GetDimensions(m);\n"
        " float near = 0; [loop] for (uint k = 0; k < 3; ++k) near += b[65530 + q.x / 8 + k * 65536] / 3; return float4(a[n], b[n], near, l == 240000 && m == 150000); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
static void arithmetic(Dev& v, Out&) {  // what HLSL compiles to many different instructions
    shaders(v, "float4 x(V i) : SV_Target { float2 p = i.t * 8 - 4; uint a = (uint)i.p.x, b = (uint)i.p.y; float s, c; sincos(p.x, s, c); uint q = a * 37 / (b % 13 + 1); int z = (int)a - (int)b;\n"
        " float4 r = float4(s * .5 + .5, frac(exp2(p.y) + sqrt(abs(p.x))), (countbits(q) + firstbithigh(a + 1) + reversebits(b) / 4294967296.0) / 20, 1);\n"
        " switch (b / 16) { case 0: r.x = f16tof32(f32tof16(p.x)) * .1 + .5; break; case 1: r.y = (z >> 2) / 32.0 + .5; break; case 2: r.xy = float2(ddx(p.x), ddy(p.y)) * 4; break; case 3: r.z = asfloat(asuint(c) ^ 0x80000000) * .5 + .5; break; case 4: r = lerp(r, r.zyxw, saturate(p.x)); break; case 5: [loop] for (uint k = 0; k < a % 7; ++k) r.x = r.x * .7 + .1; break; case 6: if ((a ^ b) & 4) discard; break; default: r.yz = round(p) / 8 + .5; break; }\n"
        " return saturate(r); }", "full", "x");
    constants(v);
    v.c->Draw(3, 0);
}
// On what is there, in more than one tile, and with so many draws that Adreno goes tile by tile; then through both views.
static void again(Dev& v, DXGI_FORMAT typeless, DXGI_FORMAT unorm, DXGI_FORMAT srgb, float top) {
    const UINT W = 1263, H = 590, half = S / 2;
    ID3D11Texture2D* t = texture(v, W, H, typeless, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0);
    ID3D11RenderTargetView* to[2] = {};
    for (int i = 0; i < 2; ++i) {
        D3D11_RENDER_TARGET_VIEW_DESC d = {i ? srgb : unorm, D3D11_RTV_DIMENSION_TEXTURE2D};
        CK(v.d->CreateRenderTargetView(t, &d, &to[i]));
    }
    const float blue[4] = {.1f, .2f, .8f, 1};
    v.c->ClearRenderTargetView(to[0], blue);
    v.c->Flush();
    v.c->OMSetRenderTargets(1, &to[0], 0);
    viewport(v, W - S, H);
    shaders(v, "", "full", "color");
    constants(v, 0, 0, 0, 0, .9f, .5f, .1f);
    for (int i = 0; i < 200; ++i) v.c->Draw(3, 0);
    for (int i = 0; i < 2; ++i) {
        D3D11_VIEWPORT p = {float(W - S + 8 + 60 * i), 8, 40, 40, 0, 1};
        v.c->OMSetRenderTargets(1, &to[!i], 0), v.c->RSSetViewports(1, &p), v.c->Draw(3, 0);
    }
    v.c->OMSetRenderTargets(1, &v.rtv, 0);
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {unorm, D3D11_SRV_DIMENSION_TEXTURE2D};
    d.Texture2D.MipLevels = 1;
    srv(v, t, &d);
    D3D11_VIEWPORT p = {0, top, S, half, 0, 1};
    v.c->RSSetViewports(1, &p);
    constants(v, W - S, -top);
    shaders(v, "Texture2D<float4> all : register(t0); float4 x(V i) : SV_Target { return all.Load(int3(i.p.xy + k0.xy, 0)); }", "full", "x");
    v.c->Draw(3, 0);
}
static void again(Dev& v, Out&) {
    again(v, DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0);
    again(v, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, S / 2);
}
// A large picture put together from small ones, each sent up before and read for the first time: browsers draw their window so. Every one of them
// ends the pass, and the next goes on drawing on what is there. Then it is copied out, as for the screen, and wrong pixels are counted.
static void pieces(Dev& v, Out& o) {
    static const char kPiece[] = "Texture2D<float4> piece : register(t0);\n"
        "V quad(uint i : SV_VertexID) { float2 q = float2(i == 1 || i > 3, i == 2 || i == 3 || i == 5); V o; o.p = float4((k0.xy + q * k0.zw) / k1.xy * float2(2, -2) + float2(-1, 1), 0, 1); o.t = q; o.c = 1; return o; }\n"
        "float4 put(V i) : SV_Target { return piece.Load(int3(i.t * 64, 0)); }";
    const UINT W = 2284, H = 992, kPieces = 23;
    ID3D11Texture2D *all = texture(v, W, H, DXGI_FORMAT_B8G8R8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0), *t[kPieces], *back = 0;
    ID3D11RenderTargetView* to = 0;
    CK(v.d->CreateRenderTargetView(all, 0, &to));
    static UINT p[64 * 64];
    auto colour = [](UINT i) { return 0xFF000000 | (i * 1234567 + 0x204060 & 0xFFFFFF); };
    for (UINT i = 0; i < kPieces; ++i) {
        for (UINT& c : p) c = colour(i);
        t[i] = texture(v, 64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0);
        v.c->UpdateSubresource(t[i], 0, 0, p, 256, 0);
    }
    struct { UINT x, y, w, h; } at[kPieces] = {{0, 0, W, H}};  // all of it, large ones below, wide ones above them, and marks on those
    for (UINT i = 0; i < 12; ++i) at[1 + i] = {i % 6 * 380, 180 + i / 6 * 380, 256, 256};
    for (UINT i = 0; i < 4; ++i) at[13 + i] = {i * 560, 20, 512, 128};
    for (UINT i = 0; i < 6; ++i) at[17 + i] = {40 + i * 370, 60, 40, 40};
    const float none[4] = {};
    v.c->ClearRenderTargetView(to, none);
    v.c->OMSetRenderTargets(1, &to, 0);
    viewport(v, W, H);
    shaders(v, kPiece, "quad", "put");
    for (UINT i = 0; i < kPieces; ++i) {
        srv(v, t[i]);
        constants(v, at[i].x, at[i].y, at[i].w, at[i].h, W, H);
        for (int k = 0; k < 100; ++k) v.c->Draw(6, 0);  // only with enough to do are there tiles
    }
    D3D11_TEXTURE2D_DESC d = {W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    CK(v.d->CreateTexture2D(&d, 0, &back));
    v.c->CopyResource(back, all);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(back, 0, D3D11_MAP_READ, 0, &m));
    UINT wrong = 0;
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x) {
            UINT i = kPieces - 1;
            while (x - at[i].x >= at[i].w || y - at[i].y >= at[i].h) --i;
            wrong += ((const UINT*)((const u8*)m.pData + y * m.RowPitch))[x] != colour(i);
        }
    v.c->Unmap(back, 0);
    o.number(wrong);
    to->Release(), all->Release(), back->Release();
    for (auto* x : t) x->Release();
}
// A clear of all through one view, then through another one of a part (above) and of all (below).
static void cleared(Dev& v, Out&) {
    const float blue[4] = {.1f, .2f, .8f, 1}, orange[4] = {.9f, .5f, .1f, 1};
    ID3D11DeviceContext1* c;
    CK(v.c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c)));
    for (int below = 0; below < 2; ++below) {
        ID3D11Texture2D* t = texture(v, S, S, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0);
        ID3D11RenderTargetView *one, *two;
        CK(v.d->CreateRenderTargetView(t, nullptr, &one));
        CK(v.d->CreateRenderTargetView(t, nullptr, &two));
        const D3D11_RECT part = {20, 10, S - 30, S / 2 - 20};
        c->ClearRenderTargetView(one, blue);
        below ? c->ClearRenderTargetView(two, orange) : c->ClearView(two, orange, &part, 1);
        D3D11_VIEWPORT p = {0, below ? S / 2.f : 0, S, S / 2, 0, 1};
        v.c->OMSetRenderTargets(1, &v.rtv, 0), v.c->RSSetViewports(1, &p);
        srv(v, t);
        constants(v, 0, -p.TopLeftY);
        shaders(v, "Texture2D<float4> all : register(t0); float4 x(V i) : SV_Target { return all.Load(int3(i.p.xy + k0.xy, 0)); }", "full", "x");
        v.c->Draw(3, 0);
    }
}
static void passed(Dev& v, Out&) {  // the second colour straight from the vertices, beside a texture's pixels and with nothing calculated: Direct2D's copies
    D3D11_BLEND_DESC b = {};
    b.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_OP_ADD, 15};
    ID3D11BlendState* o = 0;
    CK(v.d->CreateBlendState(&b, &o));
    v.c->OMSetBlendState(o, 0, ~0u);
    sample(v, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, "two", 1, 0);
}
static void alpha_only(Dev& v, Out&) {  // a texture of glyphs, one of which came later
    static u8 p[64 * 64];
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) p[y * 64 + x] = u8(x * 3 + y);
    D3D11_SUBRESOURCE_DATA d = {p, 64, 0};
    ID3D11Texture2D* t = texture(v, 64, 64, DXGI_FORMAT_A8_UNORM, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d);
    if (!t) return;
    D3D11_BOX box = {5, 9, 0, 22, 40, 1};
    v.c->UpdateSubresource(t, 0, &box, p + 64 * 20 + 30, 64, 0);
    srv(v, t);
    shaders(v, "Texture2D<float4> t : register(t0); float4 x(V i) : SV_Target { float4 c = t.Load(int3(i.t * 64, 0)); return float4(c.a, 1 - c.r, 1 - c.g - c.b, 1); }", "full", "x");
    v.c->Draw(3, 0);
}
static void three_numbers(Dev& v, Out& o) {  // three 32-bit numbers a texel: given at first and later, copied, drawn and read back
    static float p[64 * 64 * 3];
    for (int i = 0; i < 64 * 64 * 3; ++i) p[i] = i * 37 % 256 / 255.f;
    const DXGI_FORMAT f = DXGI_FORMAT_R32G32B32_FLOAT;
    D3D11_SUBRESOURCE_DATA d = {p, 768, 0};
    ID3D11Texture2D *t = texture(v, 64, 64, f, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d), *to = texture(v, 64, 64, f, 1, 1, D3D11_BIND_SHADER_RESOURCE, 0), *back = 0;
    if (!t || !to) return;
    D3D11_BOX box = {5, 9, 0, 22, 40, 1};
    v.c->UpdateSubresource(t, 0, &box, p + 64 * 60 + 30, 768, 0);
    v.c->CopyResource(to, t);
    srv(v, to);
    shaders(v, kTexture, "full", "load");
    v.c->Draw(3, 0);
    D3D11_TEXTURE2D_DESC s = {64, 64, 1, 1, f, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    CK(v.d->CreateTexture2D(&s, 0, &back));
    v.c->CopyResource(back, to);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(back, 0, D3D11_MAP_READ, 0, &m));
    for (int y = 0; y < 64; ++y) {
        unsigned sum = 0;
        for (int x = 0; x < 192; ++x) sum = sum * 31 + ((unsigned*)((u8*)m.pData + y * m.RowPitch))[x];
        o.number(sum);
    }
    v.c->Unmap(back, 0);
}
static void deferred(Dev& v, Out&) {
    ID3D11DeviceContext* c = 0;
    CK(v.d->CreateDeferredContext(0, &c));
    Dev w = v;
    w.c = c;
    c->OMSetRenderTargets(1, &v.rtv, 0);
    viewport(w);
    shaders(w, "", "fed", "color");
    feed(w, kTwo, 6);
    c->Draw(6, 0);
    ID3D11CommandList* l = 0;
    CK(c->FinishCommandList(FALSE, &l));
    v.c->ExecuteCommandList(l, FALSE);
}

// ---- feature level 11.1 ----

static void logic(Dev& v, Out&) {  // each operation in a field of its own
    ID3D11Device1* d = 0;
    CK(v.d->QueryInterface(__uuidof(ID3D11Device1), (void**)&d));
    ID3D11Texture2D* t = texture(v, S, S, DXGI_FORMAT_R8G8B8A8_UINT, 1, 1, D3D11_BIND_RENDER_TARGET, 0);
    ID3D11RenderTargetView* r = 0;
    CK(v.d->CreateRenderTargetView(t, 0, &r));
    v.c->OMSetRenderTargets(1, &r, 0);
    static const char x[] = "uint4 under(V i) : SV_Target { return uint4(i.p.x * 5, i.p.y * 3, i.p.x + i.p.y, 0x5A) & 255; } uint4 over(V i) : SV_Target { return uint4(0xCC, i.p.x * 7, i.p.y * 11, 0x3C) & 255; }";
    constants(v);
    shaders(v, x, "full", "under");
    v.c->Draw(3, 0);
    shaders(v, x, "full", "over");
    for (int i = 0; i < 16; ++i) {
        D3D11_BLEND_DESC1 b = {};
        b.RenderTarget[0] = {FALSE, TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, (D3D11_LOGIC_OP)i, 15};
        ID3D11BlendState1* o = 0;
        CK(d->CreateBlendState1(&b, &o));
        v.c->OMSetBlendState(o, 0, ~0u);
        D3D11_VIEWPORT p = {i % 4 * S / 4.f, i / 4 * S / 4.f, S / 4.f, S / 4.f, 0, 1};
        v.c->RSSetViewports(1, &p);
        v.c->Draw(3, 0);
        o->Release();
    }
    v.c->CopyResource(v.target, t);
}
static void no_target(Dev& v, Out& o) {  // the rasterizer state says how many samples a pixel has where nothing is drawn to
    ID3D11Device1* d = 0;
    CK(v.d->QueryInterface(__uuidof(ID3D11Device1), (void**)&d));
    static const unsigned zero[4] = {};
    ID3D11Buffer* b = buffer(v, zero, 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    D3D11_UNORDERED_ACCESS_VIEW_DESC k = {DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
    k.Buffer = {0, 4, D3D11_BUFFER_UAV_FLAG_RAW};
    ID3D11UnorderedAccessView* u = 0;
    CK(v.d->CreateUnorderedAccessView(b, &k, &u));
    shaders(v, "RWByteAddressBuffer n : register(u0); void covered(V i, uint c : SV_Coverage) { n.InterlockedAdd(0, countbits(c)); }", "full", "covered");
    constants(v);
    v.c->OMSetRenderTargetsAndUnorderedAccessViews(0, 0, 0, 0, 1, &u, 0);
    for (UINT samples : (const UINT[]){1, 4}) {
        D3D11_RASTERIZER_DESC1 q = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
        q.DepthClipEnable = TRUE, q.ForcedSampleCount = samples;
        ID3D11RasterizerState1* p = 0;
        CK(d->CreateRasterizerState1(&q, &p));
        v.c->RSSetState(p);
        v.c->Draw(3, 0);
        read_buffer(v, b, o, 1);
    }
}
static void vertex_writes(Dev& v, Out& o) {  // not on every GPU; only when it is asked for
    static const unsigned zero[4] = {};
    ID3D11Buffer* b = buffer(v, zero, 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    D3D11_UNORDERED_ACCESS_VIEW_DESC k = {DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
    k.Buffer = {0, 4, D3D11_BUFFER_UAV_FLAG_RAW};
    ID3D11UnorderedAccessView* u = 0;
    CK(v.d->CreateUnorderedAccessView(b, &k, &u));
    shaders(v, "RWByteAddressBuffer n : register(u5); V writes(uint i : SV_VertexID) { n.Store(i * 4, i * 10 + 7); V o; o.p = float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); o.t = 0; o.c = float4(1, .5, 0, 1); return o; }", "writes", "color");
    v.c->OMSetRenderTargetsAndUnorderedAccessViews(1, &v.rtv, 0, 5, 1, &u, 0);
    v.c->Draw(3, 0);
    read_buffer(v, b, o, 3);
}
static void rebound(Dev& v, Out&) {  // state bound twice, constants from another offset or discarded, and freed numbers reused
    ID3D11DeviceContext1* c1 = 0;
    CK(v.c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1));
    static u8 p1[16 * 4], p2[16 * 4];
    for (int i = 0; i < 16; ++i) p1[i * 4] = 200, p1[i * 4 + 1] = 40, p1[i * 4 + 2] = 80, p1[i * 4 + 3] = 255,
                                 p2[i * 4] = 40, p2[i * 4 + 1] = 180, p2[i * 4 + 2] = 220, p2[i * 4 + 3] = 255;
    D3D11_SUBRESOURCE_DATA d1 = {p1, 16, 0}, d2 = {p2, 16, 0};
    ID3D11Texture2D* t1 = texture(v, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d1);
    ID3D11ShaderResourceView* s1 = srv(v, t1);
    sampler(v, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP);
    ID3D11VertexShader* vs = makeVertex(v, "", "full", "vs_5_0");
    ID3D11PixelShader* ps = makePixel(v, "Texture2D<float4> t : register(t0); SamplerState s : register(s0); float4 m(V i) : SV_Target { return t.Sample(s, i.t) * i.c; }", "m", "ps_5_0");
    float two[128] = {};
    two[4] = 1, two[5] = .5f, two[6] = .25f, two[7] = 1;
    two[68] = .25f, two[69] = 1, two[70] = .75f, two[71] = 1;
    ID3D11Buffer* cb = buffer(v, two, sizeof two, D3D11_BIND_CONSTANT_BUFFER);
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0] = {TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15};
    ID3D11BlendState* b1 = 0;
    CK(v.d->CreateBlendState(&bd, &b1));
    float fac[4] = {.8f, .9f, 1, 1};
    UINT off0 = 0, off16 = 16, num16 = 16;
    auto box = [&](float x, float y, float w, float h) {
        D3D11_VIEWPORT vp = {x, y, w, h, 0, 1};
        v.c->RSSetViewports(1, &vp);
        v.c->VSSetShader(vs, 0, 0), v.c->PSSetShader(ps, 0, 0);
        v.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        v.c->Draw(3, 0);
    };
    v.c->OMSetBlendState(b1, fac, ~0u);
    c1->VSSetConstantBuffers1(0, 1, &cb, &off0, &num16), c1->PSSetConstantBuffers1(0, 1, &cb, &off0, &num16);
    box(0, 0, S / 2.f, S / 2.f);
    v.c->PSSetShaderResources(0, 1, &s1), v.c->OMSetBlendState(b1, fac, ~0u);
    c1->VSSetConstantBuffers1(0, 1, &cb, &off16, &num16), c1->PSSetConstantBuffers1(0, 1, &cb, &off16, &num16);
    box(S / 2.f, 0, S / 2.f, S / 2.f);
    ID3D11Buffer* dcb = buffer(v, two, 64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    v.c->VSSetConstantBuffers(0, 1, &dcb), v.c->PSSetConstantBuffers(0, 1, &dcb);
    box(0, S / 2.f, S / 4.f, S / 2.f);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(dcb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    float moved[16] = {0, 0, 0, 0, .5f, 1, .5f, 1};
    memcpy(m.pData, moved, sizeof moved);
    v.c->Unmap(dcb, 0);
    v.c->VSSetConstantBuffers(0, 1, &dcb), v.c->PSSetConstantBuffers(0, 1, &dcb);
    box(S / 4.f, S / 2.f, S / 4.f, S / 2.f);
    dcb->Release(), s1->Release(), t1->Release(), b1->Release();
    ID3D11Texture2D* t2 = texture(v, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_SHADER_RESOURCE, &d2);
    ID3D11ShaderResourceView* s2 = srv(v, t2);
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_INV_BLEND_FACTOR;
    ID3D11BlendState* b2 = 0;
    CK(v.d->CreateBlendState(&bd, &b2));
    v.c->OMSetBlendState(b2, fac, ~0u);
    float fresh[16] = {0, 0, 0, 0, 1, .75f, 1, 1};
    ID3D11Buffer* cb2 = buffer(v, fresh, sizeof fresh, D3D11_BIND_CONSTANT_BUFFER);
    v.c->VSSetConstantBuffers(0, 1, &cb2), v.c->PSSetConstantBuffers(0, 1, &cb2);
    box(S / 2.f, S / 2.f, S / 2.f, S / 2.f);
    cb2->Release(), b2->Release(), s2->Release(), t2->Release(), cb->Release(), ps->Release(), vs->Release(), c1->Release();
}

static const struct {
    const char* name;
    void (*draw)(Dev&, Out&);
    int close;   // how far a channel may be off
    int pixels;  // how many pixels may be off by more, at edges
} kScenes[] = {
    {"gradient", gradient, 2, 40}, {"point", point, 1, 0}, {"linear", linear, 3, 0}, {"border", border, 1, 0}, {"srgb", srgb, 2, 0}, {"load", load, 1, 0}, {"gather", gather, 1, 0}, {"mips", mips, 3, 0},
    {"BC1", blocks<DXGI_FORMAT_BC1_UNORM, 8>, 4, 0}, {"BC3", blocks<DXGI_FORMAT_BC3_UNORM, 16>, 4, 0}, {"BC5", blocks<DXGI_FORMAT_BC5_UNORM, 16>, 4, 0}, {"BC6H", blocks<DXGI_FORMAT_BC6H_UF16, 16>, 1, 0}, {"BC7", blocks<DXGI_FORMAT_BC7_UNORM, 16>, 1, 0},
    {"depth", depth, 2, 60}, {"stencil", stencil, 2, 60}, {"depth read", depth_read, 2, 60}, {"alpha", alpha, 2, 60}, {"factor", factor, 2, 60}, {"subtract", subtract, 2, 60}, {"mask", mask, 2, 60}, {"dual source", dual, 2, 0},
    {"multisample", multisample, 6, 200}, {"instances", instances, 1, 0}, {"raster", raster, 2, 60}, {"strip", strip, 2, 60}, {"geometry", geometry, 1, 60}, {"tessellation", tessellation, 4, 200},
    {"compute", compute, 1, 0}, {"append", append, 1, 0}, {"indirect", indirect, 2, 60}, {"stream output", stream, 2, 60}, {"primitives", primitives, 2, 160}, {"layered", layered<1>, 2, 60}, {"viewports", layered<4>, 2, 60}, {"clipped", clipped, 2, 160}, {"culled", culled, 2, 60}, {"streamed", streamed, 1, 0}, {"queries", queries, 1, 0}, {"dynamic", dynamic, 1, 60}, {"copies", copies, 1, 0},
    {"cube", cube, 1, 60}, {"volume", volume, 3, 0}, {"layers", layers, 1, 0}, {"targets", targets, 1, 0}, {"buffers", buffers, 1, 0}, {"large buffer", large_buffer, 1, 0}, {"arithmetic", arithmetic, 2, 40}, {"deferred", deferred, 2, 60}, {"again", again, 1, 0}, {"pieces", pieces, 1, 0},
    {"passed on", passed, 1, 0}, {"cleared", cleared, 1, 0}, {"logic", logic, 0, 0}, {"no target", no_target, 1, 0}, {"vertex writes", vertex_writes, 1, 0}, {"alpha only", alpha_only, 1, 0},
    {"four bits", four_bits, 1, 0},
    {"three numbers", three_numbers, 1, 0},
    {"rebound", rebound, 1, 0},
};

static void run(Dev& v, void (*draw)(Dev&, Out&), Out& o) {
    v.c->ClearState();
    v.target = texture(v, S, S, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET, 0);
    CK(v.d->CreateRenderTargetView(v.target, 0, &v.rtv));
    float dark[4] = {.1f, .2f, .3f, 1};
    v.c->ClearRenderTargetView(v.rtv, dark);
    v.c->OMSetRenderTargets(1, &v.rtv, 0);
    viewport(v);
    draw(v, o);
    if (g_failed) return;
    D3D11_TEXTURE2D_DESC t = {S, S, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Texture2D* s = 0;
    CK(v.d->CreateTexture2D(&t, 0, &s));
    v.c->CopyResource(s, v.target);
    D3D11_MAPPED_SUBRESOURCE m;
    CK(v.c->Map(s, 0, D3D11_MAP_READ, 0, &m));
    for (UINT y = 0; y < S; ++y) memcpy(o.pixels + y * S * 4, (u8*)m.pData + y * m.RowPitch, S * 4);
    v.c->Unmap(s, 0);
    s->Release(), v.rtv->Release(), v.target->Release();
    HRESULT lost = v.d->GetDeviceRemovedReason();
    if (FAILED(lost)) printf("    %s: the device is gone: %08lx\n", g_where, lost), g_failed = true;
}
static int larger(int a, int b) { return a > b ? a : b; }
static void save(const char* scene, const char* who, const u8* p) {
    char n[80];
    snprintf(n, sizeof n, "C:\\gpu-%s-%s.raw", scene, who);
    if (FILE* f = fopen(n, "wb")) fwrite(p, 1, S * S * 4, f), fclose(f);
}

// A frame of many objects or of a costly pixel shader, at 1280x720 with depth.
static double frame_time(Dev& v, int objects, int steps, bool each, int frames) {
    static const char x[] = "Texture2D t : register(t0); SamplerState s : register(s0); cbuffer O : register(b1) { float4 at; };\n"
        "V cube(uint i : SV_VertexID) { uint f = i / 6, k = i % 6; float2 q = float2(k == 1 || k == 2 || k == 4, k == 2 || k == 4 || k == 5) * 2 - 1; float3 p = f < 2 ? float3(q, f ? 1 : -1) : f < 4 ? float3(q.x, f & 1 ? 1 : -1, q.y) : float3(f & 1 ? 1 : -1, q);\n"
        " float a = at.w; p.xz = float2(p.x * cos(a) - p.z * sin(a), p.x * sin(a) + p.z * cos(a)); p.yz = float2(p.y * cos(a) - p.z * sin(a), p.y * sin(a) + p.z * cos(a)); V o; o.p = float4(p * k0.x * float3(.5625, 1, .3) + at.xyz, 1); o.t = q; o.c = float4(p * .5 + .5, 1); return o; }\n"
        "float4 lit(V i) : SV_Target { float4 c = t.Sample(s, i.t); for (int n = 0; n < (int)k0.y; ++n) c.rgb = c.rgb * .9 + .1 * abs(sin(c.gbr * 5 + i.c.rgb * n)); return c * i.c; }\n";
    v.c->ClearState();
    ID3D11Texture2D *t = texture(v, 1280, 720, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_RENDER_TARGET, 0), *z = texture(v, 1280, 720, DXGI_FORMAT_D32_FLOAT, 1, 1, D3D11_BIND_DEPTH_STENCIL, 0);
    ID3D11RenderTargetView* r = 0;
    ID3D11DepthStencilView* d = 0;
    CK0(v.d->CreateRenderTargetView(t, 0, &r));
    CK0(v.d->CreateDepthStencilView(z, 0, &d));
    v.c->OMSetRenderTargets(1, &r, d);
    viewport(v, 1280, 720);
    static u8 p[64 * 64 * 4];
    checker(p, 64, 64);
    D3D11_SUBRESOURCE_DATA pd = {p, 256, 0};
    srv(v, texture(v, 64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, D3D11_BIND_SHADER_RESOURCE, &pd));
    sampler(v, D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP);
    shaders(v, x, objects ? "cube" : "full", "lit");
    constants(v, .05f, float(steps));
    ID3D11Buffer* b = buffer(v, 0, 16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    v.c->VSSetConstantBuffers(1, 1, &b);
    D3D11_TEXTURE2D_DESC sd = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Texture2D* st = 0;
    CK0(v.d->CreateTexture2D(&sd, 0, &st));
    LARGE_INTEGER f, t0 = {}, t1;
    QueryPerformanceFrequency(&f);
    for (int n = -3; n < frames; ++n) {
        if (!n) QueryPerformanceCounter(&t0);
        float bg[4] = {.1f, .2f, .3f, 1};
        v.c->ClearRenderTargetView(r, bg);
        v.c->ClearDepthStencilView(d, D3D11_CLEAR_DEPTH, 1, 0);
        for (int i = 0; i < objects; ++i) {
            D3D11_MAPPED_SUBRESOURCE m;
            if (i && !each) {  // all in one place
                v.c->Draw(36, 0);
                continue;
            }
            CK0(v.c->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            float at[4] = {-.95f + 1.9f * (i % 50) / 50, -.95f + 1.9f * (i / 50 % 40) / 40, .5f, n * .05f + i};
            memcpy(m.pData, at, 16);
            v.c->Unmap(b, 0);
            v.c->Draw(36, 0);
        }
        if (!objects) v.c->Draw(3, 0);
        D3D11_BOX one = {0, 0, 0, 1, 1, 1};
        v.c->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, &one);
        D3D11_MAPPED_SUBRESOURCE m;
        CK0(v.c->Map(st, 0, D3D11_MAP_READ, 0, &m));  // until it is drawn
        v.c->Unmap(st, 0);
    }
    QueryPerformanceCounter(&t1);
    return (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart / frames;
}

int main(int argc, char** argv) {
    bool talk = argc > 1 && !strcmp(argv[argc - 1], "-v");
    const char* only = argc > 1 + talk ? argv[1] : 0;
    static const D3D_FEATURE_LEVEL kLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    Dev v[2] = {};
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;  // the GPU's
    for (int i = 0; i < 2; ++i) {
        D3D_FEATURE_LEVEL l;
        g_where = i ? "GPU" : "WARP";
        HRESULT h = D3D11CreateDevice(0, i ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, 0, 0, kLevels, 2, D3D11_SDK_VERSION, &v[i].d, &l, &v[i].c);
        if (FAILED(h)) return printf("%s: no device: %08lx\n", g_where, h), 2;
        level = l;
        if (talk) printf("%s: feature level %x\n", g_where, l);
    }
    if (argc > 1 && !strcmp(argv[1], "-b")) {
        static const struct { const char* name; int objects, steps; bool each; } kLoads[] = {{"one textured triangle", 0, 0, false}, {"100 cubes, constants for each", 100, 0, true}, {"2000 cubes, constants once", 2000, 0, false}, {"the whole target, 50 steps a pixel", 0, 50, false}};
        for (auto& l : kLoads) {
            double t[2];
            printf("%-36s", l.name);
            for (int i = 0; i < 2; ++i) {
                g_where = i ? "GPU" : "WARP";
                printf(" %s %7.2f ms", g_where, t[i] = frame_time(v[i], l.objects, l.steps, l.each, 30));
                fflush(stdout);
            }
            printf("\n");
        }
        return g_failed;
    }
    int good = 0, all = 0;
    static Out o[2];
    for (auto& s : kScenes) {
        if (only ? strcmp(only, s.name) : s.draw == vertex_writes || s.draw == layered<4>) continue;  // not every phone has these
        if ((s.draw == logic || s.draw == no_target) && level < D3D_FEATURE_LEVEL_11_1) {
            printf("%s: not at the GPU's feature level\n", s.name);
            continue;
        }
        ++all;
        g_failed = false;
        memset(o, 0, sizeof o);
        for (int i = 0; i < 2; ++i) g_where = i ? "GPU" : "WARP", run(v[i], s.draw, o[i]);
        int worst = 0, off = 0, x = -1, y = -1;
        for (UINT i = 0; i < S * S; ++i) {
            int d = 0;
            for (int c = 0; c < 4; ++c) d = larger(d, abs(o[0].pixels[i * 4 + c] - o[1].pixels[i * 4 + c]));
            worst = larger(worst, d);
            if (d > s.close && !off++) x = i % S, y = i / S;
        }
        int numbers = 0;
        for (int i = 0; i < 64; ++i) numbers += o[0].numbers[i] != o[1].numbers[i];
        bool ok = !g_failed && off <= s.pixels && !numbers;
        good += ok;
        printf("%s: %s\n", s.name, ok ? "same" : "DIFFERENT");
        if (!ok || talk) {
            if (off) printf("    %d pixels off, by up to %d, first %d,%d: %08x, not %08x\n", off, worst, x, y, ((unsigned*)o[1].pixels)[y * S + x], ((unsigned*)o[0].pixels)[y * S + x]);
            for (int i = 0, n = 0; i < 64 && n < 6; ++i)
                if (o[0].numbers[i] != o[1].numbers[i]) printf("    number %d is %u, not %u\n", i, o[1].numbers[i], o[0].numbers[i]), ++n;
            save(s.name, "warp", o[0].pixels), save(s.name, "gpu", o[1].pixels);
        }
        fflush(stdout);
    }
    printf("%d of %d scenes are the same\n", good, all);
    return good != all;
}
