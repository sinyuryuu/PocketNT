// Files opened only for what is in them, as installers do for icons: also those for another processor, and several times at
// once. The handle has to be one that this program can use, so for a 32-bit program an address that fits in 32 bits.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>

// A DLL with a resource, and with code if there is an entry point.
static void make(const wchar_t* file, WORD machine, bool code) {
    static BYTE b[0x600];
    memset(b, 0, sizeof b);
    const auto put = [&](size_t at, auto v) { memcpy(b + at, &v, sizeof v); };
    const bool wide = machine != IMAGE_FILE_MACHINE_I386;
    const WORD optional = wide ? sizeof(IMAGE_OPTIONAL_HEADER64) : sizeof(IMAGE_OPTIONAL_HEADER32);
    put(0, WORD{0x5A4D}), put(0x3C, DWORD{0x80}), put(0x80, DWORD{0x4550});
    put(0x84, machine), put(0x86, WORD{2}), put(0x94, optional), put(0x96, WORD(wide ? 0x2022 : 0x2102));
    const auto fill = [&](auto* o, WORD magic) {
        o->Magic = magic;
        o->SizeOfCode = code ? 0x200 : 0, o->AddressOfEntryPoint = code ? 0x1000 : 0;
        o->ImageBase = 0x10000000, o->SectionAlignment = 0x1000, o->FileAlignment = 0x200;
        o->MajorOperatingSystemVersion = o->MajorSubsystemVersion = 6;
        o->SizeOfImage = 0x3000, o->SizeOfHeaders = 0x200;
        o->Subsystem = IMAGE_SUBSYSTEM_WINDOWS_GUI;
        o->DllCharacteristics = IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | IMAGE_DLLCHARACTERISTICS_NX_COMPAT;
        o->NumberOfRvaAndSizes = 16;
        o->DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE] = {0x2000, 0x60};
    };
    if (wide) fill(reinterpret_cast<IMAGE_OPTIONAL_HEADER64*>(b + 0x98), 0x20B);
    else fill(reinterpret_cast<IMAGE_OPTIONAL_HEADER32*>(b + 0x98), 0x10B);
    auto* sec = reinterpret_cast<IMAGE_SECTION_HEADER*>(b + 0x98 + optional);
    memcpy(sec[0].Name, code ? ".text" : ".data", 5);
    memcpy(sec[1].Name, ".rsrc", 5);
    for (DWORD i = 0; i < 2; ++i) {
        sec[i].Misc.VirtualSize = 0x100, sec[i].SizeOfRawData = 0x200;
        sec[i].VirtualAddress = 0x1000 * (i + 1), sec[i].PointerToRawData = 0x200 * (i + 1);
        sec[i].Characteristics = IMAGE_SCN_MEM_READ | (i || !code ? IMAGE_SCN_CNT_INITIALIZED_DATA : IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE);
    }
    // RT_RCDATA, number 1, any language: "good".
    const size_t r = 0x400;
    put(r + 14, WORD{1}), put(r + 16, DWORD{10}), put(r + 20, DWORD{0x80000018});
    put(r + 0x18 + 14, WORD{1}), put(r + 0x18 + 16, DWORD{1}), put(r + 0x18 + 20, DWORD{0x80000030});
    put(r + 0x30 + 14, WORD{1}), put(r + 0x30 + 20, DWORD{0x48});
    put(r + 0x48, DWORD{0x2058}), put(r + 0x4C, DWORD{4});
    memcpy(b + r + 0x58, "good", 4);
    HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(f, b, sizeof b, &n, nullptr);
    CloseHandle(f);
}

int main() {
    for (const wchar_t* file : {L"C:\\Windows\\System32\\notepad.exe", L"C:\\Windows\\SysWOW64\\cmd.exe"}) {
        for (DWORD how : {LOAD_LIBRARY_AS_DATAFILE, LOAD_LIBRARY_AS_IMAGE_RESOURCE, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE}) {
            HMODULE m[3];
            int good = 0, freed = 0;
            for (HMODULE& h : m) {
                h = LoadLibraryExW(file, nullptr, how);
                // The lowest bits say how it was opened.
                const char* at = reinterpret_cast<const char*>(reinterpret_cast<ULONG_PTR>(h) & ~ULONG_PTR{0xFFFF});
                good += h && at[0] == 'M' && at[1] == 'Z' && FindResourceW(h, MAKEINTRESOURCEW(1), reinterpret_cast<LPCWSTR>(RT_VERSION));
            }
            for (HMODULE h : m) freed += h && FreeLibrary(h);
            printf("%ls, 0x%lx: %d opened, %d closed\n", wcsrchr(file, L'\\') + 1, how, good, freed);
        }
    }
    // As a DLL like any other: one for another processor can be loaded if it has no code. A 32-bit program refuses 64-bit ones itself.
    SetErrorMode(SEM_FAILCRITICALERRORS);
    int good = 0, refused = 0;
    const BYTE* self = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const WORD own = *reinterpret_cast<const WORD*>(self + *reinterpret_cast<const LONG*>(self + 0x3C) + 4);
    USHORT process = 0, native = 0;
    IsWow64Process2(GetCurrentProcess(), &process, &native);
    for (WORD machine : {WORD{IMAGE_FILE_MACHINE_I386}, WORD{IMAGE_FILE_MACHINE_AMD64}, WORD{0xAA64}}) {
        if (machine == own) continue;
        for (bool code : {false, true}) {
            const wchar_t* file = code ? L"C:\\Windows\\Temp\\rescode.dll" : L"C:\\Windows\\Temp\\resonly.dll";
            make(file, machine, code);
            if (code) {  // mapped only: the loader would report it to the user. 32-bit programs have the computer's images too, Windows' own.
                HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr);
                refused += map ? own == IMAGE_FILE_MACHINE_I386 && machine == native : GetLastError() == ERROR_BAD_EXE_FORMAT;
                if (map) CloseHandle(map);
                CloseHandle(f);
                DeleteFileW(file);
                continue;
            }
            HMODULE m = LoadLibraryW(file);
            const DWORD error = m ? 0 : GetLastError();
            HRSRC r = m ? FindResourceW(m, MAKEINTRESOURCEW(1), reinterpret_cast<LPCWSTR>(RT_RCDATA)) : nullptr;
            const bool there = r && !memcmp(LockResource(LoadResource(m, r)), "good", 4);
            good += there;
            if (own == IMAGE_FILE_MACHINE_I386) good += !there && error == ERROR_BAD_EXE_FORMAT;
            else if (!there) printf("%x for %x: error %lu\n", machine, own, error);
            if (m) FreeLibrary(m);
            DeleteFileW(file);
        }
    }
    printf("for another processor: %d as expected, %d with code refused\n", good, refused);
    // Of icons of the same size the one with as many colours as the screen, wherever it is in the list.
    BYTE list[6 + 14 * 3] = {0, 0, 1, 0, 3, 0};
    int right = 0;
    for (int first = 0; first < 3; first++) {
        for (int i = 0; i < 3; i++) {
            BYTE* e = list + 6 + 14 * i;
            const WORD bits[] = {4, 8, 32}, b = bits[(first + i) % 3];
            e[0] = e[1] = 32, e[4] = 1;
            memcpy(e + 6, &b, 2), memcpy(e + 12, &b, 2);
        }
        right += LookupIconIdFromDirectoryEx(list, TRUE, 32, 32, LR_DEFAULTCOLOR) == 32;
    }
    printf("icons: %d of 3 with all colours\n", right);
}

