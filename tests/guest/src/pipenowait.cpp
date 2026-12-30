// A pipe with PIPE_NOWAIT: no call at that end waits, as installers rely on that start their own helper through one.
#include <windows.h>
#include <stdio.h>
#include <initializer_list>

static const char* name_of(DWORD e) {
    switch (e) {
        case 0: return "yes";
        case ERROR_PIPE_LISTENING: return "nobody yet";
        case ERROR_PIPE_CONNECTED: return "somebody is there";
        case ERROR_NO_DATA: return "nothing there";
        default: return "?";
    }
}

static DWORD connect(HANDLE h) { return ConnectNamedPipe(h, nullptr) ? 0 : GetLastError(); }

int main() {
    wchar_t name[64];
    swprintf(name, 64, L"\\\\.\\pipe\\pnt-nowait-%lu", GetCurrentProcessId());
    for (DWORD type : {DWORD{PIPE_TYPE_BYTE}, DWORD{PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE}}) {
        HANDLE h = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX, type | PIPE_NOWAIT, 1, 4096, 4096, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return printf("no pipe: %lu\n", GetLastError()), 1;
        DWORD state = 9, n = 9;
        GetNamedPipeHandleStateW(h, &state, nullptr, nullptr, nullptr, nullptr, 0);
        printf("%s: does not wait: %s\n", type ? "messages" : "bytes", state & PIPE_NOWAIT ? "yes" : "no");
        printf("  connect: %s", name_of(connect(h)));
        printf(", again: %s\n", name_of(connect(h)));
        HANDLE c = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        printf("  with a client: %s\n", name_of(connect(h)));
        char b[32] = {};
        BOOL ok = ReadFile(h, b, sizeof b, &n, nullptr);
        printf("  read: %s", name_of(ok ? 0 : GetLastError()));
        WriteFile(c, "hello", 5, &n, nullptr);
        ok = ReadFile(h, b, sizeof b, &n, nullptr);
        printf(", after a write: %s, %lu, %s\n", name_of(ok ? 0 : GetLastError()), n, b);
        static char much[1024];
        int full = 0;
        for (int i = 0; i < 100000 && !full; ++i) {
            if (!WriteFile(h, much, sizeof much, &n, nullptr)) full = 2;
            else if (n < sizeof much) full = 1;
        }
        printf("  a full pipe: %s\n", full == 1 ? "takes less, without an error" : full ? "an error" : "never");
        state = (type ? PIPE_READMODE_MESSAGE : 0) | PIPE_WAIT;
        SetNamedPipeHandleState(h, &state, nullptr, nullptr);
        GetNamedPipeHandleStateW(h, &state, nullptr, nullptr, nullptr, nullptr, 0);
        printf("  set to wait: %s\n", state & PIPE_NOWAIT ? "no" : "yes");
        state = (type ? PIPE_READMODE_MESSAGE : 0) | PIPE_NOWAIT;
        SetNamedPipeHandleState(h, &state, nullptr, nullptr);
        CloseHandle(c);
        DisconnectNamedPipe(h);
        printf("  disconnected, connect: %s", name_of(connect(h)));
        printf(", again: %s\n", name_of(connect(h)));
        CloseHandle(h);
    }
}
