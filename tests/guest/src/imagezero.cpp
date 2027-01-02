// A 32-bit DLL with ImageBase == 0 and no relocations still maps below 2 GB.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

static bool write_zero_base_dll(const char* path) {
    unsigned char buf[0x400]{};
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(buf);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;

    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(buf + dos->e_lfanew);
    static_assert(sizeof(IMAGE_NT_HEADERS32) == 0xF8);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
    nt->FileHeader.NumberOfSections = 1;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
    // Explicitly omit IMAGE_FILE_RELOCS_STRIPPED (0x0001) and DYNAMIC_BASE (0x40).
    nt->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE | IMAGE_FILE_DLL;

    auto& oh = nt->OptionalHeader;
    oh.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    oh.SizeOfCode = 0x200;
    oh.AddressOfEntryPoint = 0x1000;
    oh.BaseOfCode = 0x1000;
    oh.ImageBase = 0;
    oh.SectionAlignment = 0x1000;
    oh.FileAlignment = 0x200;
    oh.MajorOperatingSystemVersion = 4;
    oh.MajorSubsystemVersion = 4;
    oh.SizeOfImage = 0x2000;
    oh.SizeOfHeaders = 0x200;
    oh.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
    oh.DllCharacteristics = 0;
    oh.SizeOfStackReserve = 0x10000;
    oh.SizeOfStackCommit = 0x1000;
    oh.SizeOfHeapReserve = 0x10000;
    oh.SizeOfHeapCommit = 0x1000;
    oh.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    oh.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress = 0x1020;
    oh.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size = 0x60;

    auto* sec = reinterpret_cast<IMAGE_SECTION_HEADER*>(buf + dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32));
    std::memcpy(sec->Name, ".text", 5);
    sec->Misc.VirtualSize = 0x100;
    sec->VirtualAddress = 0x1000;
    sec->SizeOfRawData = 0x200;
    sec->PointerToRawData = 0x200;
    sec->Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;

    // 0x1000: DllMain -> mov eax, 1; ret 12
    const unsigned char dll_main[] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC2, 0x0C, 0x00};
    std::memcpy(buf + 0x200, dll_main, sizeof dll_main);

    // 0x1010: ping() -> mov eax, 42; ret
    const unsigned char ping_fn[] = {0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3};
    std::memcpy(buf + 0x210, ping_fn, sizeof ping_fn);

    // 0x1020: Export directory + tables (completely outside 0x1010 ping RVA)
    auto* exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(buf + 0x220);
    exp->Name = 0x105A;
    exp->Base = 1;
    exp->NumberOfFunctions = 1;
    exp->NumberOfNames = 1;
    exp->AddressOfFunctions = 0x1048;
    exp->AddressOfNames = 0x104C;
    exp->AddressOfNameOrdinals = 0x1050;
    const uint32_t fn_rva = 0x1010;
    const uint32_t name_rva = 0x1052;
    const uint16_t ord = 0;
    std::memcpy(buf + 0x248, &fn_rva, sizeof fn_rva);
    std::memcpy(buf + 0x24C, &name_rva, sizeof name_rva);
    std::memcpy(buf + 0x250, &ord, sizeof ord);
    std::memcpy(buf + 0x252, "ping", 5);
    std::memcpy(buf + 0x25A, "imagezero.dll", 14);

    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, buf, sizeof buf, &written, nullptr);
    CloseHandle(f);
    return ok && written == sizeof buf;
}

int main() {
    if (sizeof(void*) != 4) return 1;
    char dir[MAX_PATH], path[MAX_PATH + 32];
    const DWORD n = GetTempPathA(MAX_PATH, dir);
    if (!n || n >= MAX_PATH) return 2;
    std::snprintf(path, sizeof path, "%simagezero-%lu.dll", dir, GetCurrentProcessId());
    if (!write_zero_base_dll(path)) {
        DeleteFileA(path);
        return 3;
    }

    int rc = 0;
    HMODULE h = LoadLibraryA(path);
    const uintptr_t addr = reinterpret_cast<uintptr_t>(h);
    if (!h) {
        rc = 4;
    } else if (addr >= 0x80000000u || (addr & 0xFFFu) != 0) {
        rc = 5;
    } else {
        using PingFn = int(__cdecl*)();
        auto fn = reinterpret_cast<PingFn>(reinterpret_cast<void*>(GetProcAddress(h, "ping")));
        if (!fn || fn() != 42) rc = 6;
    }
    if (h) FreeLibrary(h);
    DeleteFileA(path);
    if (rc) return rc;

    std::puts("imagebase zero: mapped below 2GB and executed ok");
    return 0;
}
