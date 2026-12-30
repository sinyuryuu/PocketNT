// Opens the package of the test "msi" as a double click does, in the program that is registered for it, and waits for that.
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

int main() {
    SHELLEXECUTEINFOW e{};
    e.cbSize = sizeof e;
    e.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    e.lpFile = L"C:\\t\\sample.msi";
    e.lpParameters = L"/qn";
    DWORD code = 0;
    if (!ShellExecuteExW(&e) || !e.hProcess) return printf("not opened: %lu\n", GetLastError()), 1;
    WaitForSingleObject(e.hProcess, INFINITE);
    GetExitCodeProcess(e.hProcess, &code);
    printf("opened by a program: %lx\n", code);
}
