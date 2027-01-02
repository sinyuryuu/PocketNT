// What drivers say of themselves through WMI, asked for as the WMI service does: a kind of data that no driver has is not found.
// The service takes "file not found" for an answer and then reads what nobody wrote, so the device has to be there.
#include <windows.h>
#include <stdio.h>

using Open = ULONG(WINAPI*)(const GUID*, ULONG, HANDLE*);
using Close = ULONG(WINAPI*)(HANDLE);

int main() {
    const DWORD ways[] = {0, GENERIC_READ, GENERIC_READ | GENERIC_WRITE};
    for (DWORD access : ways) {
        HANDLE d = CreateFileW(L"\\\\.\\WMIDataDevice", access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        printf("the device, access %08lx: %lu\n", access, d == INVALID_HANDLE_VALUE ? GetLastError() : 0);
        if (d != INVALID_HANDLE_VALUE) CloseHandle(d);
    }
    HMODULE m = LoadLibraryW(L"wmiclnt.dll");
    auto open = reinterpret_cast<Open>(GetProcAddress(m, "WmiOpenBlock"));
    auto close = reinterpret_cast<Close>(GetProcAddress(m, "WmiCloseBlock"));
    const GUID nobody = {0x1b2e5a77, 0x6d3c, 0x4f10, {0x9a, 0x01, 0x52, 0x3b, 0x77, 0xc4, 0x0e, 0x19}};
    const ULONG rights[] = {1, 2};  // to ask, to set. To be told of events works on Windows before any driver has them; here it does not yet.
    for (ULONG access : rights) {
        HANDLE h = nullptr;
        const ULONG r = open(&nobody, access, &h);
        printf("nobody's data, access %lu: %lu, a handle %d\n", access, r, h != nullptr);
        if (!r) close(h);
    }
}
