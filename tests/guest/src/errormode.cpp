// What a program says of failures it expects: SetErrorMode, who inherits it, and whether NtRaiseHardError then still tells the user.
#include <stdio.h>
#include <windows.h>

extern "C" LONG NTAPI NtRaiseHardError(LONG, ULONG, ULONG, ULONG_PTR *, ULONG, ULONG *);

static void show(const char *when) {
    ULONG_PTR none[1] = {0};
    ULONG answer = 99;
    NtRaiseHardError(0xC000007B, 1, 0, none, 1, &answer);
    printf("%s: mode %x, thread %lx, %s\n", when, GetErrorMode(), GetThreadErrorMode(), answer ? "told" : "not told");
    fflush(stdout);
}

static void child(const char *name, DWORD flags) {
    char line[MAX_PATH + 40], file[MAX_PATH];
    GetModuleFileNameA(nullptr, file, MAX_PATH);
    sprintf(line, "\"%s\" \"%s\"", file, name);
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, flags, nullptr, nullptr, &si, &pi)) return void(printf("no child: %lu\n", GetLastError()));
    WaitForSingleObject(pi.hProcess, INFINITE);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "first")) return show(argv[1]), 0;
    if (argc == 1) return child("first", CREATE_DEFAULT_ERROR_MODE), 0;
    show("at the start");
    printf("before: %x\n", SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX));
    show("set");
    child("child", 0);
    child("child with the default", CREATE_DEFAULT_ERROR_MODE);
    printf("before: %x\n", SetErrorMode(0));
    show("set back");
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
    show("only this thread");
    child("its child", 0);
}
