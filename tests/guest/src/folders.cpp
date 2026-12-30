// The folders every Windows has are there: a program that asks for one gets its path, without asking for it to be made.
#include <windows.h>
#include <shlobj.h>
#include <cstdio>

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
}
