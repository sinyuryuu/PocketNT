// A thread or a process ends, and a mutex is still its own: who waits for it gets it, and is told so once. Without that they wait for ever.
#include <windows.h>

#include <cstdio>

static HANDLE mutex, got;

static DWORD WINAPI owner(void*) {
    WaitForSingleObject(mutex, INFINITE);
    SetEvent(got);
    Sleep(200);
    return 0;
}

static HANDLE own() {
    HANDLE t = CreateThread(nullptr, 0, owner, nullptr, 0, nullptr);
    WaitForSingleObject(got, 5000);
    return t;
}

static void look(const char* what, bool later) {
    HANDLE t = own();
    if (later) WaitForSingleObject(t, 5000), Sleep(50);
    DWORD first = WaitForSingleObject(mutex, 5000), again = WaitForSingleObject(mutex, 0);
    ReleaseMutex(mutex), ReleaseMutex(mutex);
    HANDLE two[2] = {CreateEventW(nullptr, TRUE, FALSE, nullptr), mutex};
    own();
    DWORD one = WaitForMultipleObjects(2, two, FALSE, 5000);
    ReleaseMutex(mutex);
    SetEvent(two[0]);
    own();
    DWORD both = WaitForMultipleObjects(2, two, TRUE, 5000);
    BOOL mine = ReleaseMutex(mutex);
    printf("%s, %s: %lx, again %lx, one of two %lx, both %lx, released %d\n", what, later ? "after its thread" : "while its thread ends", first, again, one,
           both, mine);
    fflush(stdout);
}

static void process(const wchar_t* how) {
    wchar_t path[MAX_PATH], line[MAX_PATH + 16];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wsprintfW(line, L"\"%ls\" %ls", path, how);
    STARTUPINFOW s = {};
    s.cb = sizeof s;
    PROCESS_INFORMATION p = {};
    CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p);
    WaitForSingleObject(got, 10000);
    printf("a process %s: %lx\n", *how == L'e' ? "ends" : "is ended", WaitForSingleObject(mutex, 10000));
    fflush(stdout);
    ReleaseMutex(mutex);
}

int main(int n, char** v) {
    got = CreateEventW(nullptr, FALSE, FALSE, L"PocketNT abandoned: got");
    if (n > 1) {
        mutex = CreateMutexW(nullptr, FALSE, L"PocketNT abandoned");
        WaitForSingleObject(mutex, INFINITE);
        SetEvent(got);
        Sleep(200);
        if (*v[1] == 'k') TerminateProcess(GetCurrentProcess(), 1);
        return 0;
    }
    mutex = CreateMutexW(nullptr, FALSE, nullptr);
    look("no name", false), look("no name", true);
    mutex = CreateMutexW(nullptr, FALSE, L"PocketNT abandoned");
    look("a name", false), look("a name", true);
    process(L"e"), process(L"k");
}
