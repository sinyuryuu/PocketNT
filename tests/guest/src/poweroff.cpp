// Shuts Windows down after a test that needs the desktop: one that only ends is started again. Waits until cmd.exe has ended, as its exit code
// is the test's.
#include <windows.h>
#include <winternl.h>

extern "C" NTSTATUS NTAPI NtShutdownSystem(int action);

int main() {
    PROCESS_BASIC_INFORMATION me;
    NtQueryInformationProcess(GetCurrentProcess(), ProcessBasicInformation, &me, sizeof me, nullptr);
    if (HANDLE cmd = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(me.InheritedFromUniqueProcessId))) WaitForSingleObject(cmd, INFINITE);
    Sleep(500);
    return NtShutdownSystem(2);
}
