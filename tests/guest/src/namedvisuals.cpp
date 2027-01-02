// A visual that is made for others: its name opens it in another channel, also in another process, which then gives it a root. DataExchangeHost,
// which does the dragging of WinUI 3 (Windows App SDK), hands one to the program so. No documented function does that, so this says it to the
// kernel as dcomp.dll does, and looks at the screen.
#include <windows.h>

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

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
    LONG name(DWORD id, HANDLE* to) {
        batch[0] = 9, batch[1] = id, batch[2] = 0x80000000, batch[3] = 3;
        const LONG s = say(16);
        *to = s ? nullptr : ULongToHandle(batch[2]);
        return s;
    }
    LONG shared_visual(DWORD id, DWORD type = kVisual) { return words(2, id, type, 1); }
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


static void start() {
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_d3d, nullptr, &g_context);
    IDXGIFactory2* factory = nullptr;
    if (SUCCEEDED(hr)) hr = CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), out(&factory));
    if (SUCCEEDED(hr)) hr = factory->QueryInterface(__uuidof(IDXGIFactoryMedia), out(&g_factory));
    if (FAILED(hr)) printf("no Direct3D: %08lx\n", hr), exit(1);
}
// The other program: one step for each letter it is told.
static int other(HANDLE name, HANDLE go, HANDLE done) {
    start();
    Channel b;
    for (const char step : {'o', 'c', 'm', 'r', 'd', 'O', 'x'}) {
        SetEvent(done);
        if (WaitForSingleObject(go, 15000)) return 1;
        printf("    there, %c:", step);
        switch (step) {
        case 'o': printf(" open %08lx", b.open(1, name, kVisual, 0)); break;
        case 'c': b.visual(2), b.surface(3, surface(1, 0, 0)); printf(" content %08lx, root %08lx", b.refer(2, kContent, 3), b.refer(1, kRoot, 2)); b.commit(); break;
        case 'm': printf(" move %08lx", b.number(2, kLeft, 30)), b.number(2, kTop, 30), b.commit(); break;
        case 'r': printf(" no root %08lx", b.refer(1, kRoot, 0)), b.commit(); break;
        case 'd': b.refer(1, kRoot, 2), b.commit(), printf(" root, and dropped %08lx", b.drop(1)), b.commit(); break;
        case 'O': printf(" open %08lx, root %08lx", b.open(1, name, kVisual, 0), b.refer(1, kRoot, 2)), b.commit(); break;
        }
        printf("\n");
    }
    SetEvent(done);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 3) return other(ULongToHandle(strtoul(argv[1], nullptr, 16)), ULongToHandle(strtoul(argv[2], nullptr, 16)), ULongToHandle(strtoul(argv[3], nullptr, 16)));
    start();
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 100, 100, 200, 200, nullptr, nullptr, nullptr, nullptr);
    g_window = w;
    see("the window alone");
    HANDLE target = nullptr, name = nullptr;
    service<BOOL(NTAPI*)(HWND, BOOL, HANDLE*)>("NtUserCreateDCompositionHwndTarget")(w, TRUE, &target);
    Channel a, b;
    a.open(1, target, kVisual, 0), a.visual(2), a.refer(1, kRoot, 2);
    printf("a visual for others: %08lx", a.shared_visual(3));
    printf(", its name: %08lx\n", a.name(3, &name));
    a.child(2, 3), a.number(3, kLeft, 40), a.number(3, kTop, 40), a.surface(4, surface(0, 1, 0));
    printf("content of its own: %08lx\n", a.refer(3, kContent, 4));
    a.commit();
    see("it alone");
    for (const DWORD type : {180u, 183u, 41u, 186u})
        for (const DWORD place : {0u, 1u, 2u, 3u}) {
            const LONG s = b.open(9, name, type, place);
            printf("opened as %lu, %lu: %08lx\n", type, place, s);
            if (!s) {
                printf("    again %08lx", b.open(10, name, type, place));
                printf(", in its own channel %08lx", a.open(11, name, type, place));
                printf(", dropped %08lx %08lx %08lx\n", b.drop(9), b.drop(10), a.drop(11));
                b.commit(), a.commit();
            }
        }
    see("after that");
    printf("opened: %08lx", b.open(1, name, kVisual, 0));
    b.visual(2), b.surface(3, surface(1, 0, 0));
    printf(", content %08lx", b.refer(2, kContent, 3));
    printf(", root %08lx\n", b.refer(1, kRoot, 2));
    b.commit();
    see("with a root of the other channel");
    b.number(2, kLeft, 30), b.number(2, kTop, 30), b.commit();
    see("that moves by 30");
    a.number(3, kLeft, 0), a.number(3, kTop, 0), a.commit();
    see("and the visual to the corner");
    a.visual(5), a.surface(6, surface(0, 0, 1)), a.refer(5, kContent, 6), a.number(5, kLeft, 60), a.number(5, kTop, 60);
    printf("a child for it here: %08lx\n", a.child(3, 5));
    a.commit();
    see("it has one, from 60 on");
    printf("numbers from there: left %08lx", b.number(1, kLeft, 20));
    printf(", content %08lx", b.refer(1, kContent, 3));
    b.visual(7), b.surface(8, surface(0, 0, 1)), b.refer(7, kContent, 8);
    printf(", a child %08lx\n", b.child(1, 7));
    b.commit();
    see("after that");
    printf("whole numbers:");
    for (const DWORD what : {3u, 8u, 9u, 10u, 14u, 20u, 27u, 37u, 38u, 52u, 53u}) printf(" %lu %08lx", what, (b.batch[0] = 11, b.batch[1] = 1, b.batch[2] = what, b.batch[3] = 0, b.batch[4] = b.batch[5] = 0, b.say(24)));
    printf("\nnumbers:");
    for (const DWORD what : {1u, 2u, 26u, 28u, 52u}) printf(" %lu %08lx", what, b.number(1, what, 0));
    printf("\nreferences:");
    for (const DWORD what : {4u, 6u, 7u, 11u, 52u}) printf(" %lu %08lx", what, b.refer(1, what, 0));
    b.refer(1, kRoot, 2);
    printf("\na clip %08lx, no children %08lx, a mark %08lx, a list %08lx\n", b.clip(1, 0, 0, 100, 100), b.words(23, 1, 0, 0, 0, 12), b.words(19, 1, 0x1234, 0), b.words(17, 1, 52, 0));
    printf("no root %08lx\n", b.refer(1, kRoot, 0));
    b.commit();
    see("without");
    b.refer(1, kRoot, 2), b.commit(), b.drop(1), b.commit();
    see("dropped with a root");
    printf("opened again %08lx\n", b.open(1, name, kVisual, 0));
    b.refer(1, kRoot, 2), b.commit();
    see("with a root");
    HANDLE more = nullptr;
    printf("its name once more %08lx", a.name(3, &more));
    printf(", opened by that %08lx\n", b.open(12, more, kVisual, 0));
    b.release();
    see("the other channel released");

    SECURITY_ATTRIBUTES all{sizeof all, nullptr, TRUE};
    HANDLE go = CreateEventW(&all, FALSE, FALSE, nullptr), done = CreateEventW(&all, FALSE, FALSE, nullptr), given = nullptr;
    printf("for the other program: %d\n", DuplicateHandle(GetCurrentProcess(), name, GetCurrentProcess(), &given, 0, TRUE, DUPLICATE_SAME_ACCESS));
    char self[MAX_PATH], line[MAX_PATH + 64];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    snprintf(line, sizeof line, "\"%s\" %lx %lx %lx", self, HandleToULong(given), HandleToULong(go), HandleToULong(done));
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(self, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return printf("no other program: %lu\n", GetLastError()), 1;
    for (const char* what : {"the other program has started", "it has opened it", "a root from there", "moved there by 30", "no root there", "a root, and dropped", "opened again", "it has ended"}) {
        if (WaitForSingleObject(done, 15000)) return printf("no answer\n"), 1;
        if (!strcmp(what, "it has ended")) WaitForSingleObject(pi.hProcess, 5000);
        printf("%s\n", what);
        SetEvent(go);
    }
    a.drop(3);
    printf("the visual is gone, opened by its name: %08lx", b.open(1, name, kVisual, 0));
    a.commit();
    printf(", after the commit: %08lx\n", b.open(1, name, kVisual, 0));
    b.release(), b.commit();
    a.shared_visual(20), a.child(2, 20);
    printf("before it has a name: content %08lx, a child %08lx", a.refer(20, kContent, 6), a.child(20, 5));
    printf(", no content %08lx, no child %08lx", a.refer(20, kContent, 0), a.words(23, 20, 5, 0, 0, 12));
    printf(", a root %08lx\n", a.refer(20, kRoot, 5));
    a.shared_visual(21), a.child(2, 21), a.refer(21, kContent, 6), a.child(21, 5), a.commit();
    see("one with content and a child");
    printf("a name for it %08lx", a.name(21, &name));
    printf(", opened %08lx\n", b.open(1, name, kVisual, 0));
    b.visual(2), b.surface(3, surface(1, 0, 0)), b.refer(2, kContent, 3), b.refer(1, kRoot, 2), b.commit(), a.commit();
    see("and a root from the other channel");
    a.shared_visual(22), a.child(2, 22), a.commit();
    printf("a name for an empty one %08lx", a.name(22, &name));
    printf(", content %08lx, a child %08lx, a root %08lx, a clip %08lx, left %08lx\n", a.refer(22, kContent, 6), a.child(22, 5), a.refer(22, kRoot, 5), a.clip(22, 0, 0, 50, 50), a.number(22, kLeft, 1));
    printf("a name before others can open it: %08lx\n", a.name(2, &more));
    for (const DWORD type : {41u, 183u, 186u}) {
        printf("type %lu: made %08lx", type, a.shared_visual(30 + type, type));
        printf(", a name %08lx, opened as", a.name(30 + type, &more));
        for (const DWORD as : {41u, 180u, 183u, 186u}) {
            const LONG s = b.open(50, more, as, 0);
            printf(" %08lx", s);
            if (!s) b.drop(50), b.commit();
        }
        printf("\n");
    }
    a.destroy(), b.destroy();
    DestroyWindow(w);
}
