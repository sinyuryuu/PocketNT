// Frames that the display can get without a copy in memory (scripts/test_app.sh runs this in the app, where it does): what is on the
// screen afterwards has to be the newest frame with its own colours. Every colour has more red than blue, so an exchange of the two is seen.
// With a file's name, the results go there.
#include <windows.h>

#include <d3d11_1.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>

namespace {

ID3D11Device* g_device;
ID3D11DeviceContext* g_context;
ID3D11DeviceContext1* g_clear;
IDXGIDevice* g_dxgi;
IDXGIFactory2* g_factory;

constexpr int kColumns = 5, kCells = 20, kWidth = 48, kHeight = 50;

void pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(2);
    } while (GetTickCount64() < end);
}

RECT cell(int i) {
    const LONG x = i % kColumns * kWidth, y = i / kColumns * kHeight;
    return {x, y, x + kWidth, y + kHeight};
}
COLORREF tone(int i, int round) { return RGB(200 - i * 5, 60 + (i + round * 7) * 37 % 120, 10 + i * 2); }
bool near_to(COLORREF a, COLORREF b) {
    auto close = [](int x, int y) { return abs(x - y) < 4; };
    return close(GetRValue(a), GetRValue(b)) && close(GetGValue(a), GetGValue(b)) && close(GetBValue(a), GetBValue(b));
}

struct Shown {
    HWND window = nullptr;
    IDXGISwapChain1* chain = nullptr;
    COLORREF now[kCells] = {};
    int x = 0;

    bool open(int at, DXGI_FORMAT format, UINT buffers, bool composed) {
        x = at;
        const DWORD ex = WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | (composed ? WS_EX_NOREDIRECTIONBITMAP : 0);
        window = CreateWindowExW(ex, L"shownframes", L"", WS_POPUP, x, 60, kColumns * kWidth, kCells / kColumns * kHeight, nullptr, nullptr, nullptr, nullptr);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        pump(50);
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = kColumns * kWidth, d.Height = kCells / kColumns * kHeight, d.Format = format;
        d.SampleDesc.Count = 1, d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, d.BufferCount = buffers;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        if (!composed) return SUCCEEDED(g_factory->CreateSwapChainForHwnd(g_device, window, &d, nullptr, nullptr, &chain));
        d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        IDCompositionDevice* device;
        IDCompositionTarget* target;
        IDCompositionVisual* visual;
        if (FAILED(g_factory->CreateSwapChainForComposition(g_device, &d, nullptr, &chain))) return false;
        if (FAILED(DCompositionCreateDevice(g_dxgi, IID_PPV_ARGS(&device)))) return false;
        if (FAILED(device->CreateTargetForHwnd(window, TRUE, &target)) || FAILED(device->CreateVisual(&visual))) return false;
        visual->SetContent(chain), target->SetRoot(visual);
        return SUCCEEDED(device->Commit());
    }

    // One part, which the program says is the only new one, or all of them.
    void draw(int only, int round) {
        ID3D11Texture2D* buffer;
        ID3D11RenderTargetView* view;
        chain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        g_device->CreateRenderTargetView(buffer, nullptr, &view);
        for (int i = 0; i < kCells; ++i) {
            if (only >= 0 && i != only) continue;
            const COLORREF c = now[i] = tone(i, round);
            const float f[4] = {GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f, 1};
            const RECT r = cell(i);
            g_clear->ClearView(view, f, &r, 1);
        }
        view->Release(), buffer->Release();
        DXGI_PRESENT_PARAMETERS p{};
        RECT r = cell(only < 0 ? 0 : only);
        if (only >= 0) p.DirtyRectsCount = 1, p.pDirtyRects = &r;
        chain->Present1(0, 0, &p);
        pump(0);
    }

    void look(const char* what) const {
        pump(250);
        HDC screen = GetDC(nullptr);
        int right = 0, turned = 0;
        for (int i = 0; i < kCells; ++i) {
            const RECT r = cell(i);
            const COLORREF c = GetPixel(screen, x + r.left + kWidth / 2, 60 + r.top + kHeight / 2);
            right += near_to(c, now[i]);
            turned += near_to(RGB(GetBValue(c), GetGValue(c), GetRValue(c)), now[i]);
        }
        ReleaseDC(nullptr, screen);
        printf("  %s: %d of %d right", what, right, kCells);
        if (turned) printf(", %d with red and blue exchanged", turned);
        printf("\n");
    }

    void close() {
        if (chain) chain->Release();
        g_context->ClearState(), g_context->Flush();
        DestroyWindow(window);
        pump(50);
    }
};

// What covers the screen while Windows starts has to be gone first.
void wait_for_screen() {
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"shownframes", L"", WS_POPUP, 40, 60, 600, 200, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    HDC screen = GetDC(nullptr);
    for (int i = 0; i < 200; ++i) {
        HDC dc = GetDC(w);
        const RECT all{0, 0, 600, 200};
        HBRUSH b = CreateSolidBrush(tone(0, 0));
        FillRect(dc, &all, b);
        DeleteObject(b), ReleaseDC(w, dc);
        pump(100);
        if (near_to(GetPixel(screen, 60, 80), tone(0, 0)) && near_to(GetPixel(screen, 600, 240), tone(0, 0))) break;
    }
    ReleaseDC(nullptr, screen);
    DestroyWindow(w);
    pump(50);
}

void parts(const char* name, DXGI_FORMAT format, UINT buffers) {
    printf("%s\n", name);
    Shown a;
    if (!a.open(40, format, buffers, false)) return void(puts("  no swap chain"));
    for (int i = 0; i < 40; ++i) a.draw(-1, i % 3), pump(12);  // until its frames may go to the display
    a.look("whole frames");
    a.draw(-1, 4);
    for (int i = 0; i < kCells; i += 2) a.draw(i, 5);
    a.look("ten parts are new");
    pump(1200);
    a.draw(-1, 6);
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < kCells; ++i) a.draw(i * 7 % kCells, 7 + k);
    a.look("each part twice");
    a.close();
}

void two(const char* name, bool composed) {
    printf("%s\n", name);
    Shown a, b;
    if (!a.open(40, DXGI_FORMAT_B8G8R8A8_UNORM, 2, false) || !b.open(340, DXGI_FORMAT_B8G8R8A8_UNORM, 2, composed)) return void(puts("  no swap chain"));
    for (int i = 0; i < 40; ++i) a.draw(-1, i % 3), pump(12);
    for (int i = 0; i < 20; ++i) a.draw(-1, i % 5), b.draw(-1, i % 4);
    a.look("by turns, the first"), b.look("by turns, the second");
    pump(1200);
    for (int i = 0; i < 10; ++i) a.draw(-1, i % 5), pump(12);
    b.draw(-1, 6), b.draw(-1, 8);
    a.look("the first, then the second"), b.look("the second after it");
    b.close(), a.close();
}

}  // namespace

int main(int count, char** args) {
    if (count > 1 && !freopen(args[1], "w", stdout)) return 1;
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDPIAware();
    D3D_FEATURE_LEVEL level;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_device, &level, &g_context)))
        return puts("no Direct3D"), 1;
    IDXGIAdapter* adapter;
    g_context->QueryInterface(IID_PPV_ARGS(&g_clear));
    g_device->QueryInterface(IID_PPV_ARGS(&g_dxgi));
    g_dxgi->GetAdapter(&adapter);
    adapter->GetParent(IID_PPV_ARGS(&g_factory));
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW, c.lpszClassName = L"shownframes";
    RegisterClassW(&c);
    wait_for_screen();
    parts("blue first, two buffers", DXGI_FORMAT_B8G8R8A8_UNORM, 2);
    parts("red first, two buffers", DXGI_FORMAT_R8G8B8A8_UNORM, 2);
    parts("blue first, three buffers", DXGI_FORMAT_B8G8R8A8_UNORM, 3);
    two("two windows of one size", false);
    two("one of DirectComposition beside one of its size", true);
    puts("done");
    return 0;
}
