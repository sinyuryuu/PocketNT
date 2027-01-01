// A program adds font files for itself and takes them back: a font of Windows stays, another one goes when it was taken back as often
// as it was added. The folder of the fonts does so with each font for its picture, and Explorer had none of them left afterwards.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <vector>

static int CALLBACK count(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM n) {
    ++*reinterpret_cast<int*>(n);
    return 1;
}

static void state(const wchar_t* name, DWORD bytes) {
    HDC dc = GetDC(nullptr);
    LOGFONTW l{};
    l.lfHeight = -37;
    l.lfCharSet = DEFAULT_CHARSET;
    lstrcpyW(l.lfFaceName, name);
    int listed = 0;
    EnumFontFamiliesExW(dc, &l, count, reinterpret_cast<LPARAM>(&listed), 0);
    HFONT f = CreateFontIndirectW(&l);
    HGDIOBJ old = SelectObject(dc, f);
    const bool used = GetFontData(dc, 0, 0, nullptr, 0) == bytes;
    SelectObject(dc, old);
    DeleteObject(f);
    ReleaseDC(nullptr, dc);
    printf(" (%s, %s)", listed ? "listed" : "not listed", used ? "used" : "not used");
}

// "+1": added with FR_PRIVATE (1), FR_NOT_ENUM (2) or both (3); "-1": taken back with them.
static void run(const wchar_t* file, const wchar_t* name, DWORD bytes, const char* steps) {
    printf("  ");
    for (const char* s = steps; *s; s += 2) {
        const DWORD flags = static_cast<DWORD>(s[1] - '0') << 4;
        const int r = s[0] == '+' ? AddFontResourceExW(file, flags, nullptr) != 0 : RemoveFontResourceExW(file, flags, nullptr);
        printf(" %c%c: %s", s[0], s[1], r ? "yes" : "no");
        state(name, bytes);
    }
    printf("\n");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t windows[MAX_PATH], own[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    lstrcatW(windows, L"\\Fonts\\georgia.ttf");
    GetTempPathW(MAX_PATH, own);
    lstrcatW(own, L"pnt-qeorgia.ttf");
    DWORD n = 0;
    HANDLE f = CreateFileW(windows, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    std::vector<char> b(GetFileSize(f, nullptr));
    ReadFile(f, b.data(), static_cast<DWORD>(b.size()), &n, nullptr);
    CloseHandle(f);
    printf("one of Windows\n");
    for (const char* s : {"-1", "+1-1-1", "+3-3-3", "+1+1-1-1-1"}) run(windows, L"Georgia", n, s);
    // The same under a name that Windows does not have.
    for (size_t i = 0; i + 14 < b.size(); ++i) {
        if (!std::memcmp(&b[i], "\0G\0e\0o\0r\0g\0i\0a", 14)) b[i + 1] = 'Q';
        if (!std::memcmp(&b[i], "Georgia", 7)) b[i] = 'Q';
    }
    f = CreateFileW(own, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    WriteFile(f, b.data(), static_cast<DWORD>(b.size()), &n, nullptr);
    CloseHandle(f);
    printf("one of the program's\n");
    for (const char* s : {"-1", "+1-1-1", "+1+1-1-1-1", "+1-3-3-1", "+3-1-3", "+1+3-1-3", "+1+3-3-1", "+1-0-1", "+0-1-0-0", "+0+1-0-1"}) run(own, L"Qeorgia", n, s);
    printf("its file can be deleted: %s\n", DeleteFileW(own) ? "yes" : "no");
    return 0;
}
