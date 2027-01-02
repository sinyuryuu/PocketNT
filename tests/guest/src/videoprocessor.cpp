// What video players have the graphics card do with a decoded picture: turned into the colours of the screen, cut, scaled, turned,
// laid over others, and back into a picture of a video. The numbers are those of a real driver; 4 more or less of a colour are rounding.
#include <d3d11_1.h>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "d3d11")

static ID3D11Device* d;
static ID3D11DeviceContext* c;
static ID3D11VideoDevice* v;
static ID3D11VideoContext* vc;
static ID3D11VideoContext1* vc1;
static ID3D11VideoProcessorEnumerator* e;
static ID3D11VideoProcessor* p;
static ID3D11Texture2D* screen;
static ID3D11VideoProcessorOutputView* to;

static bool near_to(unsigned a, unsigned b) {
    for (int i = 0; i < 32; i += 8)
        if (abs(int(a >> i & 255) - int(b >> i & 255)) > 4) return false;
    return true;
}
static void say(const char* what, unsigned got, unsigned want) {
    if (near_to(got, want)) printf("  %s: %08x\n", what, want);
    else printf("  %s: %08x, not %08x\n", what, got, want);
}
static ID3D11Texture2D* texture(UINT w, UINT h, DXGI_FORMAT f, UINT bind, const void* data = 0, UINT pitch = 0, UINT layers = 1) {
    D3D11_TEXTURE2D_DESC t = {w, h, 1, layers, f, {1, 0}, D3D11_USAGE_DEFAULT, bind};
    D3D11_SUBRESOURCE_DATA s[4] = {{data, pitch}, {data, pitch}, {data, pitch}, {data, pitch}};
    ID3D11Texture2D* x = 0;
    if (HRESULT r = d->CreateTexture2D(&t, data ? s : 0, &x)) printf("  no texture: %08lx\n", r);
    return x;
}
static ID3D11VideoProcessorInputView* input(ID3D11Texture2D* t, UINT layer = 0) {
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC q = {0, D3D11_VPIV_DIMENSION_TEXTURE2D, {0, layer}};
    ID3D11VideoProcessorInputView* x = 0;
    if (HRESULT r = v->CreateVideoProcessorInputView(t, e, &q, &x)) printf("  no input view: %08lx\n", r);
    return x;
}
static ID3D11VideoProcessorOutputView* output(ID3D11Texture2D* t) {
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC q = {D3D11_VPOV_DIMENSION_TEXTURE2D};
    ID3D11VideoProcessorOutputView* x = 0;
    if (HRESULT r = v->CreateVideoProcessorOutputView(t, e, &q, &x)) printf("  no output view: %08lx\n", r);
    return x;
}
static const unsigned char* bytes(ID3D11Texture2D* t, UINT& pitch) {  // all of a texture, in memory
    static unsigned char all[1 << 16];
    D3D11_TEXTURE2D_DESC q;
    t->GetDesc(&q);
    q.Usage = D3D11_USAGE_STAGING, q.BindFlags = 0, q.CPUAccessFlags = D3D11_CPU_ACCESS_READ, q.MiscFlags = 0;
    ID3D11Texture2D* read = 0;
    d->CreateTexture2D(&q, 0, &read);
    c->CopyResource(read, t);
    D3D11_MAPPED_SUBRESOURCE m = {};
    c->Map(read, 0, D3D11_MAP_READ, 0, &m);
    pitch = m.RowPitch;
    const UINT size = m.RowPitch * (q.Format == DXGI_FORMAT_NV12 ? q.Height * 3 / 2 : q.Height);
    memcpy(all, m.pData, size < sizeof all ? size : sizeof all);
    c->Unmap(read, 0);
    read->Release();
    return all;
}
static unsigned at(int x, int y) {
    UINT pitch;
    const unsigned char* b = bytes(screen, pitch);
    return *(const unsigned*)(b + y * pitch + x * 4);
}
static void blt(ID3D11VideoProcessorInputView* a, ID3D11VideoProcessorInputView* b = 0, ID3D11VideoProcessorOutputView* out = 0) {
    D3D11_VIDEO_PROCESSOR_STREAM s[2] = {};
    s[0].Enable = a != 0, s[0].pInputSurface = a;
    s[1].Enable = b != 0, s[1].pInputSurface = b;
    if (HRESULT r = vc->VideoProcessorBlt(p, out ? out : to, 0, b ? 2 : a ? 1 : 0, s)) printf("  not done: %08lx\n", r);
}
static void fresh() {  // a processor nobody has told anything, and a red screen
    if (p) p->Release();
    p = 0;
    v->CreateVideoProcessor(e, 0, &p);
    const float red[4] = {1, 0, 0, 1};
    ID3D11RenderTargetView* r;
    d->CreateRenderTargetView(screen, 0, &r);
    c->ClearRenderTargetView(r, red);
    r->Release();
}
static void colors(const unsigned char (*yuv)[3], const unsigned* want, int n, ID3D11Texture2D* t, ID3D11VideoProcessorInputView* in) {
    for (int i = 0; i < n; ++i) {
        unsigned char b[64 * 96];
        memset(b, yuv[i][0], 64 * 64);
        for (int k = 64 * 64; k < 64 * 96; ++k) b[k] = yuv[i][1 + (k & 1)];
        c->UpdateSubresource(t, 0, 0, b, 64, 0);
        blt(in);
        char name[32];
        sprintf(name, "%u %u %u", yuv[i][0], yuv[i][1], yuv[i][2]);
        say(name, at(32, 32), want[i]);
    }
}

int main() {
    if (D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &d, 0, &c)) return printf("no device for video\n"), 1;
    d->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&v);
    c->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&vc);
    c->QueryInterface(__uuidof(ID3D11VideoContext1), (void**)&vc1);
    if (!v || !vc || !vc1) return printf("no video interfaces\n"), 1;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC k = {D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {30, 1}, 64, 64, {30, 1}, 64, 64, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
    HRESULT r = v->CreateVideoProcessorEnumerator(&k, &e);
    if (!r) r = v->CreateVideoProcessor(e, 0, &p);
    printf("a video processor: %08lx\n", r);
    if (r) return 1;
    D3D11_VIDEO_PROCESSOR_CAPS caps = {};
    e->GetVideoProcessorCaps(&caps);
    printf("more than one picture at once: %s, turned: %s, with an alpha: %s\n", caps.MaxInputStreams > 1 ? "yes" : "no",
           caps.FeatureCaps & D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ROTATION ? "yes" : "no", caps.FeatureCaps & D3D11_VIDEO_PROCESSOR_FEATURE_CAPS_ALPHA_STREAM ? "yes" : "no");
    static const DXGI_FORMAT kFormats[] = {DXGI_FORMAT_NV12, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_D24_UNORM_S8_UINT};
    for (DXGI_FORMAT f : kFormats) {
        UINT is = 0;
        r = e->CheckVideoProcessorFormat(f, &is);
        printf("format %d: %08lx, in %s, out %s\n", f, r, is & 1 ? "yes" : "no", is & 2 ? "yes" : "no");
    }

    screen = texture(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    to = output(screen);
    // As a decoder makes them: nothing says that shaders will read it.
    ID3D11Texture2D* picture = texture(64, 64, DXGI_FORMAT_NV12, D3D11_BIND_DECODER);
    ID3D11VideoProcessorInputView* in = input(picture);
    if (!to || !in) return 1;
    static const unsigned char kColors[][3] = {{16, 128, 128}, {235, 128, 128}, {126, 128, 128}, {81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {180, 60, 180}, {60, 128, 200}};
    static const unsigned k709[] = {0xFF000000, 0xFFFFFFFF, 0xFF808080, 0xFFFF1800, 0xFF00D800, 0xFF000FFF, 0xFFFFB22F, 0xFFB40D33};
    static const unsigned k601[] = {0xFF000000, 0xFFFFFFFF, 0xFF808080, 0xFFFE0000, 0xFF00FF01, 0xFF0000FF, 0xFFFFAF36, 0xFFA60033};
    static const unsigned kFull[] = {0xFF101010, 0xFFEBEBEB, 0xFF7E7E7E, 0xFFFF240A, 0xFF00CB08, 0xFF0D1CF9, 0xFFFFA836, 0xFFAD1A3C};
    fresh();
    printf("a picture of a video, nothing said about its colours (BT.709):\n");
    colors(kColors, k709, 8, picture, in);
    printf("BT.601:\n");
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE space = {};
    vc->VideoProcessorSetStreamColorSpace(p, 0, &space);
    colors(kColors, k601, 8, picture, in);
    printf("BT.709 from 0 to 255:\n");
    space.YCbCr_Matrix = 1, space.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
    vc->VideoProcessorSetStreamColorSpace(p, 0, &space);
    colors(kColors, kFull, 8, picture, in);
    printf("the same, said the newer way:\n");
    fresh();
    vc1->VideoProcessorSetStreamColorSpace1(p, 0, DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709);
    colors(kColors + 3, kFull + 3, 2, picture, in);

    // Four quarters: black, red; green, yellow.
    static unsigned four[64 * 64], half[64 * 64];
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) four[y * 64 + x] = 0xFF000000 | (x < 32 ? 0 : 0xFF0000) | (y < 32 ? 0 : 0xFF00), half[y * 64 + x] = x < 32 ? 0x800000FF : 0xFF0000FF;
    ID3D11Texture2D *quarters = texture(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_RENDER_TARGET, four, 256),
                    *blue = texture(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, half, 256);
    ID3D11VideoProcessorInputView *q = input(quarters), *b = input(blue);
    auto corners = [&](const char* what, unsigned a, unsigned b, unsigned c, unsigned d) {
        printf("%s:\n", what);
        say("top left", at(8, 8), a), say("top right", at(55, 8), b), say("bottom left", at(8, 55), c), say("bottom right", at(55, 55), d);
    };
    const unsigned K = 0xFF000000, R = 0xFFFF0000, G = 0xFF00FF00, Y = 0xFFFFFF00, B = 0xFF0000FF;
    fresh(), blt(q);
    corners("a picture as it is", K, R, G, Y);
    fresh(), vc->VideoProcessorSetStreamRotation(p, 0, TRUE, D3D11_VIDEO_PROCESSOR_ROTATION_90), blt(q);
    corners("turned by 90 degrees", G, K, Y, R);
    fresh(), vc->VideoProcessorSetStreamRotation(p, 0, TRUE, D3D11_VIDEO_PROCESSOR_ROTATION_270), blt(q);
    corners("turned by 270 degrees", R, Y, K, G);
    fresh(), vc1->VideoProcessorSetStreamMirror(p, 0, TRUE, TRUE, FALSE), blt(q);
    corners("mirrored", R, K, Y, G);
    RECT part = {32, 0, 64, 32}, place = {16, 16, 48, 48};
    fresh(), vc->VideoProcessorSetStreamSourceRect(p, 0, TRUE, &part), blt(q);
    corners("only its red quarter", R, R, R, R);
    D3D11_VIDEO_COLOR back = {};
    back.RGBA = {0, 0, 1, 1};
    fresh(), vc->VideoProcessorSetStreamDestRect(p, 0, TRUE, &place), vc->VideoProcessorSetOutputBackgroundColor(p, FALSE, &back), blt(q);
    corners("in the middle of a blue screen", B, B, B, B);
    say("in the middle, at its left", at(20, 20), K), say("at its right", at(44, 20), R);
    RECT limit = {0, 0, 64, 32};
    fresh(), vc->VideoProcessorSetOutputTargetRect(p, TRUE, &limit), vc->VideoProcessorSetStreamDestRect(p, 0, TRUE, &place), blt(q);
    corners("the upper half of a red screen only", K, K, R, R);
    fresh(), vc->VideoProcessorSetStreamDestRect(p, 1, TRUE, &place), blt(q, b);
    corners("another over it", K, R, G, Y);
    say("the other's alpha does not count", at(20, 20), B);
    fresh(), vc->VideoProcessorSetStreamAlpha(p, 1, TRUE, 0.5f), vc->VideoProcessorSetStreamColorSpace(p, 0, &space), blt(q, b);
    corners("another over all of it, at half", 0xFF000040, 0xFF7F0080, 0xFF00BF40, 0xFF7F7F80);
    fresh(), blt(0);
    corners("no picture", K, K, K, K);

    printf("into a picture of a video:\n");
    ID3D11Texture2D* made = texture(64, 64, DXGI_FORMAT_NV12, D3D11_BIND_RENDER_TARGET);
    ID3D11VideoProcessorOutputView* film = output(made);
    fresh();
    if (film) blt(q, 0, film);
    UINT pitch;
    const unsigned char* y = bytes(made, pitch);
    const struct { const char* name; int x, y; unsigned want; } kMade[] = {{"black", 8, 8, 0x108080}, {"red", 55, 8, 0x3F66F0}, {"green", 8, 55, 0xAD2A1A}, {"yellow", 55, 55, 0xDB108A}};
    for (auto& m : kMade) {
        const unsigned char* uv = y + pitch * (64 + m.y / 2) + (m.x & ~1);
        say(m.name, y[m.y * pitch + m.x] << 16 | uv[0] << 8 | uv[1], m.want);
    }

    printf("the third of four pictures in one texture:\n");
    ID3D11Texture2D* many = texture(64, 64, DXGI_FORMAT_NV12, D3D11_BIND_DECODER, 0, 0, 4);
    ID3D11VideoProcessorInputView* third = many ? input(many, 2) : 0;
    c->CopySubresourceRegion(many, 2, 0, 0, 0, made, 0, 0);
    fresh();
    if (third) blt(third);
    say("top right", at(55, 8), 0xFFFF0000), say("bottom left", at(8, 55), 0xFF00FF00);

    // What the program itself has set stays: it draws to another texture, before and after.
    ID3D11Texture2D* own = texture(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *view, *is = 0;
    d->CreateRenderTargetView(own, 0, &view);
    D3D11_VIEWPORT vp = {1, 2, 3, 4, 0, 1}, now = {};
    UINT n = 1;
    c->OMSetRenderTargets(1, &view, 0), c->RSSetViewports(1, &vp);
    blt(q);
    c->OMGetRenderTargets(1, &is, 0), c->RSGetViewports(&n, &now);
    printf("the program's own target and viewport stay: %s\n", is == view && n == 1 && !memcmp(&vp, &now, sizeof vp) ? "yes" : "no");
    printf("the device is well: %s\n", d->GetDeviceRemovedReason() ? "no" : "yes");
    return 0;
}
