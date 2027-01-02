#include <windows.h>
#include <winternl.h>
#include <cstdio>

int main() {
    struct Request { OBJECT_ATTRIBUTES *attributes; DWORD access, flags; HANDLE result; };
    static_assert(sizeof(Request) == 24);
    auto create = reinterpret_cast<NTSTATUS(WINAPI *)(Request *)>(
        GetProcAddress(LoadLibraryW(L"win32u.dll"), "NtGdiDdDDIDispMgrCreate"));
    if (!create) return 1;
    OBJECT_ATTRIBUTES attrs{};
    attrs.Length = sizeof(attrs);
    Request a{nullptr, SYNCHRONIZE, 0, nullptr}, b{&attrs, SYNCHRONIZE, 1, nullptr};
    bool pair = !create(&a) && !create(&b) && a.result && b.result && a.result != b.result;
    bool closed = pair && CloseHandle(a.result) && CloseHandle(b.result);
    Request bad{nullptr, 0, 2, INVALID_HANDLE_VALUE};
    bool flags = create(&bad) < 0 && bad.result == INVALID_HANDLE_VALUE;
    bool invalid = create(nullptr) < 0;
    std::printf("independent handles: %d\nclose: %d\nunsupported flags: %d\nnull request: %d\n",
                pair, closed, flags, invalid);
    return pair && closed && flags && invalid ? 0 : 2;
}
