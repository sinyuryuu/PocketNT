// A program that is not one of .NET starts .NET Framework itself, as UltraViewer's and many setups do.
#include <windows.h>
#include <unknwn.h>

#include <cstdio>

// The parts of .NET's interfaces for hosts that are used here; the headers of zig do not have them.
struct ICLRMetaHost : IUnknown {
    virtual HRESULT WINAPI GetRuntime(const wchar_t* version, REFIID, void**) = 0;
};
struct ICLRRuntimeInfo : IUnknown {
    virtual HRESULT WINAPI GetVersionString(wchar_t*, DWORD*) = 0;
    virtual HRESULT WINAPI GetRuntimeDirectory(wchar_t*, DWORD*) = 0;
    virtual HRESULT WINAPI IsLoaded(HANDLE, BOOL*) = 0;
    virtual HRESULT WINAPI LoadErrorString(UINT, wchar_t*, DWORD*, LONG) = 0;
    virtual HRESULT WINAPI LoadLibrary_(const wchar_t*, HMODULE*) = 0;
    virtual HRESULT WINAPI GetProcAddress_(const char*, void**) = 0;
    virtual HRESULT WINAPI GetInterface(REFCLSID, REFIID, void**) = 0;
    virtual HRESULT WINAPI IsLoadable(BOOL*) = 0;
};
struct ICLRRuntimeHost : IUnknown {
    virtual HRESULT WINAPI Start() = 0;
    virtual HRESULT WINAPI Stop() = 0;
    virtual HRESULT WINAPI SetHostControl(void*) = 0;
    virtual HRESULT WINAPI GetCLRControl(void**) = 0;
    virtual HRESULT WINAPI UnloadAppDomain(DWORD, BOOL) = 0;
    virtual HRESULT WINAPI ExecuteInAppDomain(DWORD, void*, void*) = 0;
    virtual HRESULT WINAPI GetCurrentAppDomainId(DWORD*) = 0;
};

static const CLSID kMetaHost = {0x9280188d, 0x0e8e, 0x4867, {0xb3, 0x0c, 0x7f, 0xa8, 0x38, 0x84, 0xe8, 0xde}};
static const IID kIMetaHost = {0xD332DB9E, 0xB9B3, 0x4125, {0x82, 0x07, 0xA1, 0x48, 0x84, 0xF5, 0x32, 0x16}};
static const IID kIRuntimeInfo = {0xBD39D1D2, 0xBA2F, 0x486a, {0x89, 0xB0, 0xB4, 0xB0, 0xCB, 0x46, 0x68, 0x91}};
static const CLSID kRuntimeHost = {0x90F1A06E, 0x7712, 0x4762, {0x86, 0xB5, 0x7A, 0x5E, 0xBA, 0x6B, 0xDB, 0x02}};
static const IID kIRuntimeHost = {0x90F1A06C, 0x7712, 0x4762, {0x86, 0xB5, 0x7A, 0x5E, 0xBA, 0x6B, 0xDB, 0x02}};

int main() {
    auto create = reinterpret_cast<HRESULT(WINAPI*)(REFCLSID, REFIID, void**)>(GetProcAddress(LoadLibraryW(L"mscoree.dll"), "CLRCreateInstance"));
    if (!create) return printf("no mscoree\n"), 1;
    ICLRMetaHost* meta = nullptr;
    printf("host: %08lx\n", create(kMetaHost, kIMetaHost, reinterpret_cast<void**>(&meta)));
    if (!meta) return 1;
    ICLRRuntimeInfo* info = nullptr;
    printf("version 4: %08lx\n", meta->GetRuntime(L"v4.0.30319", kIRuntimeInfo, reinterpret_cast<void**>(&info)));
    if (!info) return 1;
    BOOL may = FALSE;
    HRESULT hr = info->IsLoadable(&may);
    printf("loadable: %08lx, %d\n", hr, may);
    ICLRRuntimeHost* host = nullptr;
    printf("runtime: %08lx\n", info->GetInterface(kRuntimeHost, kIRuntimeHost, reinterpret_cast<void**>(&host)));
    if (!host) return 1;
    printf("started: %08lx\n", host->Start());
    DWORD id = 99;
    hr = host->GetCurrentAppDomainId(&id);
    printf("domain: %08lx, %lu\n", hr, id);
}
