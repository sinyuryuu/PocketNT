// Which names FindFirstFile finds for a mask, the DOS forms among them.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

static const wchar_t *const kNames[] = {L"tool.exe", L"tool", L"tool.exe.config", L"tool.tar.gz", L"a.b", L"ab", L"abc.txt", L"\u00e9t\u00e9.txt"};
static const wchar_t *const kMasks[] = {L"tool.exe.*", L"tool.exe", L"tool.*", L"tool*", L"*.", L"*.exe", L"*.gz", L"tool.*.gz", L"?.?",
                                        L"??", L"???.txt", L"a??.txt", L"???????.exe", L"TOOL.EXE.*", L"none.*", L"*.*"};

int main() {
    const std::wstring dir = L"C:\\t\\masks";
    CreateDirectoryW(dir.c_str(), nullptr);
    for (auto name : kNames) CloseHandle(CreateFileW((dir + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    for (auto mask : kMasks) {
        std::vector<std::wstring> found;
        WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileW((dir + L"\\" + mask).c_str(), &d);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) found.push_back(d.cFileName);
            } while (FindNextFileW(h, &d));
            FindClose(h);
        }
        std::sort(found.begin(), found.end());
        printf("%ls:", mask);
        for (auto &f : found) {
            printf(" ");
            for (wchar_t c : f) c < 128 ? printf("%c", c) : printf("<%x>", c);
        }
        printf("\n");
    }
    // A mask is no name: cmd's copy goes by this error.
    for (auto name : {L"*.txt", L"a?b", L"none", L"none\\*"}) {
        const DWORD there = GetFileAttributesW((dir + L"\\" + name).c_str());
        printf("%ls: %s, error %lu\n", name, there == INVALID_FILE_ATTRIBUTES ? "not a file" : "a file", GetLastError());
    }
    printf("copied: %d\n", _wsystem((L"copy /b " + dir + L"\\t*.exe " + dir + L"\\all >nul").c_str()) == 0 && DeleteFileW((dir + L"\\all").c_str()));
    for (auto name : kNames) DeleteFileW((dir + L"\\" + name).c_str());
    RemoveDirectoryW(dir.c_str());
}
