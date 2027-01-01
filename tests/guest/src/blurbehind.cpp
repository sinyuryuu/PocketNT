// A window that asks DWM to go by the alpha in its picture (DwmEnableBlurBehindWindow): "the alpha values in the window are honored"
// (Microsoft's page of it). Programs with see-through windows, such as Qt's, do that. What is on the screen over a blue window.
#include <initializer_list>
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <stdio.h>

static const int kStrips = 7, kWide = 40, kHigh = 60;
static bool g_paints;

static void put(HDC dc, int strip, DWORD pixel) {
    BITMAPINFO b{};
    b.bmiHeader.biSize = sizeof b.bmiHeader;
    b.bmiHeader.biWidth = kWide;
    b.bmiHeader.biHeight = -kHigh;
    b.bmiHeader.biPlanes = 1;
    b.bmiHeader.biBitCount = 32;
    DWORD *px = nullptr;
    HDC from = CreateCompatibleDC(dc);
    HBITMAP bits = CreateDIBSection(dc, &b, DIB_RGB_COLORS, reinterpret_cast<void **>(&px), nullptr, 0);
    for (int i = 0; i < kWide * kHigh; ++i) px[i] = pixel;
    HGDIOBJ old = SelectObject(from, bits);
    BitBlt(dc, strip * kWide, 0, kWide, kHigh, from, 0, 0, SRCCOPY);
    SelectObject(from, old);
    DeleteObject(bits);
    DeleteDC(from);
}
static void flat(HDC dc, int strip, COLORREF c) {
    RECT r{strip * kWide, 0, (strip + 1) * kWide, kHigh};
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT && g_paints) {
        PAINTSTRUCT p;
        HDC dc = BeginPaint(w, &p);
        // The first strip stays as it is.
        flat(dc, 1, RGB(0, 0, 0));
        flat(dc, 2, RGB(100, 0, 0));
        put(dc, 3, 0x00000000);
        put(dc, 4, 0x80640000);
        put(dc, 5, 0xFF00C800);
        put(dc, 6, 0x00640000);
        EndPaint(w, &p);
        return 0;
    }
    if (m == WM_PAINT) ValidateRect(w, nullptr);
    if (m == WM_PAINT) return 0;
    return DefWindowProcW(w, m, a, b);
}

static void settle() {
    MSG m;
    for (int i = 0; i < 12; ++i, Sleep(20))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    DwmFlush();
}
static int level(int v) { return (v + 4) / 8 * 8; }  // mixing differs by one between graphics chips
static void look(const char *what, int strips, int first = 0) {
    settle();
    HDC screen = GetDC(nullptr);
    printf("  %-22s", what);
    for (int i = first; i < strips; ++i) {
        COLORREF c = GetPixel(screen, 100 + i * kWide + kWide / 2, 100 + kHigh / 2);
        printf(" %3d,%d,%d", level(GetRValue(c)), level(GetGValue(c)), level(GetBValue(c)));
    }
    puts("");
    ReleaseDC(nullptr, screen);
}

static HWND make(DWORD ex) {
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | ex, L"Glass", nullptr, WS_POPUP, 100, 100, kStrips * kWide, kHigh, nullptr, nullptr, nullptr, nullptr);
    if (ex & WS_EX_LAYERED) SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA);
    return w;
}
static HRESULT ask(HWND w, DWORD flags, BOOL on) {
    DWM_BLURBEHIND b{};
    b.dwFlags = flags;
    b.fEnable = on;
    b.hRgnBlur = flags & DWM_BB_BLURREGION ? CreateRectRgn(0, 0, -1, -1) : nullptr;
    HRESULT r = DwmEnableBlurBehindWindow(w, &b);
    if (b.hRgnBlur) DeleteObject(b.hRgnBlur);
    return r;
}

static void painted(const char *name, DWORD ex) {
    puts(name);
    g_paints = true;
    HWND w = make(ex);
    ShowWindow(w, SW_SHOWNA);
    look("as it is", kStrips, 1);
    printf("  asked: %08lx\n", ask(w, DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE));
    look("for no region", kStrips);
    InvalidateRect(w, nullptr, TRUE);
    look("painted again", kStrips);
    if (ex & WS_EX_LAYERED) {
        SetLayeredWindowAttributes(w, 0, 128, LWA_ALPHA);
        look("half of it", kStrips);
        SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA);
    }
    printf("  asked: %08lx\n", ask(w, DWM_BB_ENABLE, FALSE));
    look("no more", kStrips, 1);
    DestroyWindow(w);
    w = make(ex);
    printf("  asked: %08lx\n", ask(w, DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE));
    ShowWindow(w, SW_SHOWNA);
    look("asked before it shows", kStrips);
    DestroyWindow(w);
    g_paints = false;
}

static ID3D11Device *g_device;
static ID3D11DeviceContext *g_context;
static IDXGIFactory2 *g_factory;
static void frames(const char *name, DWORD ex, int kind, bool asks) {
    HWND w = make(ex);
    if (asks) ask(w, DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE);
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = kStrips * kWide;
    d.Height = kHigh;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = kind == 0 ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1 *s = nullptr;
    IDCompositionDevice *dcomp = nullptr;
    IDCompositionTarget *target = nullptr;
    IDCompositionVisual *visual = nullptr;
    HRESULT r;
    if (kind == 2) {
        d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        d.Scaling = DXGI_SCALING_STRETCH;
        r = g_factory->CreateSwapChainForComposition(g_device, &d, nullptr, &s);
        IDXGIDevice *dx = nullptr;
        g_device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dx));
        if (SUCCEEDED(r)) r = DCompositionCreateDevice(dx, __uuidof(IDCompositionDevice), reinterpret_cast<void **>(&dcomp));
        if (SUCCEEDED(r)) dcomp->CreateTargetForHwnd(w, TRUE, &target), dcomp->CreateVisual(&visual), visual->SetContent(s), target->SetRoot(visual), dcomp->Commit();
        dx->Release();
    } else {
        r = g_factory->CreateSwapChainForHwnd(g_device, w, &d, nullptr, nullptr, &s);
    }
    if (name) printf("%s: %08lx\n", name, r);
    ShowWindow(w, SW_SHOWNA);
    if (SUCCEEDED(r)) {
        const float colours[3][4] = {{0, 0, 0, 0}, {100 / 255.f, 0, 0, 128 / 255.f}, {0, 200 / 255.f, 0, 1}};
        for (int i = 0; i < 3; ++i) {
            for (int again = 0; again < 2; ++again) {
                ID3D11Texture2D *t = nullptr;
                ID3D11RenderTargetView *v = nullptr;
                s->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&t));
                g_device->CreateRenderTargetView(t, nullptr, &v);
                g_context->ClearRenderTargetView(v, colours[i]);
                v->Release();
                t->Release();
                s->Present(1, 0);
                settle();
            }
            if (name) look(i == 0 ? "clear" : i == 1 ? "half red" : "solid green", 1);
        }
        s->Release();
    }
    if (visual) visual->Release();
    if (target) target->Release();
    if (dcomp) dcomp->Release();
    DestroyWindow(w);
}

int main() {
    SetProcessDPIAware();  // the places on the screen are read as they are
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"Glass";
    RegisterClassW(&c);
    WNDCLASSW blue{};
    blue.lpfnWndProc = DefWindowProcW;
    blue.lpszClassName = L"Below";
    blue.hbrBackground = CreateSolidBrush(RGB(0, 0, 160));
    RegisterClassW(&blue);
    HWND below = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Below", nullptr, WS_POPUP, 60, 60, 400, 140, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(below, SW_SHOWNA);
    settle();
    painted("a window", 0);
    painted("a layered one", WS_EX_LAYERED);
    D3D_FEATURE_LEVEL level;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_device, &level, &g_context);
    if (!g_device) D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_device, &level, &g_context);
    CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&g_factory));
    if (g_device && g_factory) {
        frames(nullptr, 0, 0, false);  // the first one of a program stays without a picture for now, which is not what this is about
        frames("frames that are copied", 0, 0, false);
        frames("the same, asked", 0, 0, true);
        frames("the same, layered", WS_EX_LAYERED, 0, true);
        frames("frames that flip", 0, 1, false);
        frames("the same, asked", 0, 1, true);
        frames("the same, layered", WS_EX_LAYERED, 1, true);
        frames("the same, asked", 0, 2, true);
        frames("the same, layered", WS_EX_LAYERED, 2, true);
    }
    DestroyWindow(below);
    return 0;
}
