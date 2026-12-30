// Hearing of changes in the registry, those of other processes too.
#include <windows.h>
#include <stdio.h>
#include <string.h>

static const char kPath[] = "Software\\PocketNT-regwatch";

static HKEY open(const char* below) {
    char p[200];
    snprintf(p, sizeof p, "%s%s", kPath, below);
    HKEY k = nullptr;
    RegCreateKeyExA(HKEY_CURRENT_USER, p, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr);
    return k;
}
static void put(const char* below, const char* name, DWORD v) {
    HKEY k = open(below);
    RegSetValueExA(k, name, 0, REG_DWORD, (BYTE*)&v, 4);
    RegCloseKey(k);
}
static const char* heard(HANDLE e, DWORD ms) { return WaitForSingleObject(e, ms) == WAIT_OBJECT_0 ? "heard" : "nothing"; }

static DWORD WINAPI later(void*) {
    Sleep(300);
    put("\\a", "sync", 1);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1) {
        put("\\a", "child", 1);
        return 0;
    }
    HKEY top = open(""), a = open("\\a");
    HANDLE e = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    auto ask = [&](HKEY k, BOOL tree, DWORD filter) {
        const LSTATUS s = RegNotifyChangeKeyValue(k, tree, filter | REG_NOTIFY_THREAD_AGNOSTIC, e, TRUE);
        if (s) printf("asked: %ld\n", s);
    };

    ask(a, FALSE, REG_NOTIFY_CHANGE_LAST_SET);
    printf("before: %s\n", heard(e, 100));
    put("", "other", 1);
    printf("a value of the key above: %s\n", heard(e, 100));
    put("\\a", "own", 1);
    printf("a value: %s\n", heard(e, 2000));

    put("\\a", "own", 2);
    ask(a, FALSE, REG_NOTIFY_CHANGE_LAST_SET);
    printf("one from between two requests: %s\n", heard(e, 100));
    ask(a, FALSE, REG_NOTIFY_CHANGE_LAST_SET);
    printf("and that only once: %s\n", heard(e, 100));

    char me[MAX_PATH + 4];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    strcat(me, " x");
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    CreateProcessA(nullptr, me, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    printf("another process: %s\n", heard(e, 10000));
    WaitForSingleObject(pi.hProcess, 10000);

    HKEY names = open("");
    ask(names, FALSE, REG_NOTIFY_CHANGE_NAME);
    put("", "other", 2);
    printf("a value, asked for keys: %s\n", heard(e, 100));
    RegCloseKey(open("\\b"));
    printf("a new key: %s\n", heard(e, 2000));
    ask(names, FALSE, REG_NOTIFY_CHANGE_NAME);
    RegCloseKey(open("\\b\\c"));
    printf("one below it: %s\n", heard(e, 100));
    RegDeleteKeyA(top, "b\\c");
    RegDeleteKeyA(top, "b");
    printf("a deleted key: %s\n", heard(e, 2000));

    HKEY all = open("");
    ask(all, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET);
    put("\\a", "own", 3);
    printf("the whole tree: %s\n", heard(e, 2000));
    ask(all, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET);
    RegCloseKey(all);
    printf("closed: %s\n", heard(e, 2000));

    HANDLE t = CreateThread(nullptr, 0, later, nullptr, 0, nullptr);
    const DWORD from = GetTickCount();
    HKEY again = open("\\a");
    const LSTATUS s = RegNotifyChangeKeyValue(again, FALSE, REG_NOTIFY_CHANGE_LAST_SET, nullptr, FALSE);
    printf("without an event: %ld, %s\n", s, GetTickCount() - from >= 200 ? "waited" : "did not wait");
    WaitForSingleObject(t, 5000);
    RegCloseKey(again);
    RegCloseKey(a);
    RegCloseKey(names);
    printf("deleted: %ld\n", RegDeleteTreeA(top, nullptr));
    RegCloseKey(top);
    RegDeleteKeyA(HKEY_CURRENT_USER, kPath);
}
