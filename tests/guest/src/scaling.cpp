// How a swap chain's frame gets into a window of another size: stretched, or as it is with a colour beside it, and a part of it.
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>

#include <cstdio>

static HWND g_window;
static ID3D11Device* g_device;
static ID3D11DeviceContext1* g_context;
static IDXGIFactory2* g_factory;

static unsigned at(int x, int y) {
    HDC dc = GetDC(g_window);
    const COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(g_window, dc);
    return GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
}

static void show(const char* name, DXGI_SCALING scaling, int cx, int cy, bool part) {
    SetWindowPos(g_window, nullptr, 0, 0, cx, cy, SWP_NOZORDER | SWP_NOMOVE);
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = 400, d.Height = 300, d.Format = DXGI_FORMAT_B8G8R8A8_UNORM, d.SampleDesc.Count = 1, d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2, d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, d.Scaling = scaling;
    IDXGISwapChain1* chain = nullptr;
    if (HRESULT r = g_factory->CreateSwapChainForHwnd(g_device, g_window, &d, nullptr, nullptr, &chain)) {
        printf("%s: no swap chain, %08lx\n", name, r);
        return;
    }
    IDXGISwapChain2* two = nullptr;
    chain->QueryInterface(__uuidof(IDXGISwapChain2), reinterpret_cast<void**>(&two));
    if (part) two->SetSourceSize(100, 75);
    if (scaling == DXGI_SCALING_NONE) {
        const DXGI_RGBA green{0, 1, 0, 1};
        chain->SetBackgroundColor(&green);
    }
    ID3D11Texture2D* texture = nullptr;
    chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
    ID3D11RenderTargetView* view = nullptr;
    g_device->CreateRenderTargetView(texture, nullptr, &view);
    const float red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
    const D3D11_RECT corner{0, 0, 100, 75};
    g_context->ClearRenderTargetView(view, red);
    g_context->ClearView(view, blue, &corner, 1);
    const HRESULT r = chain->Present(0, 0);
    printf("%s, %dx%d: %08lx, %06x %06x %06x %06x\n", name, cx, cy, r, at(45, 20), at(60, 30), at(130, 50), at(cx - 5, cy - 5));
    view->Release(), texture->Release(), two->Release(), chain->Release();
    g_context->ClearState();
    g_context->Flush();
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW k{};
    k.lpfnWndProc = DefWindowProcW;
    k.lpszClassName = L"scaling";
    RegisterClassW(&k);
    g_window = CreateWindowW(L"scaling", L"", WS_POPUP | WS_VISIBLE, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
    ID3D11DeviceContext* c = nullptr;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_device, nullptr, &c);
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_context));
    IDXGIDevice* x = nullptr;
    g_device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x));
    IDXGIAdapter* a = nullptr;
    x->GetAdapter(&a);
    a->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&g_factory));
    show("stretched", DXGI_SCALING_STRETCH, 200, 100, false);
    show("stretched", DXGI_SCALING_STRETCH, 600, 400, false);
    show("a part, stretched", DXGI_SCALING_STRETCH, 200, 100, true);
    show("as it is", DXGI_SCALING_NONE, 200, 100, false);
    show("as it is", DXGI_SCALING_NONE, 600, 400, false);
    printf("done\n");
    ExitProcess(0);
}
