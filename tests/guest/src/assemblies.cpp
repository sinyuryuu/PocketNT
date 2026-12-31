// Installs a DLL as a shared assembly in two versions, as the installers of Visual C++ 2005 and 2008 do theirs, and
// loads it by its name alone: a program started then gets the newer one. Then removes both.
#include <windows.h>

#include <objbase.h>

#include <cstdio>
#include <cstring>

struct Item : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateStream(DWORD, LPCWSTR, DWORD, DWORD, IStream**, ULARGE_INTEGER*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Commit(DWORD, ULONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE AbortItem() = 0;
};
struct Cache : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE UninstallAssembly(DWORD, LPCWSTR, const void*, ULONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryAssemblyInfo(DWORD, LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateAssemblyCacheItem(DWORD, void*, Item**, LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateAssemblyScavenger(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE InstallAssembly(DWORD, LPCWSTR, const void*) = 0;
};

#if defined(__aarch64__)
#define CPU "arm64"
#elif defined(__x86_64__)
#define CPU "amd64"
#else
#define CPU "x86"
#endif

static char bytes[4 << 20];

static HRESULT add(Item* item, const wchar_t* name, DWORD format, const void* data, ULONG size) {
    IStream* s = nullptr;
    ULARGE_INTEGER most;
    most.QuadPart = size;
    HRESULT hr = item->CreateStream(0, name, format, 0, &s, &most);
    if (FAILED(hr)) return hr;
    ULONG wrote = 0;
    hr = s->Write(data, size, &wrote);
    if (SUCCEEDED(hr)) hr = s->Commit(0);
    s->Release();
    return hr;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) {
        HMODULE m = LoadLibraryA("pnttest.dll");
        char path[MAX_PATH] = "nowhere";
        if (m) GetModuleFileNameA(m, path, MAX_PATH);
        const char* in = strstr(path, "_1.0.");
        printf("%s: %s\n", argv[1], !m ? "not found" : in ? in : path);
        return 0;
    }
    auto child = [&](const char* when) {
        char line[MAX_PATH * 2];
        snprintf(line, sizeof(line), "\"%s\" \"%s\"", argv[0], when);
        STARTUPINFOA si{sizeof(si)};
        PROCESS_INFORMATION pi;
        if (!CreateProcessA(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    };
    HMODULE sxs = LoadLibraryA("sxs.dll");
    auto create = reinterpret_cast<HRESULT(WINAPI*)(Cache**, DWORD)>(reinterpret_cast<void*>(GetProcAddress(sxs, "CreateAssemblyCache")));
    Cache* cache = nullptr;
    if (!create || FAILED(create(&cache, 0))) return 1;
    char system[MAX_PATH];
    GetSystemDirectoryA(system, MAX_PATH);
    strcat(system, "\\version.dll");  // any DLL will do
    FILE* f = fopen(system, "rb");
    if (!f) return 1;
    const ULONG size = static_cast<ULONG>(fread(bytes, 1, sizeof(bytes), f));
    fclose(f);

    const char* versions[] = {"1.0.0.10", "1.0.0.9"};
    wchar_t names[2][200];
    child("before");
    for (int i = 0; i < 2; ++i) {
        swprintf(names[i], 200, L"PocketNT.Test,version=\"%hs\",publicKeyToken=\"0123456789abcdef\",processorArchitecture=\"" CPU "\",type=\"win32\"", versions[i]);
        char manifest[1000];
        snprintf(manifest, sizeof(manifest),
                 "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                 "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
                 "<assemblyIdentity type=\"win32\" name=\"PocketNT.Test\" version=\"%s\" processorArchitecture=\"" CPU "\" publicKeyToken=\"0123456789abcdef\"/>\r\n"
                 "<file name=\"pnttest.dll\"/>\r\n</assembly>\r\n", versions[i]);
        Item* item = nullptr;
        const bool absent = FAILED(cache->QueryAssemblyInfo(0, names[i], nullptr));
        HRESULT hr = cache->CreateAssemblyCacheItem(0, nullptr, &item, names[i]);
        if (SUCCEEDED(hr)) hr = add(item, L"test.manifest", 4, manifest, static_cast<ULONG>(strlen(manifest)));
        if (SUCCEEDED(hr)) hr = add(item, L"pnttest.dll", 2, bytes, size);
        ULONG what = 0;
        if (SUCCEEDED(hr)) hr = item->Commit(0, &what);
        if (item) item->Release();
        printf("%s: absent %d, installed %08lx %lu, there %d\n", versions[i], absent, hr, what, SUCCEEDED(cache->QueryAssemblyInfo(0, names[i], nullptr)));
    }
    child("with both");
    // The program may have a manifest of the assembly beside it, and not the DLL (as games do that somebody has copied files to).
    char beside[MAX_PATH];
    GetModuleFileNameA(nullptr, beside, MAX_PATH);
    strcpy(strrchr(beside, '\\') + 1, "PocketNT.Test.manifest");
    if (FILE* m = fopen(beside, "wb")) {
        fputs("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
              "<assemblyIdentity type=\"win32\" name=\"PocketNT.Test\" version=\"1.0.0.1\" processorArchitecture=\"" CPU "\" publicKeyToken=\"0123456789abcdef\"/>\r\n"
              "<file name=\"pnttest.dll\"/>\r\n</assembly>\r\n", m);
        fclose(m);
        child("with a manifest and no DLL beside");
        DeleteFileA(beside);
    }
    for (int i = 0; i < 2; ++i) {
        ULONG what = 0;
        const HRESULT hr = cache->UninstallAssembly(0, names[i], nullptr, &what);
        printf("%s: removed %08lx %lu, there %d\n", versions[i], hr, what, SUCCEEDED(cache->QueryAssemblyInfo(0, names[i], nullptr)));
        child(i ? "with none" : "with the older");
    }
    cache->Release();
    return 0;
}
