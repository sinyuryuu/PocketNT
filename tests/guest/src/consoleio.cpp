// What is between the fields of a request to the console is nobody's: Windows' own libraries leave there what was on the stack.
#include <windows.h>
#include <winternl.h>
#include <stdio.h>

#include <initializer_list>

struct Buffer {  // the same for 32-bit programs
    ULONG size, gap;
    ULONG64 at;
    Buffer(ULONG n, ULONG g, void* p) : size(n), gap(g), at(reinterpret_cast<ULONG_PTR>(p)) {}
};
struct Request { ULONG64 client; ULONG in, out; Buffer b[3]; };

int main() {
    auto control = (NTSTATUS(NTAPI*)(HANDLE, HANDLE, void*, void*, IO_STATUS_BLOCK*, ULONG, void*, ULONG, void*, ULONG))GetProcAddress(GetModuleHandleA("ntdll"), "NtDeviceIoControlFile");
    auto open = (NTSTATUS(NTAPI*)(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*, IO_STATUS_BLOCK*, ULONG, ULONG))GetProcAddress(GetModuleHandleA("ntdll"), "NtOpenFile");
    wchar_t name[] = L"\\Device\\ConDrv\\Output";
    UNICODE_STRING u = {sizeof name - 2, sizeof name, name};
    OBJECT_ATTRIBUTES a = {};
    a.Length = sizeof a, a.ObjectName = &u;
    IO_STATUS_BLOCK io = {};
    HANDLE h = nullptr;
    printf("open: %08lx\n", open(&h, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &a, &io, 3, FILE_SYNCHRONOUS_IO_NONALERT));
    for (ULONG gap : {0x0ul, 0xDul, 0xFFFFFFFFul}) {
        struct { ULONG api, size; ULONG bytes; ULONG unicode; } m = {0x01000006, 8, 0, 0};  // WriteConsole
        char text[] = "written\r\n";
        Request r = {0, 2, 1, {{sizeof m, gap, &m}, {sizeof text - 1, gap, text}, {8, gap, &m.bytes}}};
        const NTSTATUS s = control(h, nullptr, nullptr, nullptr, &io, 0x500016, &r, sizeof r, nullptr, 0);
        printf("%lx between: %08lx, %lu bytes\n", gap, s, m.bytes);
        fflush(stdout);
    }
}
