// The folders every Windows has are there: a program that asks for one gets its path, without asking for it to be made.
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>

// "." and ".." are in every folder, also in an empty one, but not in a drive's first.
static void listed(const char* what, const wchar_t* pattern) {
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileW(pattern, &d);
    if (h == INVALID_HANDLE_VALUE) return void(printf("%s: error %lu\n", what, GetLastError()));
    int dots = 0, others = 0;
    do ++(wcscmp(d.cFileName, L".") && wcscmp(d.cFileName, L"..") ? others : dots);
    while (FindNextFileW(h, &d));
    FindClose(h);
    printf("%s: %d and %s\n", what, dots, others ? "others" : "nothing else");
}

int main() {
    const struct { int id; const char* name; } folders[] = {
        {CSIDL_PROGRAM_FILES, "programs"},          {CSIDL_PROGRAM_FILES_COMMON, "common files"},
        {CSIDL_COMMON_APPDATA, "data for all"},     {CSIDL_COMMON_DESKTOPDIRECTORY, "public desktop"},
        {CSIDL_COMMON_DOCUMENTS, "public documents"}, {CSIDL_COMMON_MUSIC, "public music"},
        {CSIDL_COMMON_PICTURES, "public pictures"}, {CSIDL_COMMON_VIDEO, "public videos"},
        {CSIDL_PERSONAL, "documents"},              {CSIDL_STARTUP, "startup"}};
    for (auto& f : folders) {
        wchar_t path[MAX_PATH] = L"";
        const HRESULT hr = SHGetFolderPathW(nullptr, f.id, nullptr, SHGFP_TYPE_CURRENT, path);
        if (FAILED(hr)) printf("%s: 0x%08lx\n", f.name, hr);
        else printf("%s: %s\n", f.name, GetFileAttributesW(path) & FILE_ATTRIBUTE_DIRECTORY ? "there" : "not a folder");
    }
    PWSTR downloads = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_PublicDownloads, 0, nullptr, &downloads);
    printf("public downloads: %s\n", SUCCEEDED(hr) ? "there" : "missing");
    CoTaskMemFree(downloads);
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"pnt-empty");
    CreateDirectoryW(path, nullptr);
    listed("an empty folder", (std::wstring(path) + L"\\*").c_str());
    RemoveDirectoryW(path);
    listed("C:", L"C:\\*");
    listed("Windows", L"C:\\Windows\\*");
}
