// Classes of the Windows Runtime that nobody has registered: the manifest of the program, or of an assembly beside it, says which DLL
// has them. That is how a program brings the Windows App SDK (WinUI 3) itself. The program and the DLLs are copies of this one.
#include <windows.h>

#include <cstdio>
#include <cstring>

using String = struct HSTRING__*;

// The factory of every class here. It runs in a copy that was loaded as a DLL, and has no functions of others there.
struct Factory {
    void* const* calls;
};
static HRESULT WINAPI query(Factory* f, REFIID i, void** out) {
    const bool known = !i.Data1 || i.Data1 == 0x35 || i.Data1 == 0xAF86E2E0 || i.Data1 == 0x94EA2B94;  // IActivationFactory, IInspectable, IAgileObject
    *out = known ? f : nullptr;
    return known ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI count(Factory*) { return 1; }
static HRESULT WINAPI none(Factory*) { return E_NOTIMPL; }
static HRESULT WINAPI trust(Factory*, int* level) { return *level = 0, S_OK; }
static void* const g_calls[] = {(void*)query, (void*)count, (void*)count, (void*)none, (void*)none, (void*)trust, (void*)none};
static Factory g_factory{g_calls};
extern "C" __declspec(dllexport) HRESULT WINAPI DllGetActivationFactory(String, void** out) { return *out = &g_factory, S_OK; }

#ifdef __i386__
__asm__(".section .drectve,\"yn\"\n.ascii \" -export:DllGetActivationFactory=DllGetActivationFactory@8\"\n.text");  // its plain name, too
#endif

template <typename F>
static void find(F& f, const char* name) { f = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"combase.dll"), name))); }

static void look(const wchar_t* name) {
    ACTCTX_SECTION_KEYED_DATA k{};
    k.cbSize = sizeof k;
    if (FindActCtxSectionStringW(0, nullptr, 12 /* ACTIVATION_CONTEXT_SECTION_WINRT_ACTIVATABLE_CLASSES */, name, &k)) {
        auto d = static_cast<const DWORD*>(k.lpData);  // {size, flags, bytes of the DLL's name, where that is, threading model}
        printf("%ls: %lu bytes, %.*ls, model %lu", name, k.ulLength, int(d[2] / 2), reinterpret_cast<const wchar_t*>(static_cast<const char*>(k.lpSectionBase) + d[3]), d[4]);
    } else printf("%ls: error %lu", name, GetLastError());
    static HRESULT(WINAPI * make)(const wchar_t*, UINT32, String*);
    static HRESULT(WINAPI * get)(String, REFIID, void**);
    if (!make) find(make, "WindowsCreateString"), find(get, "RoGetActivationFactory");
    static const IID factory{0x00000035, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
    String s;
    make(name, lstrlenW(name), &s);
    void** f = nullptr;
    const HRESULT hr = get(s, factory, reinterpret_cast<void**>(&f));
    wchar_t path[MAX_PATH] = L"\\nobody";
    HMODULE m;
    if (f && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<wchar_t*>(**reinterpret_cast<void***>(f)), &m))
        GetModuleFileNameW(m, path, MAX_PATH);
    printf("; %08lx from %ls\n", hr, wcsrchr(path, L'\\') + 1);
}

static const wchar_t* const kFiles[] = {L"pntclassy.exe", L"pntown.dll", L"pntbeside.dll"};
static void write(const char* file, const char* name, const char* rest) {
    FILE* f = fopen(file, "wb");
    fprintf(f, "<assembly manifestVersion=\"1.0\" xmlns=\"urn:schemas-microsoft-com:asm.v1\" xmlns:w=\"urn:schemas-microsoft-com:winrt.v1\">"
               "<assemblyIdentity type=\"win32\" name=\"%s\" version=\"1.0.0.0\"/>%s</assembly>", name, rest);
    fclose(f);
}

int main(int n, char**) {
    if (n > 1) {
        HRESULT(WINAPI * start)(int);
        find(start, "RoInitialize");
        start(1);  // the multithreaded apartment
        static const wchar_t* const kNames[] = {L"Pnt.Both", L"Pnt.Multi", L"Pnt.Single", L"pnt.BOTH", L"Pnt.Beside", L"Pnt.Gone", L"Pnt.Nobody"};
        for (auto name : kNames) look(name);
        return 0;
    }
    wchar_t self[MAX_PATH], line[] = L"pntclassy.exe x";
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (auto name : kFiles) CopyFileW(self, name, FALSE);
    write("pntclassy.exe.manifest", "pntclassy",
          "<dependency><dependentAssembly><assemblyIdentity type=\"win32\" name=\"pntclasses\" version=\"1.0.0.0\"/></dependentAssembly></dependency>"
          "<file name=\"pntown.dll\"><w:activatableClass name=\"Pnt.Both\" threadingModel=\"both\"/>"
          "<w:activatableClass name=\"Pnt.Multi\" threadingModel=\"Mta\"/><w:activatableClass name=\"Pnt.Single\" threadingModel=\"STA\"/></file>"
          "<file name=\"pntgone.dll\"><w:activatableClass name=\"Pnt.Gone\" threadingModel=\"both\"/></file>");
    write("pntclasses.manifest", "pntclasses", "<file name=\"pntbeside.dll\"><w:activatableClass name=\"Pnt.Beside\" threadingModel=\"both\"/></file>");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(L"pntclassy.exe", line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) WaitForSingleObject(pi.hProcess, 30000);
    else printf("not started: %lu\n", GetLastError());
    for (auto name : kFiles) DeleteFileW(name);
    DeleteFileW(L"pntclassy.exe.manifest");
    DeleteFileW(L"pntclasses.manifest");
}
