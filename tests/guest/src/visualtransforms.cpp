// Where DirectComposition shows an orange square of 40x40: with each kind of transform, of two and of three dimensions, by itself, with
// others in a group, and together with the clip and the offset of its visual. And which pixels are left by round and slanted clips.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cstdio>
#include <initializer_list>

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

static HWND g_window;
static IDCompositionDevice* g_device;
static IDCompositionVisual* g_visual;

// The window's picture: it is asked for that, as the screen of a remote desktop is not drawn while nobody looks at it.
struct Seen {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap;
    Seen() {
        g_device->Commit();
        for (const DWORD end = GetTickCount() + 130; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
            for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        HDC screen = GetDC(nullptr);
        bitmap = CreateCompatibleBitmap(screen, 200, 200);
        ReleaseDC(nullptr, screen);
        SelectObject(dc, bitmap);
        PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    }
    ~Seen() { DeleteDC(dc), DeleteObject(bitmap); }
    COLORREF at(int x, int y) const { return GetPixel(dc, x, y); }
};

// The rectangle that is not white, and the colour in its middle.
static void see(const char* what, HRESULT hr = S_OK) {
    if (FAILED(hr)) return static_cast<void>(printf("%s: %08lx\n", what, hr));
    Seen s;
    RECT r{200, 200, -1, -1};
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            if (s.at(x, y) != RGB(255, 255, 255)) r = {std::min<LONG>(r.left, x), std::min<LONG>(r.top, y), std::max<LONG>(r.right, x), std::max<LONG>(r.bottom, y)};
    if (r.right < 0) return static_cast<void>(printf("%s: nothing\n", what));
    printf("%s: %ld,%ld to %ld,%ld, %06lx\n", what, r.left, r.top, r.right, r.bottom, s.at((r.left + r.right) / 2, (r.top + r.bottom) / 2));
}
// The first pixel and the last one of each row.
static void rows(const char* what, int from, int to) {
    Seen s;
    printf("%s:", what);
    for (int y = from; y < to; ++y) {
        int first = -1, last = -1;
        for (int x = 0; x < 200; ++x)
            if (s.at(x, y) != RGB(255, 255, 255)) last = x, first = first < 0 ? x : first;
        first < 0 ? printf(" -") : printf(" %d-%d", first, last);
    }
    printf("\n");
}

static void none(IDCompositionVisual* v) {
    v->SetTransform(static_cast<IDCompositionTransform*>(nullptr)), v->SetClip(static_cast<IDCompositionClip*>(nullptr)), v->SetEffect(nullptr);
    v->SetOffsetX(0.f), v->SetOffsetY(0.f);
}
static IDCompositionTranslateTransform* move(float x, float y) {
    IDCompositionTranslateTransform* t;
    g_device->CreateTranslateTransform(&t);
    return t->SetOffsetX(x), t->SetOffsetY(y), t;
}
static IDCompositionScaleTransform* scale(float x, float y) {
    IDCompositionScaleTransform* t;
    g_device->CreateScaleTransform(&t);
    return t->SetScaleX(x), t->SetScaleY(y), t;
}
static IDCompositionRotateTransform* turn(float angle, float x, float y) {
    IDCompositionRotateTransform* t;
    g_device->CreateRotateTransform(&t);
    return t->SetAngle(angle), t->SetCenterX(x), t->SetCenterY(y), t;
}
static IDCompositionMatrixTransform* matrix(const D2D1_MATRIX_3X2_F& m) {
    IDCompositionMatrixTransform* t;
    g_device->CreateMatrixTransform(&t);
    return t->SetMatrix(m), t;
}
static HRESULT group(std::initializer_list<IDCompositionTransform*> of, IDCompositionTransform** g) {
    return g_device->CreateTransformGroup(const_cast<IDCompositionTransform**>(of.begin()), static_cast<UINT>(of.size()), g);
}
static IDCompositionTransform* group(std::initializer_list<IDCompositionTransform*> of) {
    IDCompositionTransform* g = nullptr;
    return group(of, &g), g;
}
static IDCompositionTranslateTransform3D* move3(float x, float y, float z) {
    IDCompositionTranslateTransform3D* t;
    g_device->CreateTranslateTransform3D(&t);
    return t->SetOffsetX(x), t->SetOffsetY(y), t->SetOffsetZ(z), t;
}
static IDCompositionScaleTransform3D* scale3(float x, float y, float cx, float cy) {
    IDCompositionScaleTransform3D* t;
    g_device->CreateScaleTransform3D(&t);
    return t->SetScaleX(x), t->SetScaleY(y), t->SetCenterX(cx), t->SetCenterY(cy), t;
}
static IDCompositionRotateTransform3D* turn3(float angle, float x, float y, float z, float cx, float cy, float cz = 0) {
    IDCompositionRotateTransform3D* t;
    g_device->CreateRotateTransform3D(&t);
    return t->SetAngle(angle), t->SetAxisX(x), t->SetAxisY(y), t->SetAxisZ(z), t->SetCenterX(cx), t->SetCenterY(cy), t->SetCenterZ(cz), t;
}
static IDCompositionMatrixTransform3D* depth(float k) {  // what is nearer is larger
    IDCompositionMatrixTransform3D* t;
    g_device->CreateMatrixTransform3D(&t);
    D3DMATRIX m{};
    m._11 = m._22 = m._33 = m._44 = 1, m._34 = k;
    return t->SetMatrix(m), t;
}
static IDCompositionTransform3D* group3(std::initializer_list<IDCompositionTransform3D*> of) {
    IDCompositionTransform3D* g = nullptr;
    return g_device->CreateTransform3DGroup(const_cast<IDCompositionTransform3D**>(of.begin()), static_cast<UINT>(of.size()), &g), g;
}
static IDCompositionAnimation* steady(float v) {
    IDCompositionAnimation* a;
    g_device->CreateAnimation(&a);
    return a->AddCubic(0, v, 0, 0, 0), a;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionSurface* square = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    POINT at;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &context);
    if (SUCCEEDED(hr)) hr = d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), out(&g_device));
    if (SUCCEEDED(hr)) hr = g_device->CreateTargetForHwnd(g_window, TRUE, &target);
    if (SUCCEEDED(hr)) hr = g_device->CreateVisual(&g_visual);
    if (SUCCEEDED(hr)) hr = g_device->CreateSurface(40, 40, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &square);
    if (SUCCEEDED(hr)) hr = square->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at);
    if (SUCCEEDED(hr)) hr = d3d->CreateRenderTargetView(texture, nullptr, &view);
    if (FAILED(hr)) return printf("no surface: %08lx\n", hr), 1;
    const float orange[4] = {1, .5f, 0, 1};
    context->ClearRenderTargetView(view, orange);
    view->Release(), texture->Release(), square->EndDraw();
    IDCompositionVisual* const v = g_visual;
    target->SetRoot(v), v->SetContent(square);
    see("plain");

    auto a = move(20, 30);
    auto b = scale(2, 3);
    auto r = turn(90, 60, 60);
    v->SetTransform(a), see("moved");
    v->SetTransform(b), see("scaled");
    v->SetTransform(r), see("turned");
    IDCompositionSkewTransform* lean;
    g_device->CreateSkewTransform(&lean);
    lean->SetAngleX(45.f), v->SetTransform(lean), see("leaning");
    lean->SetAngleX(0.f), lean->SetAngleY(45.f), lean->SetCenterX(20.f), lean->SetCenterY(10.f), see("the other way");
    auto m = matrix({2, 0, 0, 1, 15, 25});
    v->SetTransform(m), see("a matrix");
    m->SetMatrixElement(0, 0, 3.f), m->SetMatrixElement(2, 1, 12.f), see("two of its elements");
    m->SetMatrixElement(2, 0, steady(30)), see("an animation of one");
    m->SetMatrix({1, 0, 0, 1, 4, 4}), see("a new matrix");

    v->SetTransform(group({a, b})), see("moved and scaled");
    v->SetTransform(group({b, a})), see("scaled and moved");
    v->SetTransform(group({b, a, r})), see("and turned");
    auto inner = group({a, matrix({2, 0, 0, 1, 15, 25})});
    v->SetTransform(group({inner, a})), see("a group in a group");
    a->SetOffsetX(40.f), see("one of them changes");
    v->SetOffsetX(3.f), see("with an offset");
    a->SetOffsetX(steady(10)), see("with an animation");
    IDCompositionTransform* g;
    see("nothing in it", group({a, nullptr}, &g));
    none(v);

    v->SetEffect(move3(20, 30, 0)), see("3D: moved");
    v->SetEffect(move3(0, 0, 500)), see("3D: further away");
    v->SetEffect(scale3(2, 3, 20, 20)), see("3D: scaled around the middle");
    v->SetEffect(turn3(-30, 0, 0, 1, 60, 60)), see("3D: turned around z");
    v->SetEffect(turn3(60, 0, 1, 0, 20, 0)), see("3D: around y");
    v->SetEffect(turn3(60, 1, 0, 0, 0, 20)), see("3D: around x");
    v->SetEffect(turn3(60, 0, 1, 0, 100, 0, 50)), see("3D: around y in the distance");
    v->SetEffect(turn3(90, 0, 1, 1, 60, 60)), see("3D: around a slanted axis");
    v->SetEffect(turn3(180, 0, 1, 0, 20, 0)), see("3D: from behind");
    v->SetEffect(turn3(60, 0, 0, 0, 20, 0)), see("3D: around nothing");
    v->SetEffect(group3({move3(0, 0, 50), depth(-.01f)})), see("3D: near, with depth");
    v->SetEffect(group3({turn3(60, 0, 1, 0, 0, 0), depth(-.005f)})), see("3D: turned, with depth");
    v->SetEffect(group3({turn3(80, 0, 1, 0, 0, 0), depth(.05f)})), see("3D: and through the eye");
    v->SetEffect(group3({turn3(60, 0, 1, 0, 0, 0), turn3(-60, 0, 1, 0, 0, 0)})), see("3D: there and back");
    v->SetEffect(group3({move(5, 6), scale3(2, 2, 0, 0)})), see("3D: with one of 2D");
    IDCompositionEffectGroup* e;
    g_device->CreateEffectGroup(&e);
    e->SetOpacity(.5f), e->SetTransform3D(move3(20, 30, 0)), v->SetEffect(e), see("3D: and half transparent");

    // First the effect, then the clip, the transform and the offset.
    v->SetEffect(scale3(2, 2, 0, 0)), v->SetOffsetX(10.f), see("scaled, with an offset");
    none(v), v->SetEffect(move3(10, 5, 0)), v->SetTransform(scale(2, 2)), see("an effect and a transform");
    none(v), v->SetEffect(scale3(2, 2, 0, 0)), v->SetClip(D2D1::RectF(0, 0, 30, 20)), see("an effect and a clip");
    v->SetEffect(move3(30, 0, 0)), see("out of the clip");
    none(v), v->SetContent(nullptr);
    IDCompositionVisual* child;
    g_device->CreateVisual(&child);
    child->SetContent(square), v->AddVisual(child, TRUE, nullptr);
    v->SetEffect(turn3(60, 0, 1, 0, 0, 0)), child->SetEffect(turn3(-60, 0, 1, 0, 0, 0)), see("the child of a turned one turns back");
    v->SetEffect(depth(-.01f)), child->SetEffect(move3(0, 0, 50)), see("the parent has the depth");
    v->SetEffect(scale3(2, 2, 0, 0)), none(child), child->SetTransform(move(10, 10)), see("the parent is scaled");
    none(v), none(child), v->RemoveAllVisuals(), v->SetContent(square);

    IDCompositionRectangleClip* clip;
    g_device->CreateRectangleClip(&clip);
    clip->SetRight(40.f), clip->SetBottom(40.f), v->SetClip(clip);
    clip->SetTopLeftRadiusX(10.f), clip->SetTopLeftRadiusY(10.f), rows("a clip without a left and a top side", 0, 3);
    clip->SetLeft(0.f), clip->SetTop(0.f), rows("a round corner", 0, 11);
    clip->SetTopRightRadiusX(20.f), clip->SetTopRightRadiusY(10.f), rows("two", 0, 11);
    clip->SetBottomRightRadiusX(5.f), rows("one with one radius", 28, 40);
    clip->SetBottomRightRadiusY(12.f), clip->SetBottomLeftRadiusX(7.f), clip->SetBottomLeftRadiusY(7.f), rows("four", 28, 40);
    v->SetTransform(scale(2, 2)), rows("scaled", 0, 22);
    v->SetTransform(turn(45, 0, 20)), rows("turned", 0, 50);
    none(v), v->SetClip(D2D1::RectF(0, 0, 20, 20)), v->SetTransform(turn(30, 0, 0)), v->SetOffsetX(40.f), rows("a turned rectangle", 0, 30);
    none(v), v->SetContent(nullptr), v->AddVisual(child, TRUE, nullptr), v->SetClip(clip), child->SetOffsetX(-5.f), rows("of the parent", 0, 11);
    IDCompositionRectangleClip* own;
    g_device->CreateRectangleClip(&own);
    own->SetLeft(0.f), own->SetTop(0.f), own->SetRight(40.f), own->SetBottom(40.f), own->SetTopLeftRadiusX(20.f), own->SetTopLeftRadiusY(20.f), child->SetClip(own), rows("of both", 0, 21);
    return 0;
}
