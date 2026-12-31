// Direct3D 9 in small scenes: fixed stages, shaders of all models, states, formats, queries. Whoever draws, the GPU by PocketNT's
// driver or the processor by WARP, the pictures have to be the same but for single pixels at edges.
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
static IDirect3D9* d3d;
static IDirect3DDevice9* d;
static HWND w;
static const int S = 128;
#define T(x)                                             \
    do {                                                 \
        HRESULT h_ = (x);                                \
        if (FAILED(h_)) printf("  %s: %08lx\n", #x, h_); \
    } while (0)
static DWORD fl(float f) {
    DWORD x;
    memcpy(&x, &f, 4);
    return x;
}
struct P {
    float x, y, z, w;
    DWORD c;
    float u, v;
};
enum { FP = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1 };
struct Q {
    float x, y, z, nx, ny, nz;
    DWORD c;
    float u, v;
};
enum { FQ = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1 };
static DWORD px(int x, int y) { return D3DCOLOR_ARGB(x * 2 ^ y, x * 4 & 255, y * 4 & 255, (x ^ y) * 4 & 255); }
static IDirect3DTexture9* tex(D3DFORMAT f, int n = 64, int lv = 1, D3DPOOL pool = D3DPOOL_MANAGED) {
    IDirect3DTexture9* t = 0;
    T(d->CreateTexture(n, n, lv, 0, f, pool, &t, 0));
    if (!t) return 0;
    for (int l = 0; l < (int)t->GetLevelCount(); ++l) {
        int m = n >> l;
        D3DLOCKED_RECT r;
        T(t->LockRect(l, &r, 0, 0));
        for (int y = 0; y < m; ++y)
            for (int x = 0; x < m; ++x) {
                BYTE* p = (BYTE*)r.pBits + y * r.Pitch;
                DWORD c = px(x << l, y << l);
                if (l) c ^= 0xFF << (l * 4);
                switch ((int)f) {
                    case D3DFMT_A8R8G8B8:
                    case D3DFMT_X8R8G8B8:
                    case D3DFMT_A8B8G8R8:
                        ((DWORD*)p)[x] = c;
                        break;
                    case D3DFMT_R5G6B5:
                    case D3DFMT_A1R5G5B5:
                    case D3DFMT_X1R5G5B5:
                    case D3DFMT_A4R4G4B4:
                    case D3DFMT_A8L8:
                    case D3DFMT_V8U8:
                        ((WORD*)p)[x] = (WORD)(c >> 3);
                        break;
                    case D3DFMT_L8:
                    case D3DFMT_A8:
                        p[x] = (BYTE)c;
                        break;
                    case D3DFMT_L16:
                        ((WORD*)p)[x] = (WORD)(c * 7);
                        break;
                    case D3DFMT_A16B16G16R16F: {
                        WORD* q = (WORD*)p + x * 4;
                        q[0] = 0x3000 + x * 40;
                        q[1] = 0x3400 + y * 20;
                        q[2] = 0x3800;
                        q[3] = 0x3C00;
                        break;
                    }
                    case D3DFMT_R32F:
                        ((float*)p)[x] = x / 64.f;
                        break;
                    case D3DFMT_G16R16F:
                        ((WORD*)p)[x * 2] = 0x3000 + x * 40, ((WORD*)p)[x * 2 + 1] = 0x3400 + y * 20;
                        break;
                    case D3DFMT_DXT1:
                    case D3DFMT_DXT3:
                    case D3DFMT_DXT5:
                        if (!(x & 3) && !(y & 3)) {
                            int b = f == D3DFMT_DXT1 ? 8 : 16;
                            BYTE* q = (BYTE*)r.pBits + y / 4 * r.Pitch + x / 4 * b;
                            DWORD z = x * 0x1234567u + y * 0x89ABCDu;
                            if (b == 16) {
                                q[0] = 255 - x;
                                q[1] = y;
                                memcpy(q + 2, &z, 4);
                                q[6] = x;
                                q[7] = y;
                                q += 8;
                            }
                            ((WORD*)q)[0] = 0xF800 | x;
                            ((WORD*)q)[1] = (WORD)(y << 5 | 7);
                            memcpy(q + 4, &z, 4);
                        }
                        break;
                }
            }
        T(t->UnlockRect(l));
    }
    return t;
}
static void quad(float x0, float y0, float x1, float y1, float z = .5f, DWORD c = 0xFFFFFFFF, float u = 1) {
    P v[] = {{x0, y0, z, 1, c, 0, 0}, {x1, y0, z, 1, c, u, 0}, {x0, y1, z, 1, c, 0, u}, {x1, y1, z, 1, c, u, u}};
    d->SetFVF(FP);
    T(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof *v));
}
static void rs(D3DRENDERSTATETYPE s, DWORD v) { d->SetRenderState(s, v); }
static void ts(int s, D3DTEXTURESTAGESTATETYPE t, DWORD v) { d->SetTextureStageState(s, t, v); }
static void ss(int s, D3DSAMPLERSTATETYPE t, DWORD v) { d->SetSamplerState(s, t, v); }
static void modulate() {
    ts(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    ts(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
}
static D3DMATRIX look() {
    float n = 1, f = 20, a = 1.2f;
    D3DMATRIX m{};
    m._11 = a;
    m._22 = a;
    m._33 = f / (f - n);
    m._34 = 1;
    m._43 = -n * f / (f - n);
    return m;
}
static void camera(float ry) {
    D3DMATRIX m{}, v{};
    float c = cosf(ry), s = sinf(ry);
    m._11 = c;
    m._13 = -s;
    m._22 = 1;
    m._31 = s;
    m._33 = c;
    m._44 = 1;
    v._11 = v._22 = v._33 = v._44 = 1;
    v._43 = 4;
    d->SetTransform(D3DTS_WORLD, &m);
    d->SetTransform(D3DTS_VIEW, &v);
    D3DMATRIX p = look();
    d->SetTransform(D3DTS_PROJECTION, &p);
}
static void box(DWORD c = 0xFFFFFFFF) {
    static const float N[6][3] = {{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}};
    Q v[24];
    WORD ix[36];
    int k = 0, n = 0;
    for (auto& a : N) {
        float b[3] = {a[1], a[2], a[0]}, e[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        for (int i = 0; i < 4; ++i) {
            float s = i & 1 ? 1 : -1, t = i & 2 ? 1 : -1;
            v[k + i] = {a[0] + s * b[0] + t * e[0],
                        a[1] + s * b[1] + t * e[1],
                        a[2] + s * b[2] + t * e[2],
                        a[0],
                        a[1],
                        a[2],
                        c,
                        (s + 1) / 2,
                        (t + 1) / 2};
        }
        for (int i : {0, 1, 2, 2, 1, 3}) ix[n++] = k + i;
        k += 4;
    }
    d->SetFVF(FQ);
    T(d->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 24, 12, ix, D3DFMT_INDEX16, v, sizeof *v));
}
static IDirect3DVertexShader9* vs(const char* s, const char* m) {
    ID3DBlob *b = 0, *e = 0;
    if (FAILED(D3DCompile(s, strlen(s), 0, 0, 0, "m", m, 0, 0, &b, &e))) {
        printf("  %s: %s\n", m, e ? (char*)e->GetBufferPointer() : "?");
        return 0;
    }
    IDirect3DVertexShader9* r = 0;
    T(d->CreateVertexShader((DWORD*)b->GetBufferPointer(), &r));
    return r;
}
static IDirect3DPixelShader9* ps(const char* s, const char* m) {
    ID3DBlob *b = 0, *e = 0;
    if (FAILED(D3DCompile(s, strlen(s), 0, 0, 0, "m", m, 0, 0, &b, &e))) {
        printf("  %s: %s\n", m, e ? (char*)e->GetBufferPointer() : "?");
        return 0;
    }
    IDirect3DPixelShader9* r = 0;
    T(d->CreatePixelShader((DWORD*)b->GetBufferPointer(), &r));
    return r;
}
static const char kVs[] =
    "float4x4 mm:register(c0);float4 k:register(c4);struct O{float4 p:POSITION;float4 c:COLOR0;float2 u:TEXCOORD0;float3 n:TEXCOORD1;};O "
    "m(float4 p:POSITION,float3 n:NORMAL,float4 c:COLOR,float2 u:TEXCOORD){O o;o.p=mul(p,mm);o.c=c*k;o.u=u;o.n=n;return o;}";
static void shader_matrix() {
    D3DMATRIX a, b, c, m{};
    d->GetTransform(D3DTS_WORLD, &a);
    d->GetTransform(D3DTS_VIEW, &b);
    d->GetTransform(D3DTS_PROJECTION, &c);
    auto mul = [](D3DMATRIX x, D3DMATRIX y) {
        D3DMATRIX r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                r.m[i][j] = 0;
                for (int k = 0; k < 4; ++k) r.m[i][j] += x.m[i][k] * y.m[k][j];
            }
        return r;
    };
    a = mul(mul(a, b), c);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) m.m[i][j] = a.m[j][i];
    d->SetVertexShaderConstantF(0, &m.m[0][0], 4);
    float k[4] = {1, .8f, .6f, 1};
    d->SetVertexShaderConstantF(4, k, 1);
}
static void s_color() {
    P v[] = {{64, 8, .5f, 1, 0xFFFF0000, 0, 0}, {120, 120, .5f, 1, 0xFF00FF00, 0, 0}, {8, 120, .5f, 1, 0xFF0000FF, 0, 0}};
    d->SetFVF(FP);
    T(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, v, sizeof *v));
}
static void s_flat() {
    rs(D3DRS_SHADEMODE, D3DSHADE_FLAT);
    s_color();
}
static void s_formats() {
    static const D3DFORMAT F[] = {D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8,      D3DFMT_R5G6B5, D3DFMT_A1R5G5B5,
                                  D3DFMT_X1R5G5B5, D3DFMT_A4R4G4B4,      D3DFMT_L8,     D3DFMT_A8,
                                  D3DFMT_A8L8,     D3DFMT_V8U8,          D3DFMT_DXT1,   D3DFMT_DXT3,
                                  D3DFMT_DXT5,     D3DFMT_A16B16G16R16F, D3DFMT_R32F,   D3DFMT_G16R16F};
    modulate();
    int i = 0;
    for (auto f : F) {
        if (FAILED(d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, f))) {
            printf("  no format %d\n", f);
            ++i;
            continue;
        }
        auto* t = tex(f, 32);
        d->SetTexture(0, t);
        quad(i % 4 * 32 - .5f, i / 4 * 32 - .5f, i % 4 * 32 + 31.5f, i / 4 * 32 + 31.5f);
        d->SetTexture(0, 0);
        if (t) t->Release();
        ++i;
    }
}
static void s_mips() {
    auto* t = tex(D3DFMT_A8R8G8B8, 64, 0);
    modulate();
    d->SetTexture(0, t);
    ss(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    ss(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    ss(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    quad(0, 0, 60, 60, .5f, -1, 2.5f);
    quad(64, 0, 127, 63, .5f, -1, .5f);
    ss(0, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
    ss(0, D3DSAMP_MAXMIPLEVEL, 2);
    quad(0, 64, 60, 124);
    ss(0, D3DSAMP_MAXMIPLEVEL, 0);
    d->SetTexture(0, 0);
    t->Release();
}
static void s_address() {
    auto* t = tex(D3DFMT_A8R8G8B8, 16);
    modulate();
    d->SetTexture(0, t);
    DWORD M[] = {D3DTADDRESS_WRAP, D3DTADDRESS_MIRROR, D3DTADDRESS_CLAMP, D3DTADDRESS_BORDER};
    for (int i = 0; i < 4; ++i) {
        ss(0, D3DSAMP_ADDRESSU, M[i]);
        ss(0, D3DSAMP_ADDRESSV, M[i]);
        ss(0, D3DSAMP_BORDERCOLOR, 0xFF40C080);
        quad(i % 2 * 64, i / 2 * 64, i % 2 * 64 + 60, i / 2 * 64 + 60, .5f, -1, 3);
    }
    d->SetTexture(0, 0);
    t->Release();
}
static void s_light() {
    camera(.6f);
    rs(D3DRS_LIGHTING, 1);
    rs(D3DRS_ZENABLE, 1);
    rs(D3DRS_AMBIENT, 0xFF202020);
    D3DLIGHT9 l{};
    l.Type = D3DLIGHT_DIRECTIONAL;
    l.Diffuse = {1, .9f, .7f, 1};
    l.Direction = {.5f, -.6f, 1};
    d->SetLight(0, &l);
    d->LightEnable(0, 1);
    D3DLIGHT9 p{};
    p.Type = D3DLIGHT_POINT;
    p.Diffuse = {0, 0, 1, 1};
    p.Specular = {1, 1, 1, 1};
    p.Position = {2, 2, -3};
    p.Range = 20;
    p.Attenuation0 = 1;
    p.Attenuation1 = .05f;
    d->SetLight(1, &p);
    d->LightEnable(1, 1);
    D3DMATERIAL9 m{};
    m.Diffuse = {.8f, .8f, .8f, 1};
    m.Ambient = {1, 1, 1, 1};
    m.Specular = {1, 1, 1, 1};
    m.Power = 20;
    d->SetMaterial(&m);
    rs(D3DRS_SPECULARENABLE, 1);
    rs(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL);
    box();
    d->LightEnable(0, 0);
    d->LightEnable(1, 0);
}
static void s_textured() {
    camera(-.5f);
    rs(D3DRS_ZENABLE, 1);
    auto* t = tex(D3DFMT_A8R8G8B8, 64, 0);
    d->SetTexture(0, t);
    modulate();
    ss(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    ss(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    box(0xFFFFFFFF);
    d->SetTexture(0, 0);
    t->Release();
}
static void s_fog() {
    camera(.8f);
    rs(D3DRS_ZENABLE, 1);
    rs(D3DRS_FOGENABLE, 1);
    rs(D3DRS_FOGCOLOR, 0xFF80C0FF);
    rs(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
    rs(D3DRS_FOGSTART, fl(3));
    rs(D3DRS_FOGEND, fl(5));
    box(0xFFC04000);
}
static void s_pixelfog() {
    camera(.8f);
    rs(D3DRS_ZENABLE, 1);
    rs(D3DRS_FOGENABLE, 1);
    rs(D3DRS_FOGCOLOR, 0xFF80C0FF);
    rs(D3DRS_FOGTABLEMODE, D3DFOG_EXP2);
    rs(D3DRS_FOGDENSITY, fl(.25f));
    box(0xFFC04000);
}
static void s_alpha() {
    auto* t = tex(D3DFMT_A8R8G8B8);
    modulate();
    d->SetTexture(0, t);
    rs(D3DRS_ALPHATESTENABLE, 1);
    rs(D3DRS_ALPHAREF, 100);
    rs(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    quad(0, 0, 64, 64);
    rs(D3DRS_ALPHAFUNC, D3DCMP_LESSEQUAL);
    quad(64, 0, 128, 64);
    rs(D3DRS_ALPHATESTENABLE, 0);
    rs(D3DRS_ALPHABLENDENABLE, 1);
    rs(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    rs(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    quad(0, 64, 64, 128);
    rs(D3DRS_SRCBLEND, D3DBLEND_ONE);
    rs(D3DRS_DESTBLEND, D3DBLEND_ONE);
    rs(D3DRS_BLENDOP, D3DBLENDOP_REVSUBTRACT);
    quad(64, 64, 128, 128);
    d->SetTexture(0, 0);
    t->Release();
}
static void s_stencil() {
    rs(D3DRS_STENCILENABLE, 1);
    rs(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
    rs(D3DRS_STENCILREF, 3);
    rs(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
    rs(D3DRS_COLORWRITEENABLE, 0);
    quad(30, 30, 90, 90);
    rs(D3DRS_COLORWRITEENABLE, 15);
    rs(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
    rs(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
    quad(0, 0, 128, 60, .5f, 0xFFFF8000);
    rs(D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL);
    quad(0, 60, 128, 128, .5f, 0xFF0080FF);
}
static void s_scissor() {
    rs(D3DRS_SCISSORTESTENABLE, 1);
    RECT r{20, 30, 100, 90};
    d->SetScissorRect(&r);
    quad(0, 0, 128, 128, .5f, 0xFFFF00FF);
    D3DVIEWPORT9 v{40, 40, 40, 40, 0, 1};
    d->SetViewport(&v);
    rs(D3DRS_SCISSORTESTENABLE, 0);
    d->Clear(0, 0, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0);
    D3DRECT cr{45, 45, 60, 60};
    d->Clear(1, &cr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1, 0);
}
static void s_stages() {
    auto *a = tex(D3DFMT_A8R8G8B8), *b = tex(D3DFMT_DXT1);
    d->SetTexture(0, a);
    d->SetTexture(1, b);
    ts(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    ts(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    ts(1, D3DTSS_TEXCOORDINDEX, 0);
    ts(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    ts(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    rs(D3DRS_TEXTUREFACTOR, 0xFF8040C0);
    DWORD O[] = {D3DTOP_ADDSIGNED, D3DTOP_BLENDFACTORALPHA, D3DTOP_MODULATE2X,        D3DTOP_DOTPRODUCT3, D3DTOP_SUBTRACT,
                 D3DTOP_LERP,      D3DTOP_MULTIPLYADD,      D3DTOP_BLENDTEXTUREALPHA, D3DTOP_ADDSMOOTH};
    ts(1, D3DTSS_COLORARG0, D3DTA_TFACTOR);
    int i = 0;
    for (DWORD o : O) {
        ts(1, D3DTSS_COLOROP, o);
        quad(i % 3 * 42, i / 3 * 42, i % 3 * 42 + 40, i / 3 * 42 + 40);
        ++i;
    }
    d->SetTexture(0, 0);
    d->SetTexture(1, 0);
    ts(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    a->Release();
    b->Release();
}
static void shaded(const char* vm, const char* pm, const char* code) {
    camera(.7f);
    shader_matrix();
    rs(D3DRS_ZENABLE, 1);
    auto* v = vs(kVs, vm);
    auto* p = ps(code, pm);
    auto* t = tex(D3DFMT_A8R8G8B8, 64, 0);
    d->SetTexture(0, t);
    ss(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    ss(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetVertexShader(v);
    d->SetPixelShader(p);
    float c[4] = {.25f, .5f, .75f, 1};
    d->SetPixelShaderConstantF(0, c, 1);
    int n[4] = {5, 0, 1, 0};
    d->SetPixelShaderConstantI(0, n, 1);
    BOOL yes = 1;
    d->SetPixelShaderConstantB(0, &yes, 1);
    box(0xFFFFFFFF);
    d->SetVertexShader(0);
    d->SetPixelShader(0);
    d->SetTexture(0, 0);
    t->Release();
    if (v) v->Release();
    if (p) p->Release();
}
static void s_sm1() {
    shaded("vs_1_1", "ps_2_0", "sampler s:register(s0);float4 m(float4 c:COLOR0,float2 u:TEXCOORD0):COLOR{return tex2D(s,u)*c;}");
}
static void s_sm2() {
    shaded("vs_2_0", "ps_2_0",
           "sampler s:register(s0);float4 k:register(c0);float4 m(float4 c:COLOR0,float2 u:TEXCOORD0,float3 n:TEXCOORD1):COLOR{float3 "
           "l=normalize(float3(.4,.5,-.8));float4 t=tex2D(s,u*2);clip(t.a-.2);return "
           "float4(t.rgb*saturate(dot(n,l)+.3)+pow(k.rgb,3),lerp(t.a,c.a,.5));}");
}
static void s_sm3() {
    shaded("vs_3_0", "ps_3_0",
           "sampler s:register(s0);float4 k:register(c0);int n:register(i0);bool b:register(b0);float4 m(float4 c:COLOR0,float2 "
           "u:TEXCOORD0,float3 q:TEXCOORD1,float2 at:VPOS,float f:VFACE):COLOR{float4 a=0;for(int "
           "i=0;i<n;++i){a+=tex2Dlod(s,float4(u+i*.03,0,i*.5));}a/=5;if(b)a.r=frac(at.x/16);if(a.g>.5)a.b=ddx(u.x)*20;return "
           "a+f*.1+float4(sin(u.x*6),cos(u.y*6),0,0)*.1;}");
}
static void s_target() {
    IDirect3DTexture9* t;
    T(d->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, 0));
    IDirect3DSurface9 *s, *o;
    t->GetSurfaceLevel(0, &s);
    d->GetRenderTarget(0, &o);
    d->SetRenderTarget(0, s);
    IDirect3DSurface9* z = 0;
    d->GetDepthStencilSurface(&z);
    d->SetDepthStencilSurface(0);
    d->Clear(0, 0, D3DCLEAR_TARGET, 0xFF103050, 1, 0);
    quad(10, 10, 50, 40, .5f, 0xFFFFFF00);
    d->SetRenderTarget(0, o);
    d->SetDepthStencilSurface(z);
    d->SetTexture(0, t);
    modulate();
    quad(0, 0, 64, 64);
    d->SetTexture(0, 0);
    RECT a{8, 8, 56, 44}, b{70, 70, 120, 126};
    T(d->StretchRect(s, &a, o, &b, D3DTEXF_LINEAR));
    RECT c{90, 10, 110, 40};
    T(d->ColorFill(s, 0, 0xFFFF0000));
    T(d->StretchRect(s, 0, o, &c, D3DTEXF_POINT));
    z->Release();
    s->Release();
    o->Release();
    t->Release();
}
static void s_buffers() {
    IDirect3DVertexBuffer9* v;
    IDirect3DIndexBuffer9* i;
    T(d->CreateVertexBuffer(4096, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, FP, D3DPOOL_DEFAULT, &v, 0));
    T(d->CreateIndexBuffer(600, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &i, 0));
    d->SetStreamSource(0, v, 0, sizeof(P));
    d->SetIndices(i);
    d->SetFVF(FP);
    for (int k = 0; k < 16; ++k) {
        P* p;
        WORD* x;
        DWORD fl_ = k && k % 8 ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD;
        int at = k % 8;
        T(v->Lock(at * 4 * sizeof(P), 4 * sizeof(P), (void**)&p, fl_));
        T(i->Lock(at * 12, 12, (void**)&x, fl_));
        float X = k % 4 * 32, Y = k / 4 * 32;
        DWORD c = 0xFF000000 | k * 0x0F1D35;
        for (int q = 0; q < 4; ++q) p[q] = {X + (q & 1) * 28, Y + (q >> 1) * 28, .5f, 1, c, 0, 0};
        for (int q = 0; q < 6; ++q) x[q] = "\0\1\2\2\1\3"[q];
        v->Unlock();
        i->Unlock();
        T(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, at * 4, 0, 4, at * 6, 2));
    }
    d->SetStreamSource(0, 0, 0, 0);
    d->SetIndices(0);
    v->Release();
    i->Release();
}
static void s_fan() {
    P v[10];
    v[0] = {64, 64, .5f, 1, 0xFFFFFFFF, 0, 0};
    for (int i = 1; i < 10; ++i) {
        float a = (i - 1) * .7854f;
        v[i] = {64 + 50 * cosf(a), 64 + 50 * sinf(a), .5f, 1, 0xFF000000 | (i * 0x1C3A57), 0, 0};
    }
    d->SetFVF(FP);
    T(d->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 8, v, sizeof *v));
    for (auto& p : v) p.y -= 6, p.c = 0xFFFFFF00;
    T(d->DrawPrimitiveUP(D3DPT_LINESTRIP, 9, v, sizeof *v));
}
static void s_points() {
    P v[4] = {{30, 30, .5f, 1, 0xFFFF0000, 0, 0},
              {90, 30, .5f, 1, 0xFF00FF00, 0, 0},
              {30, 90, .5f, 1, 0xFF0000FF, 0, 0},
              {90, 90, .5f, 1, 0xFFFFFFFF, 0, 0}};
    auto* t = tex(D3DFMT_A8R8G8B8, 32);
    rs(D3DRS_POINTSIZE, fl(20));
    d->SetFVF(FP);
    T(d->DrawPrimitiveUP(D3DPT_POINTLIST, 2, v, sizeof *v));
    rs(D3DRS_POINTSPRITEENABLE, 1);
    modulate();
    d->SetTexture(0, t);
    T(d->DrawPrimitiveUP(D3DPT_POINTLIST, 2, v + 2, sizeof *v));
    d->SetTexture(0, 0);
    t->Release();
}
static void s_cube() {
    IDirect3DCubeTexture9* t;
    T(d->CreateCubeTexture(16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, 0));
    for (int f = 0; f < 6; ++f) {
        D3DLOCKED_RECT r;
        T(t->LockRect((D3DCUBEMAP_FACES)f, 0, &r, 0, 0));
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                ((DWORD*)((BYTE*)r.pBits + y * r.Pitch))[x] = 0xFF000000 | (f + 1) * 0x2A1507 * (x / 4 + 1) ^ y * 8;
        t->UnlockRect((D3DCUBEMAP_FACES)f, 0);
    }
    IDirect3DVolumeTexture9* v;
    T(d->CreateVolumeTexture(8, 8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &v, 0));
    D3DLOCKED_BOX b;
    T(v->LockBox(0, &b, 0, 0));
    for (int z = 0; z < 8; ++z)
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                ((DWORD*)((BYTE*)b.pBits + z * b.SlicePitch + y * b.RowPitch))[x] = 0xFF000000 | x * 32 << 16 | y * 32 << 8 | z * 32;
    v->UnlockBox(0);
    camera(.7f);
    shader_matrix();
    rs(D3DRS_ZENABLE, 1);
    auto* q = vs(kVs, "vs_2_0");
    auto* p =
        ps("samplerCUBE s:register(s0);sampler3D v:register(s1);float4 m(float2 u:TEXCOORD0,float3 n:TEXCOORD1):COLOR{return "
           "u.x<.5?texCUBE(s,n+float3(u,0)*.5):tex3D(v,float3(u,n.x*.5+.5));}",
           "ps_2_0");
    d->SetTexture(0, t);
    d->SetTexture(1, v);
    d->SetVertexShader(q);
    d->SetPixelShader(p);
    box();
    d->SetVertexShader(0);
    d->SetPixelShader(0);
    d->SetTexture(0, 0);
    d->SetTexture(1, 0);
    t->Release();
    v->Release();
}
static void s_instances() {
    struct V {
        float x, y;
    };
    struct I {
        float x, y;
        DWORD c;
    };
    IDirect3DVertexBuffer9 *a, *b;
    IDirect3DIndexBuffer9* i;
    IDirect3DVertexDeclaration9* e;
    D3DVERTEXELEMENT9 E[] = {{0, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_POSITION, 0},
                             {1, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
                             {1, 8, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
                             D3DDECL_END()};
    T(d->CreateVertexDeclaration(E, &e));
    T(d->CreateVertexBuffer(sizeof(V) * 4, 0, 0, D3DPOOL_MANAGED, &a, 0));
    T(d->CreateVertexBuffer(sizeof(I) * 9, 0, 0, D3DPOOL_MANAGED, &b, 0));
    T(d->CreateIndexBuffer(12, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &i, 0));
    V* v;
    a->Lock(0, 0, (void**)&v, 0);
    for (int k = 0; k < 4; ++k) v[k] = {(k & 1) * .5f, (k >> 1) * -.5f};
    a->Unlock();
    I* n;
    b->Lock(0, 0, (void**)&n, 0);
    for (int k = 0; k < 9; ++k) n[k] = {k % 3 * .65f - .95f, .95f - k / 3 * .65f, 0xFF000000 | (k + 1) * 0x1B2C3D};
    b->Unlock();
    WORD* x;
    i->Lock(0, 0, (void**)&x, 0);
    for (int k = 0; k < 6; ++k) x[k] = "\0\1\2\2\1\3"[k];
    i->Unlock();
    auto* s =
        vs("struct O{float4 p:POSITION;float4 c:COLOR;};O m(float2 p:POSITION,float2 o:TEXCOORD,float4 c:COLOR){O "
           "r;r.p=float4(p+o,.5,1);r.c=c;return r;}",
           "vs_3_0");
    auto* p = ps("float4 m(float4 c:COLOR):COLOR{return c;}", "ps_3_0");
    d->SetVertexDeclaration(e);
    d->SetStreamSource(0, a, 0, sizeof(V));
    d->SetStreamSource(1, b, 0, sizeof(I));
    d->SetIndices(i);
    d->SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | 9);
    d->SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1);
    d->SetVertexShader(s);
    d->SetPixelShader(p);
    T(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2));
    d->SetStreamSourceFreq(0, 1);
    d->SetStreamSourceFreq(1, 1);
    d->SetVertexShader(0);
    d->SetPixelShader(0);
    d->SetStreamSource(0, 0, 0, 0);
    d->SetStreamSource(1, 0, 0, 0);
    d->SetIndices(0);
}
static void s_query() {
    IDirect3DQuery9* q = 0;
    T(d->CreateQuery(D3DQUERYTYPE_OCCLUSION, &q));
    if (!q) return;
    q->Issue(D3DISSUE_BEGIN);
    quad(10, 10, 50, 40, .5f, 0xFF00FFFF);
    q->Issue(D3DISSUE_END);
    DWORD n = 0;
    HRESULT h;
    int k = 0;
    while ((h = q->GetData(&n, 4, D3DGETDATA_FLUSH)) == S_FALSE && ++k < 1000) Sleep(1);
    printf("  %lu pixels\n", n);
    q->Release();
}
static void s_clipplane() {
    camera(.6f);
    rs(D3DRS_ZENABLE, 1);
    float p[4] = {0, 1, .3f, 0};
    d->SetClipPlane(0, p);
    rs(D3DRS_CLIPPLANEENABLE, 1);
    box(0xFFA0C0E0);
}
static void s_wire() {
    camera(.6f);
    rs(D3DRS_FILLMODE, D3DFILL_WIREFRAME);
    box(0xFFFFFFFF);
}
static void s_texgen() {
    camera(.4f);
    rs(D3DRS_ZENABLE, 1);
    auto* t = tex(D3DFMT_A8R8G8B8, 64);
    d->SetTexture(0, t);
    modulate();
    ts(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL);
    ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    D3DMATRIX m{};
    m._11 = .5f;
    m._22 = -.5f;
    m._41 = m._42 = .53f;
    m._33 = m._44 = 1;
    d->SetTransform(D3DTS_TEXTURE0, &m);
    box();
    ts(0, D3DTSS_TEXCOORDINDEX, 0);
    ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    d->SetTexture(0, 0);
    t->Release();
}
// The scenes, and the colour of each sixteenth of their picture as Windows' own renderer (WARP) draws it: rrggbb, row by row.
static const struct {
    const char* n;
    void (*f)();
    const char* mean;
} kAll[] = {
    {"color", s_color, "303030462b2d482d2b30303030303074213f763e21303030332b405b2d755b732f34412b27257221457d217b46267325"},
    {"flat", s_flat, "3030304b2a2a4d2929303030303030ae1313b112123030304b2a2afb0101fc01014d2929851c1ccb0c0ccb0c0c871c1c"},
    {"formats", s_formats, "3e3e3e3e3e3e46793e0c733e0c733e8044803e3e3e0000004848480808ff9318599318599318593453803effff3453ff"},
    {"mips", s_mips, "68817b6e77712121255c225d617a71667069225c5d5b5b2040bf49a7ad9e3030303030303e449e984238303030303030"},
    {"address", s_address, "18181d241b2123231d1b24211b2421262621241b211e1e2129291a3b291732805a3eae76293b1739390b3eae763c9e6d"},
    {"light", s_light, "303030303030303030303030303030988d805753833030303030309d908258537b303030303030303030303030303030"},
    {"textured", s_textured, "303030303030303030303030303030526976395b603030303030307a8d43925c6b303030303030303030303030303030"},
    {"fog", s_fog, "3030303030303030303030303030308544268944253030303030308945268d4524303030303030303030303030303030"},
    {"pixelfog", s_pixelfog, "303030303030303030303030303030785f5c7b615d3030303030307b615e7e635f303030303030303030303030303030"},
    {"alpha", s_alpha, "30303079366c3e3e3e7538823030305e6c363ebebe9082383432326735650a0a0a000a003042426365350a000000000a"},
    {"stencil", s_stencil, "3130303d352d3b342e303030363e46e57606c26b132a3a4a027cf4273f57204b760080ff0080ff0080ff0080ff0080ff"},
    {"scissor", s_scissor, "352f353d2d3d3d2d3d3230327e1e7ea88fa89f609f4a2a4a6f216f796979984998452b45303030303030303030303030"},
    {"stages", s_stages, "822a51a1286367294c8f2a606d7a6875393f402e2f88485c61356f6f13385b314a9d697ba465cb92496d876673b1978c"},
    {"sm1", s_sm1, "303030303030303030303030303030394c3d4c2c373030303030308b4d475c644d303030303030303030303030303030"},
    {"sm2", s_sm2, "3030303030303030303030303030305f617b514b7a3030303030305b5b7b454272303030303030303030303030303030"},
    {"sm3", s_sm3, "303030303030303030303030303030816c44675068303030303030706f5a65849d303030303030303030303030303030"},
    {"target", s_target, "81922a6c80314b2a2a6e2222395442324d453a2e2e472b2b3030303030309a9e1a7b82243030303030309ca31c7c8526"},
    {"buffers", s_buffers, "0b0b0b17213422385c2e4e853964ae457b1250913b5ca76367be8c7310b47f27198a3d4296536aa16993ad80bbb89720"},
    {"fan", s_fan, "34332f67563a7066513535315d4248d1aa99efd0ba7e5444565152b6d7ad9cbabb3e4b4e3133314d6b36475f40303132"},
    {"points", s_points, "4d2929432c2c2757272e3a2e432c2c3d2d2d2a4a2a2f362f2727312a2a333030333430322e2e322f2f2f30343231312f"},
    {"cube", s_cube, "303030303030303030303030303030adaf57774c2c303030303030825364724833303030303030303030303030303030"},
    {"instances", s_instances, "202d3a3144583a536c4565854d72975379455a5843642757685f9469695d6e554b79384089337d85458a89516495612a"},
    {"query", s_query, "1992921d8080303030303030285454294d4d303030303030303030303030303030303030303030303030303030303030"},
    {"clipplane", s_clipplane, "303030303030303030303030303030788ca1768a9e3030303030303a3c3f3b3e41303030303030303030303030303030"},
    {"wire", s_wire, "3030303030303030303030303030304b4b4b4e4e4e3030303030304747474d4d4d303030303030303030303030303030"},
    {"texgen", s_texgen, "30303030303030303030303030303048689c5d607e303030303030496ba05f6281303030303030303030303030303030"},
};
// draw9 [DIRECTORY [SCENE]]: with a directory it writes the pictures there (raw, 128x128, bgrx) and says how fast it draws.
int main(int n, char** a) {
    setbuf(stdout, 0);
    w = CreateWindowA("static", "dx9", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 300, 300, 0, 0, 0, 0);
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return puts("no Direct3D 9"), 1;
    D3DADAPTER_IDENTIFIER9 id{};
    d3d->GetAdapterIdentifier(0, 0, &id);
    D3DCAPS9 c{};
    HRESULT h = d3d->GetDeviceCaps(0, D3DDEVTYPE_HAL, &c);
    if (FAILED(h) || c.VertexShaderVersion < D3DVS_VERSION(3, 0) || c.PixelShaderVersion < D3DPS_VERSION(3, 0))
        printf("caps %08lx: vs %lx ps %lx\n", h, c.VertexShaderVersion, c.PixelShaderVersion);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = pp.BackBufferHeight = S;
    pp.EnableAutoDepthStencil = 1;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow = w;
    h = d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d);
    if (FAILED(h)) {
        printf("hardware vertices: %08lx\n", h);
        h = d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &d);
    }
    if (FAILED(h)) return printf("no device: %08lx\n", h), 1;
    IDirect3DStateBlock9* sb;
    T(d->CreateStateBlock(D3DSBT_ALL, &sb));
    std::string dir = n > 1 ? a[1] : "";
    int good = 0, all = 0;
    for (auto& s : kAll) {
        if (n > 2 && strcmp(a[2], s.n)) continue;
        sb->Apply();
        rs(D3DRS_LIGHTING, 0);
        rs(D3DRS_CULLMODE, D3DCULL_NONE);
        rs(D3DRS_ZENABLE, 0);
        T(d->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF303030, 1, 0));
        T(d->BeginScene());
        s.f();
        T(d->EndScene());
        IDirect3DSurface9 *b, *m;
        T(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &b));
        T(d->CreateOffscreenPlainSurface(S, S, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &m, 0));
        T(d->GetRenderTargetData(b, m));
        D3DLOCKED_RECT r;
        T(m->LockRect(&r, 0, D3DLOCK_READONLY));
        if (n > 1) {
            FILE* f = fopen((dir + "\\dx9-" + s.n + ".raw").c_str(), "wb");
            for (int y = 0; f && y < S; ++y) fwrite((BYTE*)r.pBits + y * r.Pitch, 4, S, f);
            if (f) fclose(f);
        }
        int worst = 0, where = 0;
        for (int i = 0; i < 48; ++i) {
            int sum = 0, want = 0;
            sscanf(s.mean + i * 2, "%2x", &want);
            for (int k = 0; k < 1024; ++k)
                sum += ((BYTE*)r.pBits)[(i / 12 * 32 + k / 32) * r.Pitch + (i / 3 % 4 * 32 + k % 32) * 4 + 2 - i % 3];
            int off = abs((sum + 512) / 1024 - want);
            if (off > worst) worst = off, where = i;
        }
        ++all;
        if (worst <= 6)
            ++good;
        else
            printf("%s: differs by %d at %d,%d\n", s.n, worst, where / 3 % 4, where / 12);
        m->UnlockRect();
        m->Release();
        b->Release();
        T(d->Present(0, 0, 0, 0));
    }
    printf("%d of %d scenes\n", good, all);
    if (n < 2) return 0;
    LARGE_INTEGER q, x, y;
    QueryPerformanceFrequency(&q);
    QueryPerformanceCounter(&x);
    int fr = 0;
    do {
        d->Clear(0, 0, D3DCLEAR_TARGET, fr * 3, 1, 0);
        for (int i = 0; i < 500; ++i) {
            float X = i % 25 * 5, Y = i / 25 * 6;
            quad(X, Y, X + 4, Y + 4, .5f, i * 0x12345);
        }
        d->Present(0, 0, 0, 0);
        ++fr;
        QueryPerformanceCounter(&y);
    } while (y.QuadPart - x.QuadPart < q.QuadPart * 2);
    printf("500 draws: %.0f frames/s\n", fr * double(q.QuadPart) / (y.QuadPart - x.QuadPart));
}
