// What one WriteFile writes to a pipe of bytes is there for one ReadFile, however long it is: who reads a length first and then
// the rest, as the installers made with WiX do, must not get a part.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static const DWORD kSizes[] = {20, 3000, 67530, 200000, 700000};
static const int kRounds = 60;
static bool g_late;  // overlapped

static BOOL transfer(HANDLE p, bool write, void* data, DWORD size, DWORD* done) {
    OVERLAPPED o{};
    if (g_late) o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED* by = g_late ? &o : nullptr;
    BOOL ok = write ? WriteFile(p, data, size, done, by) : ReadFile(p, data, size, done, by);
    if (!ok && g_late && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(p, &o, done, TRUE);
    if (o.hEvent) CloseHandle(o.hEvent);
    return ok;
}

static void write_all(HANDLE p) {
    char* data = static_cast<char*>(malloc(800000));
    for (int i = 0; i < kRounds; ++i)
        for (DWORD size : kSizes) {
            DWORD head[2] = {7, size}, n;
            memcpy(data, head, 8);
            memset(data + 8, i, size);
            transfer(p, true, data, size + 8, &n);
        }
}

// Reads all; how many of the long parts came short.
static void read_all(HANDLE p, const char* who) {
    char* data = static_cast<char*>(malloc(800000));
    int good = 0, cut = 0;
    for (int i = 0; i < kRounds; ++i)
        for (DWORD size : kSizes) {
            DWORD head[2] = {}, n = 0;
            if (!transfer(p, false, head, 8, &n) || n != 8 || head[1] != size) {
                printf("%s: round %d, %lu bytes: a head of %lu bytes says %lu\n", who, i, size, n, head[1]);
                return;
            }
            transfer(p, false, data, size, &n);
            n == size && data[0] == static_cast<char>(i) && data[size - 1] == static_cast<char>(i) ? ++good : ++cut;
            for (DWORD more; n < size; n += more)
                if (!transfer(p, false, data, size - n, &more)) return;
        }
    printf("%s: %d whole, %d cut\n", who, good, cut);
}

int main(int argc, char** argv) {
    const char* name = "\\\\.\\pipe\\pocketnt whole";
    if (argc > 1) {
        g_late = argv[1][0] == 'l';
        HANDLE p = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, g_late ? FILE_FLAG_OVERLAPPED : 0, nullptr);
        read_all(p, g_late ? "client, overlapped" : "client");
        fflush(stdout);
        write_all(p);
        return 0;
    }
    for (bool late : {false, true}) {
        g_late = late;
        HANDLE p = CreateNamedPipeA(name, PIPE_ACCESS_DUPLEX | (late ? FILE_FLAG_OVERLAPPED : 0), 0, 1, 65536, 65536, 0, nullptr);
        char self[MAX_PATH], line[MAX_PATH + 20];
        GetModuleFileNameA(nullptr, self, MAX_PATH);
        snprintf(line, sizeof line, "\"%s\" %s", self, late ? "late" : "now");
        STARTUPINFOA si{sizeof si};
        PROCESS_INFORMATION pi{};
        CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        OVERLAPPED o{};
        o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ConnectNamedPipe(p, late ? &o : nullptr) && GetLastError() == ERROR_IO_PENDING) WaitForSingleObject(o.hEvent, 10000);
        write_all(p);
        read_all(p, late ? "server, overlapped" : "server");
        fflush(stdout);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(p);
    }

    // A read that waits ends with the first write, though the next one follows at once: git reads a line two bytes at a time.
    static HANDLE to, line;
    HANDLE from;
    CreatePipe(&from, &to, nullptr, 0);
    line = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE writes = CreateThread(nullptr, 0, [](void*) WINAPI -> DWORD {
        for (int i = 0; i < 2000; ++i) {
            DWORD n;
            WaitForSingleObject(line, INFINITE);
            Sleep(1);
            WriteFile(to, "\n", 1, &n, nullptr);
            WriteFile(to, "000e", 4, &n, nullptr);
        }
        return 0;
    }, nullptr, 0, nullptr);
    int alone = 0, right = 0;
    for (int i = 0; i < 2000; ++i) {
        char b[8] = {};
        DWORD n = 0, all = 0;
        SetEvent(line);
        ReadFile(from, b, 2, &n, nullptr);
        for (alone += n == 1, all = n; all < 5 && ReadFile(from, b + all, 5 - all, &n, nullptr); all += n) {}
        right += !memcmp(b, "\n000e", 5);
    }
    WaitForSingleObject(writes, 10000);
    printf("the first write alone: %s, nothing lost: %d\n", alone > 1900 ? "nearly always" : "no", right);

    // A client that comes while the server begins to wait: it was there before, or the server waits. Never both, or neither.
    static const char* const other = R"(\\.\pipe\pipewhole.race)";
    static HANDLE go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE comes = CreateThread(nullptr, 0, [](void*) WINAPI -> DWORD {
        for (int i = 0; i < 3000; ++i) {
            WaitForSingleObject(go, INFINITE);
            for (volatile int k = 0; k < i % 60 * 40; k = k + 1) {}
            CloseHandle(CreateFileA(other, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        }
        return 0;
    }, nullptr, 0, nullptr);
    int came = 0, odd = 0;
    OVERLAPPED o{};
    o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    for (int i = 0; i < 3000; ++i) {
        HANDLE p = CreateNamedPipeA(other, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, 0, 1, 4096, 4096, 0, nullptr);
        SetEvent(go);
        const BOOL at_once = ConnectNamedPipe(p, &o);
        const DWORD error = GetLastError();
        if (!at_once && error == ERROR_IO_PENDING) came += WaitForSingleObject(o.hEvent, 10000) == WAIT_OBJECT_0;
        else if (!at_once && (error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA)) ++came;
        else ++odd;
        CloseHandle(p);
    }
    WaitForSingleObject(comes, 10000);
    printf("clients that came: %d, connected at once: %d\n", came, odd);
}
