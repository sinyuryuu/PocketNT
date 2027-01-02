// A completion port that is closed lets go of the threads that wait at it: GetQueuedCompletionStatus and GetQueuedCompletionStatusEx fail
// with ERROR_ABANDONED_WAIT_0. A program can end its workers that way, and then waits for them: they waited for ever, and it did, too.
#include <windows.h>

#include <cstdio>

using Remove = LONG(NTAPI*)(HANDLE, void**, void**, void*, LARGE_INTEGER*);
enum Call { kOne, kMany, kNative };

struct Worker {
    HANDLE port;
    Call call = kOne;
    DWORD timeout = INFINITE;
    HANDLE thread = nullptr;
    volatile LONG began = 0;
    BOOL ok = FALSE;
    DWORD error = 0;
    LONG status = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* request = nullptr;
};

static DWORD WINAPI waits(void* p) {
    auto& w = *static_cast<Worker*>(p);
    static OVERLAPPED none;
    DWORD bytes;
    ULONG count = 0;
    OVERLAPPED_ENTRY entries[4] = {};
    void *key, *request, *status[2];
    w.request = &none;  // the call has to take it away
    w.began = 1;
    SetLastError(0);
    switch (w.call) {
        case kOne: w.ok = GetQueuedCompletionStatus(w.port, &bytes, &w.key, &w.request, w.timeout); break;
        case kMany: w.ok = GetQueuedCompletionStatusEx(w.port, entries, 4, &count, w.timeout, FALSE); break;
        case kNative:
            w.status = reinterpret_cast<Remove>(GetProcAddress(GetModuleHandleW(L"ntdll"), "NtRemoveIoCompletion"))(w.port, &key, &request, status, nullptr);
            return 0;
    }
    w.error = GetLastError();
    return 0;
}

static void start(Worker& w) {
    w.thread = CreateThread(nullptr, 0, waits, &w, 0, nullptr);
    if (!w.thread) printf("no thread\n"), ExitProcess(1);
}
// Returns when they wait, also where threads are slow to start.
static void begin(Worker* w, int count = 1) {
    for (int i = 0; i < count; ++i) start(w[i]);
    for (int i = 0; i < count; ++i)
        for (int n = 0; !w[i].began && n < 500; ++n) Sleep(10);
    Sleep(300);
}
static bool ended(Worker& w, DWORD patience = 3000) { return WaitForSingleObject(w.thread, patience) == WAIT_OBJECT_0; }

static void tell(const char* what, Worker& w) {
    printf("%s: ", what);
    if (!ended(w)) printf("still waits\n");
    else if (w.call == kNative) printf("status 0x%lx\n", w.status);
    else if (w.ok) printf("a packet with key %d\n", static_cast<int>(w.key));
    else printf("error %lu%s\n", w.error, w.call == kMany ? "" : w.request ? ", a request" : ", no request");
}

static HANDLE new_port() { return CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0); }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const HANDLE self = GetCurrentProcess();
    {
        HANDLE port = new_port();
        Worker w[4] = {{port}, {port}, {port, kMany}, {port, kOne, 60000}};
        begin(w, 4);
        CloseHandle(port);
        tell("the first", w[0]), tell("the second", w[1]), tell("for several packets", w[2]), tell("for a minute", w[3]);
    }
    {
        Worker w = {new_port(), kNative};
        begin(&w);
        CloseHandle(w.port);
        tell("NtRemoveIoCompletion", w);
    }
    {
        // What was queued before is not lost.
        HANDLE port = new_port();
        Worker w[2] = {{port}, {port}};
        begin(w, 2);
        PostQueuedCompletionStatus(port, 0, 5, nullptr);
        CloseHandle(port);
        int packets = 0, abandoned = 0;
        for (Worker& x : w)
            if (ended(x)) packets += x.ok && x.key == 5, abandoned += !x.ok && x.error == ERROR_ABANDONED_WAIT_0;
        printf("a packet, then closed: %d got it, %d abandoned\n", packets, abandoned);
    }
    {
        HANDLE port = new_port(), second;
        DuplicateHandle(self, port, self, &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
        Worker w = {port}, later = {second};
        begin(&w);
        CloseHandle(port);
        printf("one of two handles closed: %s\n", ended(w, 500) ? "ended" : "still waits");
        PostQueuedCompletionStatus(second, 0, 6, nullptr);
        tell("a packet by the other one", w);
        begin(&later);
        DuplicateHandle(self, second, nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
        tell("the other one closed by DuplicateHandle", later);
    }
    {
        // Nobody waits while the first one is closed.
        HANDLE port = new_port(), second;
        DuplicateHandle(self, port, self, &second, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(port);
        Worker w = {second, kOne, 200};
        begin(&w);
        tell("a wait after one of two was closed", w);
        CloseHandle(second);
    }
    {
        wchar_t folder[MAX_PATH], name[MAX_PATH];
        GetTempPathW(MAX_PATH, folder);
        GetTempFileNameW(folder, L"prt", 0, name);
        HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_OVERLAPPED | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        Worker w = {CreateIoCompletionPort(file, nullptr, 7, 0)};
        begin(&w);
        CloseHandle(w.port);
        tell("with a file that is open", w);
        CloseHandle(file);
    }
    {
        // Threads that come just when it is closed: they find it closed, or no handle any more.
        int waiting = 0, other = 0;
        for (int i = 0; i < 300 && !waiting; ++i) {
            HANDLE port = new_port();
            Worker w[3] = {{port}, {port, kMany}, {port}};
            for (Worker& x : w) start(x);
            while (!w[i % 3].began) SwitchToThread();
            for (volatile int n = 0; n < i * 20; ++n) {}
            CloseHandle(port);
            for (Worker& x : w) {
                if (!ended(x)) ++waiting;
                else other += x.ok || (x.error != ERROR_ABANDONED_WAIT_0 && x.error != ERROR_INVALID_HANDLE);
            }
            if (!waiting)
                for (Worker& x : w) CloseHandle(x.thread);
        }
        printf("while it is closed: %s, %d other answers\n", waiting ? "some still wait" : "all ended", other);
        ExitProcess(0);  // also if threads still wait, for what is on their stacks
    }
}
