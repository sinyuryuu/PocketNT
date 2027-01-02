// Services that do not run until somebody looks for their interface: who looks waits for it, and then it is there.
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>

#include <cstdio>

template <class F>
static F function(const wchar_t* library, const char* name) {
    HMODULE m = LoadLibraryW(library);
    F f = m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
    if (!f) std::printf("%s is not there\n", name);
    return f;
}

// As a program does that was built with the description of the interface.
static void look(const char* who, const char* wanted) {
    struct {
        unsigned length;
        RPC_SYNTAX_IDENTIFIER id, transfer;
        void* dispatch;
        unsigned protocols;
        void* endpoints;
        ULONG_PTR reserved;
        const void* info;
        unsigned flags;
    } client{};
    client.length = sizeof client;
    UuidFromStringA(reinterpret_cast<RPC_CSTR>(const_cast<char*>(wanted)), &client.id.SyntaxGUID);
    client.id.SyntaxVersion = {1, 0};
    client.transfer = {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}};
    RPC_BINDING_HANDLE there;
    RpcBindingFromStringBindingA(reinterpret_cast<RPC_CSTR>(const_cast<char*>("ncalrpc:")), &there);
    std::printf("%s: %ld\n", who, static_cast<long>(RpcEpResolveBinding(there, &client)));
    RpcBindingFree(&there);
}

int main() {
    const ULONGLONG start = GetTickCount64();
    look("who asks for more rights", "201ef99a-7fa0-444c-9399-19ba84f12a1a");  // Appinfo
    look("licenses of apps", "a4b8d482-80ce-40d6-934d-b22a01a44fe7");          // LicenseManager
    look("what apps may use", "10d20e7a-2530-494a-ac01-b8dd04480ad2");         // camsvc
    look("an interface that nobody has", "5b1f0d3e-6c57-4e0b-9a43-3f7f0c6a2e11");

    if (auto f = function<HRESULT(WINAPI*)(ULONG, void**, SIZE_T*)>(L"winbio.dll", "WinBioEnumBiometricUnits")) {
        void* units = nullptr;
        SIZE_T count = 0;
        std::printf("fingerprint readers: %08lx\n", static_cast<unsigned long>(f(8, &units, &count)));
    }
    if (auto f = function<DWORD(WINAPI*)(DWORD, const wchar_t*, void*, const GUID*, void**)>(L"userenv.dll", "GetAppliedGPOListW")) {
        const GUID registry = {0x35378EAC, 0x683F, 0x11D2, {0xA8, 0x9A, 0x00, 0xC0, 0x4F, 0xBB, 0xCF, 0xA2}};
        void* list = nullptr;
        std::printf("policies: %lu\n", f(1, nullptr, nullptr, &registry, &list));  // GPO_LIST_FLAG_MACHINE
    }
    std::printf("soon: %d\n", GetTickCount64() - start < 8000);
}
