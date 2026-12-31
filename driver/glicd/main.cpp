// What opengl32.dll asks of a driver: pixel formats, contexts, and the way to the window.
#include "gl.hpp"

#include <d3dcompiler.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace gl {

void say(const char* f, ...) {
    char b[512];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    OutputDebugStringA(b);
}

static DWORD slot = TLS_OUT_OF_INDEXES;
Context* current() { return static_cast<Context*>(TlsGetValue(slot)); }

// ---- Direct3D ------------------------------------------------------------------------------

Com<ID3DBlob> compile(const std::string& text, const char* entry, const char* kind, std::string* errors) {
    Com<ID3DBlob> code, said;
    if (FAILED(D3DCompile(text.data(), text.size(), nullptr, nullptr, nullptr, entry, kind, *kind == 'g' ? D3DCOMPILE_AVOID_FLOW_CONTROL : 0, 0, code.put(), said.put()))) {
        *errors = said ? static_cast<const char*>(said->GetBufferPointer()) : "does not compile";
        code.reset();
    }
    return code;
}

static bool start(Device& d) {
    const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT r = E_FAIL;
    for (D3D_DRIVER_TYPE kind : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        r = D3D11CreateDevice(nullptr, kind, nullptr, 0, want, 2, D3D11_SDK_VERSION, d.device.put(), nullptr, d.context.put());
        if (SUCCEEDED(r)) break;
    }
    if (FAILED(r)) return say("[pntgl] no Direct3D: %08lx", r), false;
    d.context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(d.context1.put()));
    Com<IDXGIDevice> dxgi;
    Com<IDXGIAdapter> adapter;
    if (FAILED(d.device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgi.put()))) || FAILED(dxgi->GetAdapter(adapter.put())) ||
        FAILED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(d.factory.put()))))
        return false;
    DXGI_ADAPTER_DESC about{};
    adapter->GetDesc(&about);
    char name[256] = "";
    WideCharToMultiByte(CP_UTF8, 0, about.Description, -1, name, sizeof name, nullptr, nullptr);
    d.name = name;

    static const char text[] =
        "float4 over_all(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }\n"
        "Texture2D<float4> picture : register(t0);\n"
        "float4 turned(float4 at : SV_Position) : SV_Target { uint w, h; picture.GetDimensions(w, h);\n"
        "  return float4(picture.Load(int3(at.x, h - 1 - int(at.y), 0)).rgb, 1); }\n"
        "cbuffer Place : register(b0) { float4 place; } SamplerState how : register(s0);\n"
        "float4 part(float4 at : SV_Position) : SV_Target { uint w, h; picture.GetDimensions(w, h);\n"
        "  return picture.SampleLevel(how, (at.xy * place.xy + place.zw) / float2(w, h), 0); }\n"
        "float part_of_depth(float4 at : SV_Position) : SV_Depth { return picture.Load(int3(at.xy * place.xy + place.zw, 0)).r; }\n"
        "Texture2DMS<float4> many : register(t0);\n"
        "float part_of_many(float4 at : SV_Position) : SV_Depth { return many.Load(int2(at.xy * place.xy + place.zw), 0).r; }\n";
    std::string errors;
    const Com<ID3DBlob> v = compile(text, "over_all", "vs_4_0", &errors), p = compile(text, "turned", "ps_4_0", &errors),
                         q = compile(text, "part", "ps_4_0", &errors), z = compile(text, "part_of_depth", "ps_4_0", &errors), m = compile(text, "part_of_many", "ps_4_1", &errors);
    return v && p && q && z && m && SUCCEEDED(d.device->CreatePixelShader(m->GetBufferPointer(), m->GetBufferSize(), nullptr, d.part_of_many.put())) && SUCCEEDED(d.device->CreatePixelShader(q->GetBufferPointer(), q->GetBufferSize(), nullptr, d.part.put())) &&
           SUCCEEDED(d.device->CreatePixelShader(z->GetBufferPointer(), z->GetBufferSize(), nullptr, d.part_of_depth.put())) && SUCCEEDED(d.device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, d.over_all.put())) &&
           SUCCEEDED(d.device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, d.turned.put()));
}

static Device the_device;
static bool works = false;
static BOOL WINAPI first(PINIT_ONCE, void*, void**) {
    InitializeCriticalSection(&the_device.lock);
    works = start(the_device);
    return TRUE;
}

Device* Device::get() {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, first, nullptr, nullptr);
    return works ? &the_device : nullptr;
}

// ---- windows -------------------------------------------------------------------------------

const Format formats[] = {{true, 24, 8}, {true, 0, 0}, {false, 24, 8}, {false, 0, 0}};
const int format_count = sizeof formats / sizeof *formats;

static SRWLOCK windows_lock = SRWLOCK_INIT;
static auto& windows = *new std::map<HWND, std::shared_ptr<Surface>>;  // never freed: when a process ends, it is too late for Direct3D

std::shared_ptr<Surface> surface_of(HWND window, bool make) {
    AcquireSRWLockExclusive(&windows_lock);
    for (auto i = windows.begin(); i != windows.end();) i = IsWindow(i->first) ? std::next(i) : windows.erase(i);
    std::shared_ptr<Surface> s;
    if (auto i = windows.find(window); i != windows.end()) s = i->second;
    else if (make && window) {
        s = windows[window] = std::make_shared<Surface>();
        s->window = window;
    }
    ReleaseSRWLockExclusive(&windows_lock);
    return s;
}

bool Surface::fit(Device& d) {
    RECT r{};
    GetClientRect(window, &r);
    const int w = r.right > 0 ? r.right : 1, h = r.bottom > 0 ? r.bottom : 1;
    if (color && w == width && h == height) return true;
    if (IsIconic(window) && color) return true;  // it comes back with the size it had
    d.context->OMSetRenderTargets(0, nullptr, nullptr);
    forget(d);
    target.reset(), view.reset(), depth_view.reset(), depth_seen.reset(), color.reset(), depth.reset();
    width = w, height = h;
    D3D11_TEXTURE2D_DESC t{};
    t.Width = w, t.Height = h, t.MipLevels = t.ArraySize = 1, t.SampleDesc.Count = 1;
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(d.device->CreateTexture2D(&t, nullptr, color.put())) || FAILED(d.device->CreateRenderTargetView(color.get(), nullptr, target.put())) ||
        FAILED(d.device->CreateShaderResourceView(color.get(), nullptr, view.put())))
        return false;
    if (format > 0 && formats[format - 1].depth) {
        t.Format = DXGI_FORMAT_R24G8_TYPELESS;
        t.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        D3D11_DEPTH_STENCIL_VIEW_DESC z{DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_DSV_DIMENSION_TEXTURE2D};
        D3D11_SHADER_RESOURCE_VIEW_DESC v{DXGI_FORMAT_R24_UNORM_X8_TYPELESS, D3D11_SRV_DIMENSION_TEXTURE2D};
        v.Texture2D.MipLevels = 1;
        if (FAILED(d.device->CreateTexture2D(&t, nullptr, depth.put())) || FAILED(d.device->CreateDepthStencilView(depth.get(), &z, depth_view.put())) ||
            FAILED(d.device->CreateShaderResourceView(depth.get(), &v, depth_seen.put())))
            return false;
    }
    if (chain) return SUCCEEDED(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0));
    DXGI_SWAP_CHAIN_DESC c{};
    c.BufferDesc.Width = w, c.BufferDesc.Height = h, c.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    c.SampleDesc.Count = 1, c.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, c.BufferCount = 1;
    c.OutputWindow = window, c.Windowed = TRUE;
    if (FAILED(d.factory->CreateSwapChain(d.device.get(), &c, chain.put()))) return false;
    d.factory->MakeWindowAssociation(window, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
    return true;
}

void Surface::present(Device& d) {
    if (!chain || !view) return;
    Com<ID3D11Texture2D> back;
    Com<ID3D11RenderTargetView> to;
    if (FAILED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(back.put()))) ||
        FAILED(d.device->CreateRenderTargetView(back.get(), nullptr, to.put())))
        return;
    ID3D11DeviceContext& c = *d.context.get();
    c.ClearState();
    forget(d);
    ID3D11RenderTargetView* targets[] = {to.get()};
    ID3D11ShaderResourceView* views[] = {view.get()};
    const D3D11_VIEWPORT port{0, 0, float(width), float(height), 0, 1};
    c.OMSetRenderTargets(1, targets, nullptr);
    c.RSSetViewports(1, &port);
    c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c.VSSetShader(d.over_all.get(), nullptr, 0);
    c.PSSetShader(d.turned.get(), nullptr, 0);
    c.PSSetShaderResources(0, 1, views);
    c.Draw(3, 0);
    c.ClearState();
    chain->Present(interval, 0);
}

static bool swap(HDC dc) {
    Device* d = Device::get();
    const auto s = surface_of(WindowFromDC(dc), false);
    if (!d || !s) return false;
    Lock l(*d);
    if (s->format > 0 && formats[s->format - 1].twice) s->present(*d);
    return s->fit(*d);
}

// ---- functions -----------------------------------------------------------------------------

template <typename T>
static T none(const char* name) {
    say("[pntgl] gl%s is not there yet", name);
    if (Context* c = current()) c->fail(GL_INVALID_OPERATION);
    return T();
}
#define GL(n, r, name, p) static r APIENTRY none_##name p { return none<r>(#name); }
#include "table.inc"
#undef GL

static struct Table { int count; PROC f[336]; } table;

static void fill() {
    table.count = 336;
#define GL(n, r, name, p) { PROC f = find("gl" #name); table.f[n] = f ? f : reinterpret_cast<PROC>(none_##name); }
#include "table.inc"
#undef GL
}

}  // namespace gl

using namespace gl;
using DHGLRC = ULONG_PTR;  // a driver's own number for a context

static const char kWgl[] = "WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_ARB_pixel_format WGL_ARB_create_context "
                           "WGL_ARB_create_context_profile WGL_EXT_swap_control";

// What a new context is to be, for DrvCreateLayerContext: opengl32.dll makes the program's number for it, so it is asked for one.
struct Wish { int major, minor; bool core; };
static DWORD wish_slot = TLS_OUT_OF_INDEXES;
static HGLRC WINAPI create_context(HDC dc, HGLRC share, const int* what) {
    Wish w{1, 0, false};
    int profile = 1;  // core
    for (; what && *what; what += 2) switch (*what) {
        case 0x2091: w.major = what[1]; break;
        case 0x2092: w.minor = what[1]; break;
        case 0x9126: profile = what[1]; break;
        case 0x2093: case 0x2094: case 0x2097: case 0x31B3: case 0x8256: break;  // LAYER_PLANE, FLAGS and hints
        default: return SetLastError(ERROR_INVALID_PARAMETER), nullptr;
        }
    if (w.major > 3 || (w.major == 3 && w.minor > 3)) {
        say("[pntgl] OpenGL %d.%d is asked for and not there", w.major, w.minor);
        return SetLastError(0xC0070000 | 0x2095 /*ERROR_INVALID_VERSION_ARB*/), nullptr;
    }
    w.core = w.major == 3 && w.minor >= 2 && profile & 1;
    const HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    const auto make = reinterpret_cast<HGLRC(WINAPI*)(HDC)>(GetProcAddress(gl, "wglCreateContext"));
    const auto drop = reinterpret_cast<BOOL(WINAPI*)(HGLRC)>(GetProcAddress(gl, "wglDeleteContext"));
    const auto join = reinterpret_cast<BOOL(WINAPI*)(HGLRC, HGLRC)>(GetProcAddress(gl, "wglShareLists"));
    if (!make || !drop || !join) return nullptr;
    TlsSetValue(wish_slot, &w);
    HGLRC r = make(dc);
    TlsSetValue(wish_slot, nullptr);
    if (r && share && !join(share, r)) drop(r), r = nullptr;
    return r;
}

static const char* WINAPI extensions_arb(HDC) { return kWgl; }
static const char* WINAPI extensions_ext() { return kWgl; }
static BOOL WINAPI swap_interval(int n) {
    Context* c = current();
    if (!c || !c->surface || n < 0) return FALSE;
    c->surface->interval = n > 4 ? 4 : n;
    return TRUE;
}
static int WINAPI get_swap_interval() { return current() && current()->surface ? current()->surface->interval : 0; }

static int attribute(int format, int what) {
    const Format& f = formats[format - 1];
    switch (what) {
    case 0x2000: return format_count;            // NUMBER_PIXEL_FORMATS
    case 0x2001: case 0x2010: return 1;          // DRAW_TO_WINDOW, SUPPORT_OPENGL
    case 0x2003: return 0x2027;                  // ACCELERATION: FULL
    case 0x2007: return f.twice ? 0x2029 : 0x202A;  // SWAP_METHOD: COPY, UNDEFINED
    case 0x2011: return f.twice;                 // DOUBLE_BUFFER
    case 0x2013: return 0x202B;                  // PIXEL_TYPE: RGBA
    case 0x2014: return 32;                      // COLOR_BITS
    case 0x2015: case 0x2017: case 0x2019: case 0x201B: return 8;
    case 0x2018: return 8;                       // where green begins; red is at 0
    case 0x201A: return 16;
    case 0x201C: return 24;
    case 0x2022: return f.depth;
    case 0x2023: return f.stencil;
    default: return 0;
    }
}
static BOOL WINAPI format_numbers(HDC, int format, int, UINT n, const int* what, int* out) {
    if (!format && n == 1 && *what == 0x2000) return *out = format_count, TRUE;  // how many there are is asked of none
    if (format < 1 || format > format_count) return FALSE;
    for (UINT i = 0; i < n; ++i) out[i] = attribute(format, what[i]);
    return TRUE;
}
static BOOL WINAPI format_floats(HDC, int format, int, UINT n, const int* what, FLOAT* out) {
    if (format < 1 || format > format_count) return FALSE;
    for (UINT i = 0; i < n; ++i) out[i] = float(attribute(format, what[i]));
    return TRUE;
}
static BOOL WINAPI choose_format(HDC, const int* want, const FLOAT*, UINT room, int* out, UINT* count) {
    UINT n = 0;
    for (int f = 1; f <= format_count; ++f) {
        bool fits = true;
        for (const int* w = want; w && *w; w += 2) {
            const int has = attribute(f, w[0]);
            const bool least = w[0] >= 0x2014 && w[0] <= 0x2024 && w[0] != 0x2016 && w[0] != 0x2018 && w[0] != 0x201A && w[0] != 0x201C;
            if (w[0] == 0x2007 || w[0] == 0x202D) continue;  // SWAP_METHOD, DRAW_TO_PBUFFER: hints here
            if (least || w[0] == 0x2041 || w[0] == 0x2042 ? has < w[1] : has != w[1]) fits = false;
        }
        if (fits && n < room) out[n++] = f;
    }
    *count = n;
    return TRUE;
}

extern "C" {

BOOL WINAPI DrvValidateVersion(ULONG version) { return version == 1; }
void WINAPI DrvSetCallbackProcs(INT, PROC*) {}

LONG WINAPI DrvDescribePixelFormat(HDC, INT format, ULONG size, PIXELFORMATDESCRIPTOR* to) {
    if (!to) return format_count;
    if (format < 1 || format > format_count || size < sizeof *to) return 0;
    const Format& f = formats[format - 1];
    *to = {};
    to->nSize = sizeof *to;
    to->nVersion = 1;
    to->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | 0x8000 /*PFD_SUPPORT_COMPOSITION; without it no context is made*/ |
                  (f.twice ? PFD_DOUBLEBUFFER | PFD_SWAP_COPY : 0);
    to->cColorBits = 32;
    to->cRedBits = to->cGreenBits = to->cBlueBits = to->cAlphaBits = 8;
    to->cGreenShift = 8, to->cBlueShift = 16, to->cAlphaShift = 24;
    to->cDepthBits = f.depth, to->cStencilBits = f.stencil;
    return format_count;
}

BOOL WINAPI DrvSetPixelFormat(HDC dc, LONG format) {
    if (format < 1 || format > format_count) return FALSE;
    const auto s = surface_of(WindowFromDC(dc), true);
    if (!s || (s->format && s->format != format)) return FALSE;
    s->format = format;
    // GDI loads opengl32.dll for this call alone if the program has not done so yet, and with it goes what it knows of the window's format.
    HMODULE stays;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"opengl32.dll", &stays);
    return TRUE;
}

DHGLRC WINAPI DrvCreateLayerContext(HDC dc, INT layer) {
    const auto s = surface_of(WindowFromDC(dc), false);
    if (layer || !s || !s->format || !Device::get()) return 0;
    auto c = new Context;
    c->format = s->format;
    if (const Wish* w = static_cast<Wish*>(TlsGetValue(wish_slot))) c->core = w->core;
    return reinterpret_cast<DHGLRC>(c);
}
DHGLRC WINAPI DrvCreateContext(HDC dc) { return DrvCreateLayerContext(dc, 0); }
BOOL WINAPI DrvDeleteContext(DHGLRC h) {
    auto c = reinterpret_cast<Context*>(h);
    if (current() == c) TlsSetValue(slot, nullptr);
    if (Device* d = Device::get()) {
        Lock l(*d);
        if (d->last == c) d->last = nullptr;
    }
    delete c;
    return TRUE;
}

Table* WINAPI DrvSetContext(HDC dc, DHGLRC h, PROC) {
    auto c = reinterpret_cast<Context*>(h);
    Device* d = Device::get();
    const auto s = surface_of(WindowFromDC(dc), false);
    if (!c || !d || !s || s->format != c->format) return nullptr;
    Lock l(*d);
    if (!s->fit(*d)) return nullptr;
    c->dc = dc;
    c->surface = s;
    if (!c->placed) {
        c->viewport[2] = c->scissor[2] = s->width, c->viewport[3] = c->scissor[3] = s->height;
        c->placed = true;
    }
    TlsSetValue(slot, c);
    if (!table.count) fill();
    return &table;
}
BOOL WINAPI DrvReleaseContext(DHGLRC) {
    TlsSetValue(slot, nullptr);
    return TRUE;
}
BOOL WINAPI DrvShareLists(DHGLRC a, DHGLRC b) {
    if (!a || !b) return FALSE;
    reinterpret_cast<Context*>(b)->share = reinterpret_cast<Context*>(a)->share;
    return TRUE;
}
BOOL WINAPI DrvCopyContext(DHGLRC, DHGLRC, UINT) { return FALSE; }

BOOL WINAPI DrvSwapBuffers(HDC dc) { return swap(dc); }
BOOL WINAPI DrvSwapLayerBuffers(HDC dc, UINT planes) { return planes & 1 ? swap(dc) : TRUE; }

PROC WINAPI DrvGetProcAddress(LPCSTR name) {
    static const struct { const char* name; PROC f; } own[] = {
        {"wglGetExtensionsStringARB", PROC(extensions_arb)},   {"wglGetExtensionsStringEXT", PROC(extensions_ext)},
        {"wglSwapIntervalEXT", PROC(swap_interval)},           {"wglGetSwapIntervalEXT", PROC(get_swap_interval)},
        {"wglGetPixelFormatAttribivARB", PROC(format_numbers)}, {"wglGetPixelFormatAttribfvARB", PROC(format_floats)},
        {"wglChoosePixelFormatARB", PROC(choose_format)},      {"wglCreateContextAttribsARB", PROC(create_context)},
    };
    for (auto& o : own)
        if (!strcmp(o.name, name)) return o.f;
    if (PROC f = find(name)) return f;
    say("[pntgl] %s is asked for and not there", name);
    return nullptr;
}

BOOL WINAPI DrvDescribeLayerPlane(HDC, INT, INT, UINT, void*) { return FALSE; }
int WINAPI DrvSetLayerPaletteEntries(HDC, int, int, int, const COLORREF*) { return 0; }
int WINAPI DrvGetLayerPaletteEntries(HDC, int, int, int, COLORREF*) { return 0; }
BOOL WINAPI DrvRealizeLayerPalette(HDC, int, BOOL) { return FALSE; }

BOOL WINAPI DllMain(HINSTANCE, DWORD why, void*) {
    if (why == DLL_PROCESS_ATTACH) slot = TlsAlloc(), wish_slot = TlsAlloc();
    return slot != TLS_OUT_OF_INDEXES && wish_slot != TLS_OUT_OF_INDEXES;
}
}
