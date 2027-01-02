// DXGI desktop duplication, with which OBS, remote desktops and many games' overlays read the screen: IDXGIOutput1::DuplicateOutput,
// its frames, what of them is new, and the mouse.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdio.h>

static HWND g_window;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) { return DefWindowProcW(w, m, a, b); }
static void pump(DWORD ms) {
    MSG m;
    for (const DWORD from = GetTickCount(); GetTickCount() - from < ms; Sleep(5))
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}
static void color(COLORREF c) {
    HDC dc = GetDC(g_window);
    RECT r;
    GetClientRect(g_window, &r);
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
    ReleaseDC(g_window, dc);
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c{};
    c.hCursor = LoadCursorW(0, MAKEINTRESOURCEW(32512)), c.lpfnWndProc = proc, c.lpszClassName = L"outputdup";
    RegisterClassW(&c);
    g_window = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200, 0, 0, 0, 0);
    pump(100);
    color(RGB(255, 0, 0));
    ID3D11Device *d = 0;
    ID3D11DeviceContext *x = 0;
    HRESULT hr = D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d, 0, &x);
    IDXGIDevice *dx = 0;
    IDXGIAdapter *a = 0;
    IDXGIOutput *o = 0;
    IDXGIOutput1 *o1 = 0;
    if (d) d->QueryInterface(IID_PPV_ARGS(&dx)), dx->GetAdapter(&a), a->EnumOutputs(0, &o);
    if (o) o->QueryInterface(IID_PPV_ARGS(&o1));
    printf("device %lx, output %s\n", hr, o1 ? "yes" : "no");
    if (!o1) return 1;
    IDXGIOutputDuplication *dup = 0;
    hr = o1->DuplicateOutput(d, &dup);
    printf("DuplicateOutput %lx\n", hr);
    if (!dup) return 1;
    DXGI_OUTDUPL_DESC desc{};
    dup->GetDesc(&desc);
    printf("as large as the screen %s, format %d, in memory %d\n",
           int(desc.ModeDesc.Width) == GetSystemMetrics(SM_CXSCREEN) && int(desc.ModeDesc.Height) == GetSystemMetrics(SM_CYSCREEN) ? "yes" : "no", desc.ModeDesc.Format,
           desc.DesktopImageInSystemMemory);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 1, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_B8G8R8A8_UNORM, td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *one = 0;
    d->CreateTexture2D(&td, 0, &one);
    // Each colour that the window gets is to arrive, in one of the next frames.
    const COLORREF colors[] = {RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0)};
    for (int i = 0; i < 4; ++i) {
        color(colors[i]);
        unsigned seen = 0, want = 0xFF000000 | GetRValue(colors[i]) << 16 | GetGValue(colors[i]) << 8 | GetBValue(colors[i]);
        bool dirty = false, time = false;
        HRESULT last = 0;
        for (int n = 0; n < 60 && seen != want; ++n) {
            pump(5);
            DXGI_OUTDUPL_FRAME_INFO f{};
            IDXGIResource *r = 0;
            last = dup->AcquireNextFrame(100, &f, &r);
            if (last == DXGI_ERROR_WAIT_TIMEOUT) continue;
            if (FAILED(last)) break;
            ID3D11Texture2D *t = 0;
            r->QueryInterface(IID_PPV_ARGS(&t));
            if (f.LastPresentTime.QuadPart) {
                D3D11_BOX box{200, 200, 0, 201, 201, 1};
                x->CopySubresourceRegion(one, 0, 0, 0, 0, t, 0, &box);
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(x->Map(one, 0, D3D11_MAP_READ, 0, &m))) seen = *static_cast<unsigned *>(m.pData), x->Unmap(one, 0);
                time = true;
                RECT rects[64];
                UINT need = 0;
                if (f.TotalMetadataBufferSize && SUCCEEDED(dup->GetFrameDirtyRects(sizeof rects, rects, &need)))
                    for (UINT k = 0; k < need / sizeof(RECT); ++k) dirty |= rects[k].left <= 200 && rects[k].right > 200 && rects[k].top <= 200 && rects[k].bottom > 200;
            }
            t->Release();
            r->Release();
            dup->ReleaseFrame();
        }
        printf("colour %d: %s, a time %s, in a changed part %s, last %lx\n", i, seen == want ? "arrived" : "missing", time ? "yes" : "no", dirty ? "yes" : "no", last == DXGI_ERROR_WAIT_TIMEOUT ? 0 : last);
        if (seen != want) printf("  %08x, not %08x\n", seen, want);
    }
    // The mouse over the window: where it is, and its picture, for Windows' arrow and for one of the program's own.
    BYTE mask[32 * 4], other[32 * 4];
    memset(mask, 0xFF, sizeof mask), memset(other, 0, sizeof other);
    mask[0] = 0x3F, other[4] = 0x80;
    HCURSOR own = CreateCursor(0, 3, 5, 32, 32, mask, other);
    for (int k = 0; k < 2; ++k) {
        bool place = false;
        DXGI_OUTDUPL_POINTER_SHAPE_INFO s{};
        static BYTE buffer[65536 * 4];
        UINT drawn = 0;
        if (k) SetClassLongPtrW(g_window, GCLP_HCURSOR, LONG_PTR(own));
        for (int i = 0; i < 30 && !(place && (k ? s.Type == 1 : s.Type == 2)); ++i) {
            SetCursorPos(150 + i, 160);
            if (k) SetCursor(own);
            pump(20);
            DXGI_OUTDUPL_FRAME_INFO f{};
            IDXGIResource *r = 0;
            if (FAILED(dup->AcquireNextFrame(200, &f, &r))) continue;
            UINT need = 0;
            if (f.PointerShapeBufferSize && SUCCEEDED(dup->GetFramePointerShape(sizeof buffer, buffer, &need, &s)))
                for (UINT n = drawn = 0; n < need; ++n) drawn += buffer[n] != 0;
            const POINT at{f.PointerPosition.Position.x + s.HotSpot.x, f.PointerPosition.Position.y + s.HotSpot.y};
            place |= f.LastMouseUpdateTime.QuadPart && f.PointerPosition.Visible && at.x >= 150 && at.x < 180 && at.y == 160;
            r->Release();
            dup->ReleaseFrame();
        }
        printf("%s: place %s, type %u, square %s, drawn %s", k ? "its own" : "the arrow", place ? "yes" : "no", s.Type, s.Width == (s.Type == 1 ? s.Height / 2 : s.Height) ? "yes" : "no", drawn ? "yes" : "no");
        if (k) printf(", %ux%u, points at %ld,%ld, row %02x %02x, %02x %02x", s.Width, s.Height, s.HotSpot.x, s.HotSpot.y, buffer[0], buffer[1], buffer[s.Pitch * 32], buffer[s.Pitch * 33]);
        puts("");
    }
    DXGI_OUTDUPL_FRAME_INFO f{};
    IDXGIResource *r = 0;
    printf("ReleaseFrame without one %lx\n", dup->ReleaseFrame());
    IDXGIOutputDuplication *second = 0;
    printf("a second one %lx\n", o1->DuplicateOutput(d, &second));
    if (second) second->Release();
    for (int i = 0; i < 50 && SUCCEEDED(hr = dup->AcquireNextFrame(300, &f, &r)); ++i) r->Release(), dup->ReleaseFrame();
    printf("when nothing changes %lx\n", hr);
    dup->Release();
    printf("one after the first %lx\n", hr = o1->DuplicateOutput(d, &dup));
    if (FAILED(hr)) return 1;
    hr = dup->AcquireNextFrame(1000, &f, &r);
    printf("its first frame %lx, with a picture %s\n", hr, f.LastPresentTime.QuadPart ? "yes" : "no");
}
