// A DLL that can be at one address only, the one that linkers give by default, is loaded there: no other has taken the place.
#include <windows.h>
#include <stdio.h>
#include <vector>

int main() {
    LoadLibraryW(L"shell32.dll"), LoadLibraryW(L"gdiplus.dll"), LoadLibraryW(L"crypt32.dll");  // what programs have
    HANDLE f = CreateFileW(L"C:\\Windows\\System32\\version.dll", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    std::vector<BYTE> d(GetFileSize(f, nullptr));
    DWORD n = 0;
    if (!ReadFile(f, d.data(), DWORD(d.size()), &n, nullptr)) return puts("cannot be read"), 1;
    CloseHandle(f);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(d.data() + reinterpret_cast<IMAGE_DOS_HEADER*>(d.data())->e_lfanew);
    nt->FileHeader.Characteristics |= IMAGE_FILE_RELOCS_STRIPPED;
    nt->OptionalHeader.DllCharacteristics &= ~(IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | 0x4000);  // nor calls checked by CFG
    auto at = [&](DWORD rva) {
        auto* s = IMAGE_FIRST_SECTION(nt);
        while (rva - s->VirtualAddress >= s->SizeOfRawData) ++s;
        return d.data() + s->PointerToRawData + (rva - s->VirtualAddress);
    };
    // Moved to where linkers put a DLL if nobody says otherwise.
    const ULONG_PTR wants = sizeof(void*) == 4 ? 0x10000000 : ULONG_PTR(0x180000000), by = wants - nt->OptionalHeader.ImageBase;
    auto& relocations = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (DWORD done = 0; done < relocations.Size;) {
        auto* b = reinterpret_cast<IMAGE_BASE_RELOCATION*>(at(relocations.VirtualAddress + done));
        for (DWORD i = 0; i < (b->SizeOfBlock - sizeof *b) / 2; ++i)
            if (WORD e = reinterpret_cast<WORD*>(b + 1)[i]; e >> 12) *reinterpret_cast<ULONG_PTR*>(at(b->VirtualAddress + (e & 0xFFF))) += by;
        done += b->SizeOfBlock;
    }
    relocations = {};
    nt->OptionalHeader.ImageBase = wants;
    WCHAR to[MAX_PATH];
    GetTempPathW(MAX_PATH, to), lstrcatW(to, L"pntfixed.dll");
    f = CreateFileW(to, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    WriteFile(f, d.data(), DWORD(d.size()), &n, nullptr), CloseHandle(f);
    HMODULE m = LoadLibraryW(to);
    if (!m) printf("not loaded: %lu, wants %p\n", GetLastError(), reinterpret_cast<void*>(wants));
    else printf("where it wants: %s\n", reinterpret_cast<ULONG_PTR>(m) == wants ? "yes" : "no");
    if (auto size = reinterpret_cast<DWORD(WINAPI*)(LPCWSTR, DWORD*)>(GetProcAddress(m, "GetFileVersionInfoSizeW")))
        printf("works: %s\n", size(L"C:\\Windows\\System32\\kernel32.dll", &n) ? "yes" : "no");
    if (m) FreeLibrary(m);
    DeleteFileW(to);
}
