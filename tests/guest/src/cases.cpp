// Names in another case, with letters of several alphabets: of files, also when they are renamed, in the registry, and as programs
// compare them.
#include <windows.h>

#include <cstdio>

#define DIR L"C:\\t\\cases\\"

static bool make(const wchar_t *path, DWORD how = CREATE_ALWAYS) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, how, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
static const char *there(const wchar_t *path) { return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? "not there" : "there"; }
static int count(const wchar_t *mask, wchar_t *name = nullptr) {
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(mask, &d);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (d.cFileName[0] == L'.') continue;
        ++n;
        if (name) lstrcpyW(name, d.cFileName);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return n;
}

static void rename(const char *what, const wchar_t *from, const wchar_t *to, DWORD how = 0) {
    wchar_t name[MAX_PATH] = L"";
    const bool ok = MoveFileExW(from, to, how);
    const int n = count(to, name);
    printf("%s renamed: %d, %d of it, %s\n", what, ok, n, !lstrcmpW(name, to + lstrlenW(DIR)) ? "as asked" : "as before");
}

static void registry() {
    const wchar_t *base = L"Software\\PocketNT test of cases";
    HKEY all = nullptr, key = nullptr;
    DWORD made = 0, value = 1, size = sizeof value, values = 0;
    RegDeleteTreeW(HKEY_CURRENT_USER, base);
    RegCreateKeyExW(HKEY_CURRENT_USER, base, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &all, nullptr);
    RegCreateKeyExW(all, L"\u017C\u00F3\u0142\u0107", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr);
    RegCloseKey(key);
    RegCreateKeyExW(all, L"\u017B\u00D3\u0141\u0106", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, &made);
    printf("key in another case: %s\n", made == REG_OPENED_EXISTING_KEY ? "the same" : "another one");
    RegSetValueExW(key, L"\u0142\u0105ka", 0, REG_DWORD, reinterpret_cast<BYTE *>(&value), sizeof value);
    value = 2;
    RegSetValueExW(key, L"\u0141\u0104KA", 0, REG_DWORD, reinterpret_cast<BYTE *>(&value), sizeof value);
    RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    value = 0;
    RegQueryValueExW(key, L"\u0142\u0105ka", nullptr, nullptr, reinterpret_cast<BYTE *>(&value), &size);
    printf("values: %lu, which is %lu\n", values, value);
    RegCloseKey(key);
    RegCloseKey(all);
    RegDeleteTreeW(HKEY_CURRENT_USER, base);
}

// As Windows' own programs do it, with the table that ntdll has: File Explorer shows a renamed file twice where these are two names.
static void letters() {
    const wchar_t small[] = L"\u017C\u00F3\u0142\u0107 gr\u00FC\u00DFe \u043F\u0440\u0438\u0432\u0435\u0442", large[] = L"\u017B\u00D3\u0141\u0106 GR\u00DC\u00DFE \u041F\u0420\u0418\u0412\u0415\u0422";
    wchar_t up[32], down[32];
    CharUpperW(lstrcpyW(up, small));
    CharLowerW(lstrcpyW(down, large));
    printf("in capitals: %s, in small letters: %s\n", !lstrcmpW(up, large) ? "right" : "wrong", !lstrcmpW(down, small) ? "right" : "wrong");
    printf("compared: %s\n", CompareStringOrdinal(small, -1, large, -1, TRUE) == CSTR_EQUAL ? "the same" : "different");
}

int main() {
    // A run that was ended may have left some.
    const wchar_t *files[] = {DIR L"\u017C\u00F3\u0142\u0107.txt", DIR L"GR\u00DC\u00DFE.TXT", DIR L"\u041F\u0420\u0418\u0412\u0415\u0422.TXT", DIR L"report.txt", DIR L"new.txt"};
    for (const wchar_t *f : files) DeleteFileW(f);
    RemoveDirectoryW(DIR L"\u0142\u0105ka");
    CreateDirectoryW(DIR, nullptr);
    make(DIR L"\u017C\u00F3\u0142\u0107.txt");
    make(DIR L"gr\u00FC\u00DFe.txt");
    make(DIR L"\u043F\u0440\u0438\u0432\u0435\u0442.txt");
    printf("Polish: %s\n", there(DIR L"\u017B\u00D3\u0141\u0106.TXT"));
    printf("German: %s\n", there(DIR L"GR\u00DC\u00DFE.TXT"));
    printf("Russian: %s\n", there(DIR L"\u041F\u0420\u0418\u0412\u0415\u0422.TXT"));
    printf("without the accents: %s\n", there(DIR L"zolc.txt"));
    printf("SS for a sharp s: %s\n", there(DIR L"GR\u00DCSSE.TXT"));
    printf("by a mask: %d\n", count(DIR L"\u017B\u00D3*"));
    printf("made as new: %d\n", make(DIR L"\u017B\u00D3\u0141\u0106.TXT", CREATE_NEW));
    printf("written again: %d\n", make(DIR L"\u017B\u00D3\u0141\u0106.TXT"));
    printf("files: %d\n", count(DIR L"*"));
    rename("Polish", DIR L"\u017C\u00F3\u0142\u0107.txt", DIR L"\u017B\u00D3\u0141\u0106.TXT");
    make(DIR L"report.txt");
    rename("English", DIR L"report.txt", DIR L"REPORT.TXT");
    CreateDirectoryW(DIR L"\u0142\u0105ka", nullptr);
    rename("directory", DIR L"\u0142\u0105ka", DIR L"\u0141\u0104KA");
    make(DIR L"new.txt");
    rename("replacement", DIR L"new.txt", DIR L"Report.txt", MOVEFILE_REPLACE_EXISTING);
    printf("onto another file: %d\n", MoveFileW(DIR L"REPORT.TXT", DIR L"\u017C\u00F3\u0142\u0107.txt"));
    RemoveDirectoryW(DIR L"\u0142\u0105ka");
    for (const wchar_t *f : files) DeleteFileW(f);
    printf("empty again: %d\n", RemoveDirectoryW(DIR) != 0);
    registry();
    letters();
}
