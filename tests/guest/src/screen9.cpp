// Direct3D 9 with the whole screen for itself. Its frames fill it, also when the program moves its window away afterwards.
#include <windows.h>
#include <d3d9.h>

#include <cstdio>

static COLORREF at(int x, int y) {
    HDC all = GetDC(nullptr);
    const COLORREF c = GetPixel(all, x, y);
    ReleaseDC(nullptr, all);
    return c;
}

int main() {
    WNDCLASSA k{0, DefWindowProcA, 0, 0, GetModuleHandleA(nullptr), nullptr, nullptr, nullptr, nullptr, "screen9"};
    RegisterClassA(&k);
    HWND w = CreateWindowExA(0, "screen9", "", WS_POPUP | WS_VISIBLE, 40, 20, 640, 480, nullptr, nullptr, k.hInstance, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = 640, pp.BackBufferHeight = 480, pp.BackBufferFormat = D3DFMT_X8R8G8B8, pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD, pp.hDeviceWindow = w;
    IDirect3DDevice9* d = nullptr;
    const HRESULT made = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &d);
    if (FAILED(made)) return printf("no device: %08lx\n", made), 1;
    printf("the screen: %dx%d\n", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    SetWindowPos(w, nullptr, 40, 20, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    for (int i = 0; i < 6; ++i) {
        d->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 128, 0), 1, 0);
        d->Present(nullptr, nullptr, nullptr, nullptr);
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    }
    printf("top left %06lx, bottom right %06lx\n", at(2, 2), at(637, 477));
    d->Release();
    d3d->Release();
}
