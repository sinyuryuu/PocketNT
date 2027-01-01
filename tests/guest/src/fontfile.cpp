// The file of a font (GetFontFileInfo, by which the folder of the fonts and DirectWrite find it): how much room Windows wants for the path,
// and what it does with less. A font in memory has no path.
#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>

struct Realization {
    DWORD size, flags, cache, instance, files;
    WORD face, simulations;
};
struct File {
    FILETIME written;
    ULARGE_INTEGER size;
    wchar_t path[MAX_PATH];
};

static char font[1 << 20];

int main() {
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    auto realization = reinterpret_cast<BOOL(WINAPI*)(HDC, Realization*)>(GetProcAddress(gdi, "GetFontRealizationInfo"));
    auto info = reinterpret_cast<BOOL(WINAPI*)(DWORD, DWORD, File*, SIZE_T, SIZE_T*)>(GetProcAddress(gdi, "GetFontFileInfo"));
    HDC dc = CreateCompatibleDC(nullptr);

    // Marlett by another name.
    HANDLE f = CreateFileW(L"C:\\Windows\\Fonts\\marlett.ttf", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD size = 0, added = 0;
    ReadFile(f, font, sizeof font, &size, nullptr);
    CloseHandle(f);
    for (DWORD i = 0; i + 14 < size; ++i)
        if (!memcmp(font + i, "\0M\0a\0r\0l\0e\0t\0t", 14)) font[i + 13] = 'x';
    AddFontMemResourceEx(font, size, nullptr, &added);
    printf("added from memory: %lu\n", added);

    for (const wchar_t* name : {L"Arial", L"Marletx"}) {
        SelectObject(dc, CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, name));
        wchar_t got[LF_FACESIZE];
        GetTextFaceW(dc, LF_FACESIZE, got);
        Realization r{sizeof r, 0, 0, 0, 0, 0, 0};
        static File file;
        SIZE_T room = 0, asked = 0;
        realization(dc, &r);
        const BOOL ok = info(r.instance, 0, &file, sizeof file, &room);
        const SIZE_T own = offsetof(File, path) + (wcslen(file.path) + 1) * sizeof(wchar_t);
        printf("%ls: %d, file %s, %d bytes more than it takes\n", got, ok,
               !*file.path ? "without a path" : GetFileAttributesW(file.path) != INVALID_FILE_ATTRIBUTES ? "is there" : "is not there", static_cast<int>(room - own));
        SetLastError(0);
        const BOOL less = info(r.instance, 0, &file, room - 1, &asked);
        printf("  one byte less: %d, error %lu, asks for %s\n", less, GetLastError(), asked == room ? "the same" : "another size");
    }
    return 0;
}
