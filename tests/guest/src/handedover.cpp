// What is signaled goes at once to who waits for it, also when that is a thread of another process (handover.cpp is about those of one).
// Else who signals something and then asks for it itself gets it back, and the other process waits on.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

enum { Semaphore, Event, Mutex, Turns, Killed, Times = 100 };
static HANDLE ready, taken, again, asked;
static volatile LONG* shared;  // [0]: how many got it, [1]...: who, [8]: waits in vain

static HANDLE object(int kind) {
    if (kind == Event) return CreateEventW(nullptr, FALSE, FALSE, L"PocketNT handed over: event");
    if (kind == Mutex) return CreateMutexW(nullptr, FALSE, L"PocketNT handed over: mutex");
    wchar_t name[64];
    wsprintfW(name, L"PocketNT handed over: %d", kind);
    return CreateSemaphoreW(nullptr, 0, 100, name);
}

static void signal(int kind, HANDLE o) {
    if (kind == Event) SetEvent(o);
    else if (kind == Mutex) ReleaseMutex(o);
    else ReleaseSemaphore(o, 1, nullptr);
}

static HANDLE process(int kind, int me) {
    wchar_t path[MAX_PATH], line[MAX_PATH + 32];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wsprintfW(line, L"\"%ls\" %d %d", path, kind, me);
    STARTUPINFOW s = {};
    s.cb = sizeof s;
    PROCESS_INFORMATION p = {};
    CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p);
    return p.hProcess;
}

static int child(int kind, int me) {
    HANDLE o = object(kind);
    if (kind == Turns || kind == Killed) {
        SetEvent(ready);
        if (WaitForSingleObject(o, 10000) == WAIT_OBJECT_0) shared[InterlockedIncrement(&shared[0])] = me;
        return 0;
    }
    for (int i = 0; i < Times; ++i) {
        WaitForSingleObject(again, 10000);
        SetEvent(ready);
        if (WaitForSingleObject(o, 5000) != WAIT_OBJECT_0) InterlockedIncrement(&shared[8]);
        WaitForSingleObject(asked, 10000);  // a mutex that is free again by then goes to who asks
        if (kind == Mutex) ReleaseMutex(o);
        SetEvent(taken);
    }
    return 0;
}

int main(int n, char** v) {
    ready = CreateEventW(nullptr, FALSE, FALSE, L"PocketNT handed over: ready");
    taken = CreateEventW(nullptr, FALSE, FALSE, L"PocketNT handed over: taken");
    again = CreateEventW(nullptr, FALSE, FALSE, L"PocketNT handed over: again");
    asked = CreateEventW(nullptr, FALSE, FALSE, L"PocketNT handed over: asked");
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, L"PocketNT handed over: map");
    shared = static_cast<volatile LONG*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (n > 2) return child(atoi(v[1]), atoi(v[2]));

    const char* names[] = {"semaphore", "event", "mutex"};
    for (int kind : {0, 1, 2}) {
        HANDLE o = object(kind), p = process(kind, 0);
        int back = 0;
        for (int i = 0; i < Times; ++i) {
            if (kind == Mutex) WaitForSingleObject(o, INFINITE);
            SetEvent(again);
            WaitForSingleObject(ready, 10000);
            Sleep(10);  // now it waits
            signal(kind, o);
            if (WaitForSingleObject(o, 0) == WAIT_OBJECT_0) ++back, signal(kind, o);
            SetEvent(asked);
            WaitForSingleObject(taken, 10000);
        }
        WaitForSingleObject(p, 10000);
        printf("%s: %d times back to who signaled it, %ld waits in vain\n", names[kind], back, shared[8]);
        fflush(stdout);
    }

    HANDLE turns = object(Turns), three[3];
    for (int i = 0; i < 3; ++i) three[i] = process(Turns, i + 1), WaitForSingleObject(ready, 10000), Sleep(100);
    for (int i = 0; i < 3; ++i) signal(Turns, turns), Sleep(50);
    WaitForMultipleObjects(3, three, TRUE, 15000);
    printf("three processes, one after the other: %ld %ld %ld\n", shared[1], shared[2], shared[3]);

    HANDLE left = object(Killed), p = process(Killed, 0);
    WaitForSingleObject(ready, 10000), Sleep(100);
    TerminateProcess(p, 0);
    WaitForSingleObject(p, 10000), Sleep(1500);
    signal(Killed, left);
    printf("nothing goes to who was ended while it waited: %d\n", WaitForSingleObject(left, 0) == WAIT_OBJECT_0);
}
