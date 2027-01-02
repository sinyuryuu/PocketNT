// Buffers that a program releases after a shader has read them, and that never flushes or shows anything: only reading a result makes the
// driver submit. Their memory has to come back all the same.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
// perflib.h: what counters are asked for, and how the answers come.
struct Identifier { GUID set; ULONG status, size, counter, instance, index, reserved; WCHAR name[4]; };
struct Answers { ULONG size, count; LONGLONG times[3]; SYSTEMTIME when; };
struct Answer { ULONG status, type, size, reserved; };
extern "C" ULONG WINAPI PerfOpenQueryHandle(LPCWSTR, HANDLE*);
extern "C" ULONG WINAPI PerfAddCounters(HANDLE, Identifier*, DWORD);
extern "C" ULONG WINAPI PerfQueryCounterData(HANDLE, void*, DWORD, DWORD*);
static HANDLE query;
static ULONG ask() {
    static const GUID process_memory = {0xF802502B, 0x77B4, 0x4713, {0x81, 0xB3, 0x3B, 0xE0, 0x57, 0x59, 0xDA, 0x5D}};
    if (ULONG e = PerfOpenQueryHandle(nullptr, &query)) return e;
    for (ULONG id : {1, 2}) {  // the GPU's own memory, and what it shares
        Identifier i{process_memory, 0, sizeof i, id, ~0u, 0, 0, L"*"};
        if (ULONG e = PerfAddCounters(query, &i, sizeof i)) return e;
        if (i.status) return i.status;
    }
    return 0;
}
static unsigned megabytes() {  // of this process, on all adapters
    wchar_t mine[32];
    swprintf(mine, 32, L"pid_%u_", unsigned(GetCurrentProcessId()));
    DWORD size = 0;
    PerfQueryCounterData(query, nullptr, 0, &size);
    std::vector<char> room(size + 4096);
    if (PerfQueryCounterData(query, room.data(), DWORD(room.size()), &size)) return 0;
    unsigned long long sum = 0;
    const char* at = room.data() + sizeof(Answers);
    for (ULONG n = reinterpret_cast<Answers*>(room.data())->count; n--; at += reinterpret_cast<const Answer*>(at)->size) {
        auto* a = reinterpret_cast<const Answer*>(at);
        if (a->status || a->type != 4) continue;  // PERF_MULTIPLE_INSTANCES
        const char* x = at + sizeof *a;
        ULONG instances = reinterpret_cast<const ULONG*>(x)[1];
        for (x += 8; instances--;) {
            const bool ours = wcsstr(reinterpret_cast<const wchar_t*>(x + 8), mine);
            x += *reinterpret_cast<const ULONG*>(x);
            if (ours) sum += *reinterpret_cast<const ULONGLONG*>(x + 8);
            x += reinterpret_cast<const ULONG*>(x)[1];
        }
    }
    return unsigned(sum >> 20);
}
static const char shader[] = "Buffer<uint> from : register(t0); RWByteAddressBuffer to : register(u0);"
                             "[numthreads(1,1,1)] void main() { to.Store(0, from[0] + from[500000]); }";
int main(int argc, char**) {
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    HRESULT h = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    if (FAILED(h)) return printf("device %lx\n", h), 1;
    if (ULONG e = ask()) return printf("counters %lu\n", e), 1;
    ID3DBlob* code;
    if (FAILED(h = D3DCompile(shader, sizeof shader - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, nullptr))) return printf("shader %lx\n", h), 1;
    ID3D11ComputeShader* cs;
    d->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &cs);
    c->CSSetShader(cs, nullptr, 0);
    ID3D11Buffer *to, *back;
    D3D11_BUFFER_DESC b{16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    d->CreateBuffer(&b, nullptr, &to);
    b = {16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0}, d->CreateBuffer(&b, nullptr, &back);
    D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
    u.Format = DXGI_FORMAT_R32_TYPELESS, u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, u.Buffer.NumElements = 4, u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ID3D11UnorderedAccessView* uav;
    d->CreateUnorderedAccessView(to, &u, &uav);
    c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);

    const UINT count = 1 << 19;  // 2 MB
    std::vector<UINT> data(count);
    int wrong = 0;
    unsigned at_start = 0;
    for (UINT i = 1; i <= 400; ++i) {
        data[0] = i, data[500000] = i * 1000;
        D3D11_SUBRESOURCE_DATA s{data.data(), 0, 0};
        b = {count * 4, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
        ID3D11Buffer* from;
        if (FAILED(h = d->CreateBuffer(&b, &s, &from))) return printf("buffer %u: %lx\n", i, h), 1;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = DXGI_FORMAT_R32_UINT, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = count;
        ID3D11ShaderResourceView* view;
        d->CreateShaderResourceView(from, &v, &view);
        c->CSSetShaderResources(0, 1, &view);
        view->Release(), from->Release();  // the next one in its place is the end of it
        c->Dispatch(1, 1, 1), c->CopyResource(back, to);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(h = c->Map(back, 0, D3D11_MAP_READ, 0, &m))) return printf("map %u: %lx\n", i, h), 1;
        wrong += *static_cast<UINT*>(m.pData) != i * 1001;
        c->Unmap(back, 0);
        if (i == 50) at_start = megabytes();
    }
    const unsigned at_end = megabytes();
    if (argc > 1) printf("%u MB after 50, %u after 400\n", at_start, at_end);
    printf("memory of 400 buffers: %s\n", at_end <= at_start + 200 ? "comes back" : "stays");
    printf("results: %s\n", wrong ? "wrong" : "right");
}
