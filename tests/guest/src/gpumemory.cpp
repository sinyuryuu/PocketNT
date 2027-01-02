// The graphics memory a program took for a while goes back to the system: many pictures for a few frames, then little work for some
// seconds. What the process has of it is asked of the performance counters, as Task Manager does.
#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>
#include <cstdio>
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
int main(int argc, char**) {
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    HRESULT h = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    if (FAILED(h)) return printf("device %lx\n", h), 1;
    if (ULONG e = ask()) return printf("counters %lu\n", e), 1;
    const UINT side = 1024;
    D3D11_TEXTURE2D_DESC t{side, side, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0};
    ID3D11Texture2D *from, *to, *back;
    if (FAILED(h = d->CreateTexture2D(&t, nullptr, &from))) return printf("texture %lx\n", h), 1;
    t.Usage = D3D11_USAGE_DEFAULT, t.CPUAccessFlags = 0, d->CreateTexture2D(&t, nullptr, &to);
    t.Usage = D3D11_USAGE_STAGING, t.BindFlags = 0, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d->CreateTexture2D(&t, nullptr, &back);
    int wrong = 0;
    auto frame = [&](int pictures, unsigned color) {
        D3D11_MAPPED_SUBRESOURCE m;
        for (int i = 0; i < pictures; ++i) {
            if (FAILED(c->Map(from, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { ++wrong; return; }
            for (UINT y = 0; y < side; ++y)
                for (UINT x = 0; x < side; ++x) reinterpret_cast<unsigned*>(static_cast<char*>(m.pData) + y * m.RowPitch)[x] = color + i;
            c->Unmap(from, 0), c->CopyResource(to, from);
        }
        c->CopyResource(back, to);
        if (FAILED(c->Map(back, 0, D3D11_MAP_READ, 0, &m))) { ++wrong; return; }
        for (UINT y = 0; y < side; y += 31)
            if (reinterpret_cast<unsigned*>(static_cast<char*>(m.pData) + y * m.RowPitch)[y] != color + pictures - 1) { ++wrong; break; }
        c->Unmap(back, 0);
    };
    unsigned most = 0;
    for (int i = 0; i < 5; ++i) {
        frame(100, 0xFF000000 + i * 256);
        const unsigned now = megabytes();
        if (now > most) most = now;
    }
    for (int i = 0; i < 80; ++i) frame(1, 0xFF800000 + i), Sleep(100);
    const unsigned rest = megabytes();
    for (int i = 0; i < 3; ++i) frame(100, 0xFF400000 + i * 256);  // and once more
    if (argc > 1) printf("%u MB at most, %u later, %u when busy again\n", most, rest, megabytes());
    // Without a GPU the processor draws, in memory of the program's own.
    IDXGIDevice* dxgi;
    IDXGIAdapter* adapter;
    DXGI_ADAPTER_DESC about{};
    if (SUCCEEDED(d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) adapter->GetDesc(&about);
    const bool gpu = about.VendorId != 0x1414;
    printf("busy: %s\n", !gpu || most >= 100 ? "much" : "little");
    printf("at rest: %s\n", !gpu || rest * 2 <= most ? "most of it is back" : "it stays");
    printf("pictures: %s\n", wrong ? "wrong" : "right");
}
