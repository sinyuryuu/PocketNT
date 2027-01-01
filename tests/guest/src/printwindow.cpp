// PrintWindow, as screen sharing uses it for one window: it paints the window again and copies it, whatever covers it. With
// PW_RENDERFULLCONTENT the picture has what DirectComposition and swap chains show as well.
#include <initializer_list>
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <stdio.h>

enum { PLAIN, FLIP, VISUAL, BARE };
static const char* const names[] = {"painted", "a swap chain that flips", "DirectComposition", "DirectComposition, no bitmap"};
static const COLORREF blue = RGB(0x30, 0x60, 0xC0), gray = RGB(0x80, 0x80, 0x80);
static int prints, erases, paints;
static ID3D11Device* device;
static ID3D11DeviceContext* context;
static IDXGIFactory2* factory;
static HDC memory;
static DWORD* pixels;
enum { kSize = 400 };

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_PRINT || m == WM_PRINTCLIENT) ++prints;
    if (m == WM_PAINT) ++paints;
    if (m == WM_ERASEBKGND) {
        ++erases;
        RECT r;
        GetClientRect(w, &r);
        HBRUSH h = CreateSolidBrush(GetWindowLongPtrW(w, GWLP_USERDATA) == PLAIN ? blue : gray);
        FillRect(reinterpret_cast<HDC>(a), &r, h);
        DeleteObject(h);
        return 1;
    }
    return DefWindowProcW(w, m, a, b);
}

static void pump(DWORD ms) {
    MSG m;
    for (DWORD start = GetTickCount(); GetTickCount() - start < ms; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

static IDXGISwapChain1* frames(HWND w, bool visual) {
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = 300, d.Height = 250;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    IDXGISwapChain1* s = nullptr;
    HRESULT r = visual ? factory->CreateSwapChainForComposition(device, &d, nullptr, &s) : factory->CreateSwapChainForHwnd(device, w, &d, nullptr, nullptr, &s);
    if (!s) return printf("  no swap chain: %08lx\n", r), nullptr;
    for (int i = 0; i < 3; ++i) {
        ID3D11Texture2D* t = nullptr;
        ID3D11RenderTargetView* v = nullptr;
        s->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t));
        device->CreateRenderTargetView(t, nullptr, &v);
        const float color[] = {0x30 / 255.0f, 0x60 / 255.0f, 0xC0 / 255.0f, 1};
        context->ClearRenderTargetView(v, color);
        s->Present(0, 0);
        v->Release(), t->Release();
    }
    return s;
}

static void compose(HWND w) {
    static const GUID id = {0xC37EA93A, 0xE7AA, 0x450D, {0xB1, 0x6F, 0x97, 0x46, 0xCB, 0x04, 0x07, 0xF3}};  // IDCompositionDevice
    const auto make = reinterpret_cast<HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**)>(GetProcAddress(LoadLibraryW(L"dcomp.dll"), "DCompositionCreateDevice"));
    IDXGIDevice* x = nullptr;
    IDCompositionDevice* c = nullptr;
    IDCompositionTarget* t = nullptr;
    IDCompositionVisual* v = nullptr;
    device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x));
    HRESULT r = make ? make(x, id, reinterpret_cast<void**>(&c)) : E_NOTIMPL;
    if (c) r = c->CreateTargetForHwnd(w, TRUE, &t);
    if (t) r = c->CreateVisual(&v);
    if (v) v->SetContent(frames(w, true)), t->SetRoot(v), r = c->Commit();
    if (!v || FAILED(r)) printf("  no visual: %08lx\n", r);
}

static HWND make(int kind, int x = 60, int y = 60, int size = 300) {
    HWND w = CreateWindowExW(WS_EX_TOPMOST | (kind == BARE ? 0x00200000 /*WS_EX_NOREDIRECTIONBITMAP*/ : 0), L"printwindow", L"printwindow",
                             WS_OVERLAPPEDWINDOW, x, y, size, size, nullptr, nullptr, nullptr, nullptr);
    SetWindowLongPtrW(w, GWLP_USERDATA, kind);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    UpdateWindow(w);
    pump(100);
    if (kind == FLIP) frames(w, false);
    if (kind >= VISUAL) compose(w);
    pump(400);
    return w;
}

static const char* color(int x, int y) {
    GdiFlush();
    const DWORD c = pixels[y * kSize + x] & 0xFFFFFF;
    return c == 0x3060C0 ? "blue" : c == 0x808080 ? "gray" : c == 0xFF00FF ? "nothing" : c == 0xFFFFFF ? "white" : c == 0 ? "black" : "another colour";
}
static BOOL print(HWND w, UINT flags) {
    for (int i = 0; i < kSize * kSize; ++i) pixels[i] = 0xFF00FF;
    SetLastError(77);
    return PrintWindow(w, memory, flags);
}

int main() {
    SetProcessDPIAware();
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"printwindow";
    RegisterClassW(&c);
    HDC screen = GetDC(nullptr);
    memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), kSize, -kSize, 1, 32, BI_RGB};
    SelectObject(memory, CreateDIBSection(screen, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0));
    for (D3D_DRIVER_TYPE t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (!device) D3D11CreateDevice(nullptr, t, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    if (!device || !factory) return puts("no Direct3D"), 1;

    for (int kind : {PLAIN, FLIP, VISUAL, BARE}) {
        puts(names[kind]);
        HWND w = make(kind), over = make(PLAIN, 40, 40, 360);
        SetWindowLongPtrW(over, GWLP_USERDATA, FLIP);  // gray
        InvalidateRect(over, nullptr, TRUE);
        pump(100);
        for (UINT flags : {0u, 1u, 2u, 3u}) {
            if (kind != PLAIN && flags < 2) continue;  // what comes then depends on what the desktop did with the window before
            const BOOL ok = print(w, flags);
            printf("  covered, flags %u: %d, %s\n", flags, ok, color(150, 150));
        }
        DestroyWindow(over);
        pump(300);
        BitBlt(memory, 0, 0, 300, 300, screen, 60, 60, SRCCOPY);
        printf("  on the screen after that: %s\n", color(150, 150));
        DestroyWindow(w);
        pump(50);
    }

    puts("what the window hears, and where the picture goes");
    HWND w = make(PLAIN);
    for (UINT flags : {0u, 2u}) {
        prints = erases = paints = 0;
        print(w, flags);
        printf("  flags %u: %d WM_PRINT, %d WM_ERASEBKGND, %d WM_PAINT\n", flags, prints, erases, paints);
    }
    SetViewportOrgEx(memory, 350, 350, nullptr);
    for (UINT flags : {0u, 1u, 2u, 3u}) {
        print(w, flags);
        printf("  an origin, flags %u: %s\n", flags, color(150, 150));
    }
    SetViewportOrgEx(memory, 0, 0, nullptr);
    HRGN few = CreateRectRgn(0, 0, 20, 20);
    SelectClipRgn(memory, few);
    for (UINT flags : {0u, 1u, 2u, 3u}) {
        print(w, flags);
        printf("  a clip region, flags %u: %s\n", flags, color(150, 150));
    }
    SelectClipRgn(memory, nullptr);

    puts("no picture");
    for (UINT flags : {4u, 0x80000000u}) {
        const BOOL ok = print(w, flags);
        printf("  flags %x: %d, error %lu, %s\n", flags, ok, GetLastError(), color(150, 150));
    }
    ShowWindow(w, SW_HIDE);
    pump(200);
    for (UINT flags : {1u, 3u}) {
        const BOOL ok = print(w, flags);
        printf("  hidden, flags %u: %d, %s\n", flags, ok, color(150, 150));
    }
    ShowWindow(w, SW_SHOWMINNOACTIVE);
    pump(300);
    for (UINT flags : {1u, 3u}) {
        const BOOL ok = print(w, flags);
        printf("  minimized, flags %u: %d, %s\n", flags, ok, color(150, 150));
    }
    DestroyWindow(w);
    BOOL ok = print(w, 0);
    printf("  closed: %d, error %lu\n", ok, GetLastError());
}
