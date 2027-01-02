// A tree of visuals that goes on in another channel of DirectComposition: how WinUI 3 (Windows App SDK) puts what it has drawn into its
// window. No documented function does that, so this says it to the kernel as dcomp.dll does, and looks at the screen.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstdlib>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }
template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

enum : DWORD { kVisual = 180, kSurface = 41 };                  // types of resources
enum : DWORD { kLeft = 1, kTop = 2, kContent = 11, kClip = 13, kOpacity = 26, kRoot = 52 };  // what a visual has

static ID3D11Device* g_d3d;
static ID3D11DeviceContext* g_context;
static IDXGIFactoryMedia* g_factory;

struct Channel {
    HANDLE h = nullptr;
    DWORD* batch = nullptr;
    Channel() {
        SIZE_T size = 0x1000;
        service<LONG(NTAPI*)(HANDLE*, SIZE_T*, DWORD**)>("NtDCompositionCreateChannel")(&h, &size, &batch);
    }
    LONG say(DWORD size) {
        DWORD done;
        BOOLEAN gone;
        return service<LONG(NTAPI*)(HANDLE, DWORD, DWORD*, BOOLEAN*)>("NtDCompositionProcessChannelBatchBuffer")(h, size, &done, &gone);
    }
    // A handle has 64 bits in a command, in those of 32-bit programs, too.
    void handle(DWORD at, HANDLE h) { batch[at] = HandleToULong(h), batch[at + 1] = 0; }
    LONG words(DWORD a, DWORD b, DWORD c = 0, DWORD d = 0, DWORD e = 0, DWORD size = 16) { return batch[0] = a, batch[1] = b, batch[2] = c, batch[3] = d, batch[4] = e, say(size); }
    LONG visual(DWORD id) { return words(2, id, kVisual); }
    LONG drop(DWORD id) { return words(4, id, 0, 0, 0, 8); }
    LONG refer(DWORD id, DWORD what, DWORD other) { return words(16, id, what, other); }
    LONG child(DWORD id, DWORD other) { return words(20, id, other, 1, 0, 20); }
    LONG number(DWORD id, DWORD what, float v) { return words(12, id, what, *reinterpret_cast<DWORD*>(&v)); }
    LONG open(DWORD id, HANDLE of, DWORD type, DWORD place) { return batch[0] = 3, batch[1] = id, handle(2, of), batch[4] = type, batch[5] = place, say(24); }
    LONG clip(DWORD id, float l, float t, float r, float b) {
        batch[0] = 15, batch[1] = id, batch[2] = kClip, batch[3] = 16;
        const float v[4] = {l, t, r, b};
        CopyMemory(batch + 4, v, 16);
        return say(32);
    }
    void surface(DWORD id, HANDLE of) {
        words(2, id, kSurface);
        batch[0] = 13, batch[1] = id, batch[2] = batch[3] = 0, handle(4, of);
        say(24);
    }
    LONG commit() {
        DWORD id, more;
        const LONG s = service<LONG(NTAPI*)(HANDLE, DWORD*, DWORD*, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR)>("NtDCompositionCommitChannel")(h, &id, &more, 0, 0, 0, 0, 0);
        if (s) printf("(commit %08lx) ", s);
        return s;
    }
    LONG release() {
        DWORD64 gone = 0;
        return service<LONG(NTAPI*)(HANDLE, DWORD64*)>("NtDCompositionReleaseAllResources")(h, &gone);
    }
    LONG destroy() { return service<LONG(NTAPI*)(HANDLE)>("NtDCompositionDestroyChannel")(h); }
};

// A surface of 100x100 with one colour.
static HANDLE surface(float r, float g, float b) {
    HANDLE h = nullptr;
    DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &h);
    DXGI_SWAP_CHAIN_DESC1 d{100, 100, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    IDXGISwapChain1* chain = nullptr;
    HRESULT hr = g_factory->CreateSwapChainForCompositionSurfaceHandle(g_d3d, h, &d, nullptr, &chain);
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    if (SUCCEEDED(hr)) hr = chain->GetBuffer(0, __uuidof(ID3D11Texture2D), out(&texture));
    if (SUCCEEDED(hr)) hr = g_d3d->CreateRenderTargetView(texture, nullptr, &view);
    if (FAILED(hr)) printf("no surface: %08lx\n", hr), exit(1);
    const float colour[4] = {r, g, b, 1};
    g_context->ClearRenderTargetView(view, colour);
    chain->Present(0, 0);
    return h;
}

// What is at four places of the window: its corner, 50, 130 and 170 from there both ways. W: nothing but the window, r: half of R. It is asked for
// its picture, as the screen of a remote desktop is not drawn while nobody looks at it.
static HWND g_window;
static void see(const char* what) {
    for (const DWORD end = GetTickCount() + 250; static_cast<int>(end - GetTickCount()) > 0; Sleep(5))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 200);
    HGDIOBJ before = SelectObject(dc, bitmap);
    PrintWindow(g_window, dc, 2 /* PW_RENDERFULLCONTENT */);
    char seen[5] = {};
    static const int kAt[] = {5, 50, 130, 170};
    for (int i = 0; i < 4; ++i) {
        const COLORREF c = GetPixel(dc, kAt[i], kAt[i]);
        seen[i] = c == RGB(255, 0, 0) ? 'R' : c == RGB(0, 255, 0) ? 'G' : c == RGB(0, 0, 255) ? 'B' : c == RGB(255, 255, 255) ? 'W' : GetRValue(c) > 250 && abs(GetGValue(c) - 128) < 3 ? 'r' : '?';
    }
    SelectObject(dc, before);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    printf("%s: %s\n", what, seen);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    IDXGIFactory2* factory = nullptr;
    if (SUCCEEDED(hr)) hr = CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), out(&factory));
    if (SUCCEEDED(hr)) hr = factory->QueryInterface(__uuidof(IDXGIFactoryMedia), out(&g_factory));
    if (FAILED(hr)) return printf("no Direct3D: %08lx\n", hr), 1;
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    g_window = w;
    see("the window alone");

    auto make = service<LONG(NTAPI*)(DWORD, HANDLE*)>("NtDCompositionCreateSharedResourceHandle");
    HANDLE shared = nullptr, target = nullptr;
    printf("a shared visual: %08lx", make(kVisual, &shared));
    HANDLE nothing = nullptr;
    printf(", a shared surface: %08lx\n", make(kSurface, &nothing));
    service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(w, TRUE, &target);

    // One channel has the window, and in it a visual for what comes from elsewhere: 1 is the window's target, 2 its root, 3 the place.
    Channel a, b;
    a.open(1, target, kVisual, 0), a.visual(2), a.refer(1, kRoot, 2);
    printf("the place: %08lx", a.open(3, shared, kVisual, 1));
    a.child(2, 3), a.number(3, kLeft, 40), a.number(3, kTop, 40), a.surface(4, surface(0, 1, 0));
    printf(", with content: %08lx", a.refer(3, kContent, 4));
    a.commit();
    // The other one has the content: 1 is the target, 2 its root.
    printf(", the target: %08lx\n", b.open(1, shared, kVisual, 0));
    b.visual(2), b.surface(3, surface(1, 0, 0)), b.refer(2, kContent, 3), b.refer(1, kRoot, 2);
    see("before the other channel commits: what the place has itself");
    b.commit();
    see("after that");
    b.number(2, kLeft, 30), b.number(2, kTop, 30), b.commit();
    see("its root moves by 30");
    a.number(3, kLeft, 0), a.number(3, kTop, 0), a.commit();
    see("the place moves to the corner");
    a.visual(5), a.surface(6, surface(0, 0, 1)), a.refer(5, kContent, 6), a.number(5, kLeft, 60), a.number(5, kTop, 60);
    printf("a child for the place: %08lx\n", a.child(3, 5));
    a.commit();
    see("it has one, from 60 on");

    printf("a second place: %08lx, a second target: %08lx\n", a.open(7, shared, kVisual, 1), b.open(7, shared, kVisual, 0));
    CloseHandle(shared);
    b.number(2, kLeft, 0), b.number(2, kTop, 0), b.commit();
    see("the handle is closed, and the root at 0");
    b.refer(1, kRoot, 0), b.commit();
    see("no root: what the place has itself");
    b.refer(1, kRoot, 2), b.commit();
    see("the root again");
    b.drop(1), b.commit();
    see("no target");

    a.words(23, 2, 3, 0, 0, 12), a.drop(3), a.commit();
    see("no place");
    make(kVisual, &shared);
    a.open(3, shared, kVisual, 1), a.child(2, 3), a.commit();
    b.open(1, shared, kVisual, 0), b.refer(1, kRoot, 2), b.commit();
    see("another one");
    b.refer(1, kRoot, 0), b.drop(1), b.commit();
    see("no root and no target, at once");
    printf("a target again: %08lx\n", b.open(1, shared, kVisual, 0));
    b.refer(1, kRoot, 2), b.commit();
    see("with a root");
    b.drop(1);
    const LONG early = b.open(1, shared, kVisual, 0);
    b.commit();
    printf("one dropped, and a target again before a commit: %08lx, after it: %08lx\n", early, early ? b.open(1, shared, kVisual, 0) : 0);
    b.refer(1, kRoot, 2), b.commit();
    see("with a root");
    a.words(23, 2, 3, 0, 0, 12), a.drop(3);
    const LONG soon = a.open(3, shared, kVisual, 1);
    a.commit();
    printf("the same for the place: %08lx, %08lx\n", soon, soon ? a.open(3, shared, kVisual, 1) : 0);
    a.child(2, 3), a.commit();
    see("with it");
    a.number(3, kOpacity, .5f), a.commit();
    see("the place is half there");
    a.number(3, kOpacity, 1), a.clip(3, 20, 20, 60, 60), a.commit();
    see("whole, from 20 to 60 of it");
    a.refer(1, kRoot, 0), a.commit();
    see("the window has no root");
    a.refer(1, kRoot, 2), a.commit();
    see("it has one again");
    printf("all released: %08lx", b.release());
    printf(", once more: %08lx\n", b.release());
    see("that is");
    a.number(2, kTop, 0), a.commit();
    see("and after the window's channel commits");
    printf("destroyed: %08lx", b.destroy());
    printf(" %08lx\n", a.destroy());
    see("no channels");
    DestroyWindow(w);
}
