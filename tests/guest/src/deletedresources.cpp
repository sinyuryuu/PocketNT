// What dcomp.dll hears of the resources it has given up: those it has marked, once nothing uses them any more. Without that it keeps
// each surface that was ever drawn, and the Direct3D device with it, which a program that closes its WinUI 3 window does not survive.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <initializer_list>

template <typename F> static F service(const char* name) { return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"win32u.dll"), name))); }

enum : DWORD { kSurface = 41, kDrawn = 116, kVisual = 180 };  // types of resources: what a drawn surface is, the mark alone gives up
enum : DWORD { kContent = 11, kRoot = 52 };                   // what a visual has

struct Channel {
    HANDLE h = nullptr;
    DWORD* batch = nullptr;
    BOOLEAN flag = 0;
    Channel() {
        SIZE_T size = 0x1000;
        service<LONG(NTAPI*)(HANDLE*, SIZE_T*, DWORD**)>("NtDCompositionCreateChannel")(&h, &size, &batch);
    }
    void say(DWORD size) {
        DWORD done;
        service<LONG(NTAPI*)(HANDLE, DWORD, DWORD*, BOOLEAN*)>("NtDCompositionProcessChannelBatchBuffer")(h, size, &done, &flag);
    }
    void words(DWORD a, DWORD b, DWORD c = 0, DWORD d = 0, DWORD e = 0, DWORD size = 16) { batch[0] = a, batch[1] = b, batch[2] = c, batch[3] = d, batch[4] = e, say(size); }
    void make(DWORD id, DWORD type = kVisual) { words(2, id, type); }
    void mark(DWORD id, DWORD64 mark) { words(19, id, static_cast<DWORD>(mark), static_cast<DWORD>(mark >> 32)); }
    void drop(DWORD id) { words(4, id, 0, 0, 0, 8); }
    void leave(DWORD id, DWORD64 with) { mark(id, with), drop(id); }
    void refer(DWORD id, DWORD what, DWORD other) { words(16, id, what, other); }
    void commit() {
        DWORD id, more;
        service<LONG(NTAPI*)(HANDLE, DWORD*, DWORD*, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR)>("NtDCompositionCommitChannel")(h, &id, &more, 0, 0, 0, 0, 0);
        Sleep(30);
    }
    LONG ask(DWORD room, SIZE_T* to, DWORD* n) { return service<LONG(NTAPI*)(HANDLE, DWORD, SIZE_T*, DWORD*)>("NtDCompositionGetDeletedResources")(h, room, to, n); }
    // Whether the last batch said that something is gone, and what is.
    void gone(const char* what, DWORD room = 8) {
        SIZE_T marks[8];
        DWORD n = 99;
        const LONG s = ask(room, marks, &n);
        printf("%s: %d, %08lx, %lu:", what, flag, s, n);
        for (DWORD i = 0; !s && i < n && i < 8; ++i) printf(" %llx", static_cast<DWORD64>(marks[i]));
        printf("\n");
    }
};

template <typename T> static void** out(T** p) { return reinterpret_cast<void**>(p); }

// How often a composition device and its Direct3D device are still in use, when a window with so many drawn surfaces is gone.
static void surfaces(int count) {
    ID3D11Device* d3d = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDCompositionDevice* device = nullptr;
    IDCompositionTarget* target = nullptr;
    HWND w = CreateWindowExW(WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (SUCCEEDED(hr)) hr = d3d->QueryInterface(__uuidof(IDXGIDevice), out(&dxgi));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), out(&device));
    if (SUCCEEDED(hr)) hr = device->CreateTargetForHwnd(w, TRUE, &target);
    for (int i = 0; SUCCEEDED(hr) && i < count; ++i) {
        IDCompositionVisual* visual = nullptr;
        IDCompositionSurface* surface = nullptr;
        ID3D11Texture2D* texture = nullptr;
        POINT at;
        hr = device->CreateVisual(&visual);
        if (SUCCEEDED(hr)) hr = device->CreateSurface(50, 50, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        if (SUCCEEDED(hr)) hr = surface->BeginDraw(nullptr, __uuidof(ID3D11Texture2D), out(&texture), &at);
        if (texture) texture->Release();
        if (SUCCEEDED(hr)) hr = surface->EndDraw();
        if (SUCCEEDED(hr)) visual->SetContent(surface), target->SetRoot(visual), hr = device->Commit();
        if (surface) surface->Release();
        if (visual) visual->Release();
    }
    if (FAILED(hr)) return static_cast<void>(printf("no surface: %08lx\n", hr));
    target->Release();
    const ULONG composition = device->Release();
    dxgi->Release();
    const ULONG direct3d = d3d->Release();
    printf("%d drawn: composition %lu, Direct3D %lu\n", count, composition, direct3d);
    DestroyWindow(w);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    for (int n : {0, 1, 3}) surfaces(n);

    Channel c;
    c.gone("a new channel");
    c.make(1), c.make(2), c.mark(2, 0x12345678), c.gone("only marked");
    c.drop(2), c.gone("deleted"), c.refer(1, kContent, 0), c.gone("and told once");
    c.make(2), c.drop(2), c.gone("without a mark");
    c.make(2), c.leave(2, 0x22), c.refer(1, kContent, 0), c.commit(), c.refer(1, kContent, 0), c.gone("told until it is fetched");

    c.make(3, kSurface), c.refer(1, kContent, 3), c.leave(3, 0x33), c.commit(), c.gone("a visual shows it"), c.refer(1, kContent, 0), c.gone("no more");
    c.make(3, kSurface), c.make(2), c.refer(2, kContent, 3), c.leave(3, 0x34), c.leave(2, 0x24), c.gone("with its visual");

    c.make(3, kDrawn), c.mark(3, 0x35), c.gone("given up by the mark"), c.drop(3), c.gone("its number too");
    c.make(3, kDrawn), c.make(2), c.refer(2, kContent, 3), c.mark(3, 0x36), c.gone("a visual shows it"), c.drop(2), c.gone("the visual is deleted");

    for (DWORD i : {25, 20, 31, 22, 23, 24, 21, 26, 27, 28}) c.make(i), c.leave(i, i);
    c.gone("ten"), c.gone("one more", 1), c.gone("the rest"), c.gone("nothing");

    // The root of a window: the picture stays until the commit, and the program is told before.
    HWND w = CreateWindowExW(WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    HANDLE target = nullptr;
    service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(w, TRUE, &target);
    auto open = [&] {
        c.batch[0] = 3, c.batch[1] = 5, *reinterpret_cast<DWORD64*>(c.batch + 2) = reinterpret_cast<SIZE_T>(target), c.batch[4] = kVisual, c.batch[5] = 0;
        c.say(24);
    };
    open(), c.make(2), c.make(3, kDrawn), c.refer(2, kContent, 3), c.refer(5, kRoot, 2), c.commit();
    c.mark(3, 0x37), c.leave(2, 0x27), c.gone("a window shows them"), c.refer(5, kRoot, 0), c.gone("no more"), c.commit(), c.gone("the commit");
    c.make(2), c.refer(5, kRoot, 2), c.commit(), c.leave(2, 0x28), c.gone("a window shows it"), c.drop(5), c.gone("its target is deleted"), c.commit(), c.gone("the commit");

    SIZE_T marks[9];
    DWORD n = 0;
    printf("room for 0: %08lx, for 9: %08lx\n", c.ask(0, marks, &n), c.ask(9, marks, &n));
    return 0;
}
