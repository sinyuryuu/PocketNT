// Icons of the desktop are moved, not dragged with the mouse, and the desktop is ended and starts again. They are where they were, and a folder
// that came meanwhile lies on none of them. Then one is dragged, and Refresh after the next start leaves all where they are. Waits for the desktop.
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// An LVITEMW as the shell has it, which is a 64-bit program, and what it points to.
struct Remote {
    UINT mask;
    int item, subitem;
    UINT state, state_mask;
    ULONGLONG text;
    int text_max, image;
    ULONGLONG param, more[5];
    wchar_t name[64];
    POINT at;
};

struct Icon {
    wchar_t name[64];
    POINT at;
};

static HWND g_list;
static wchar_t g_desktop[MAX_PATH];

static const char *yes(bool b) { return b ? "yes" : "no"; }

template <typename F> static bool wait(int seconds, F so) {
    for (int i = 0; i < seconds * 10 && !so(); ++i) Sleep(100);
    return so();
}

static bool find_list() {
    HWND view = FindWindowExW(FindWindowW(L"Progman", nullptr), nullptr, L"SHELLDLL_DefView", nullptr);
    g_list = FindWindowExW(view, nullptr, L"SysListView32", nullptr);
    return g_list != nullptr;
}

static HANDLE shell(DWORD access) {
    DWORD id = 0;
    GetWindowThreadProcessId(g_list, &id);
    return OpenProcess(access, FALSE, id);
}

static int icons(Icon (&all)[64]) {
    HANDLE p = shell(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE);
    auto *there = static_cast<Remote *>(VirtualAllocEx(p, nullptr, sizeof(Remote), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    int n = 0;
    for (const int count = static_cast<int>(SendMessageW(g_list, LVM_GETITEMCOUNT, 0, 0)); there && n < count && n < 64; ++n) {
        Remote r{};
        r.text = reinterpret_cast<ULONG_PTR>(there->name);
        r.text_max = 64;
        WriteProcessMemory(p, there, &r, sizeof r, nullptr);
        SendMessageW(g_list, LVM_GETITEMTEXTW, n, reinterpret_cast<LPARAM>(there));
        SendMessageW(g_list, LVM_GETITEMPOSITION, n, reinterpret_cast<LPARAM>(&there->at));
        ReadProcessMemory(p, there, &r, sizeof r, nullptr);
        memcpy(all[n].name, r.name, sizeof r.name);
        all[n].at = r.at;
    }
    if (there) VirtualFreeEx(p, there, 0, MEM_RELEASE);
    CloseHandle(p);
    return n;
}

static void name_of(int i, wchar_t (&name)[16]) { wsprintfW(name, L"pnt%d", i); }

// Those of the folders 1 to 4; -1 is one that is not there.
static bool ours(int (&index)[5], POINT (&at)[5], int first = 1) {
    static Icon all[64];
    const int n = icons(all);
    bool whole = true;
    for (int i = first; i < 5; ++i) {
        wchar_t name[16];
        name_of(i, name);
        index[i] = -1;
        for (int k = 0; k < n; ++k)
            if (!wcscmp(all[k].name, name)) index[i] = k, at[i] = all[k].at;
        whole = whole && index[i] >= 0;
    }
    return whole;
}

static int on_top() {
    static Icon all[64];
    const int n = icons(all);
    const LRESULT space = SendMessageW(g_list, LVM_GETITEMSPACING, FALSE, 0);
    int found = 0;
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < i; ++k)
            found += abs(all[i].at.x - all[k].at.x) < LOWORD(space) / 2 && abs(all[i].at.y - all[k].at.y) < HIWORD(space) / 2;
    return found;
}

static void folder(int i, bool there) {
    wchar_t name[16], path[MAX_PATH + 16];
    name_of(i, name);
    wsprintfW(path, L"%s\\%s", g_desktop, name);
    if (there) CreateDirectoryW(path, nullptr);
    else RemoveDirectoryW(path);
    SHChangeNotify(there ? SHCNE_MKDIR : SHCNE_RMDIR, SHCNF_PATHW | SHCNF_FLUSH, path, nullptr);
}

// Two columns to the left, as with a hand.
static void drag(POINT at) {
    POINT from{at.x + 24, at.y + 24};
    ClientToScreen(g_list, &from);
    const int width = 2 * LOWORD(SendMessageW(g_list, LVM_GETITEMSPACING, FALSE, 0));
    SetCursorPos(from.x, from.y);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    for (int i = 1; i <= 10; ++i) {
        Sleep(30);
        SetCursorPos(from.x - width * i / 10, from.y);
        mouse_event(MOUSEEVENTF_MOVE, 0, 0, 0, 0);  // without a movement the shell takes it for a click
    }
    Sleep(200);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    Sleep(1000);
}

static void end_desktop() {
    HANDLE p = shell(PROCESS_TERMINATE | SYNCHRONIZE);
    TerminateProcess(p, 0);
    WaitForSingleObject(p, 5000);
    CloseHandle(p);
}

static void start_desktop() {
    wait(10, [] { return !IsWindow(g_list); });
    ShellExecuteW(nullptr, nullptr, L"C:\\Windows\\System32\\pntshell.exe", nullptr, nullptr, SW_SHOWNORMAL);
    wait(30, find_list);
}

int main() {
    wchar_t *path = nullptr;
    wait(30, find_list);
    SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_CREATE, nullptr, &path);
    lstrcpynW(g_desktop, path, MAX_PATH);
    for (int i = 1; i < 5; ++i) folder(i, true);
    int index[5];
    POINT at[5], moved[5], now[5];
    printf("four folders are on the desktop: %s\n", yes(wait(20, [&] { return ours(index, at); })));
    Sleep(17000);  // so long the shell takes icons for ones that are still loading
    ours(index, at);
    // The other way round, in a column where there are none.
    const int right = at[1].x + 4 * LOWORD(SendMessageW(g_list, LVM_GETITEMSPACING, FALSE, 0));
    for (int i = 1; i < 5; ++i) SendMessageW(g_list, LVM_SETITEMPOSITION, index[i], MAKELPARAM(right, at[5 - i].y));
    ours(index, moved);
    bool all = true;
    for (int i = 1; i < 5; ++i) all = all && (moved[i].x != at[i].x || moved[i].y != at[i].y);
    printf("their icons are moved: %s\n", yes(all));
    InvalidateRect(g_list, nullptr, FALSE);
    Sleep(4000);

    end_desktop();
    folder(0, true);
    start_desktop();
    auto in_place = [&] {
        if (!ours(index, now)) return false;
        for (int i = 1; i < 5; ++i)
            if (abs(now[i].x - moved[i].x) > 2 || abs(now[i].y - moved[i].y) > 2) return false;
        return true;
    };
    printf("after the desktop started again: in their places %s\n", yes(wait(20, in_place)));
    const bool there = wait(10, [&] { return ours(index, now, 0); });
    Sleep(2000);
    printf("one that came meanwhile: there %s, icons on top of each other %d\n", yes(there), on_top());

    // Windows' desktop knows that the user has placed an icon, but not at the next start, as it did not hear that Windows ends.
    ours(index, now);
    drag(now[4]);
    ours(index, moved);
    printf("one is dragged: elsewhere %s\n", yes(moved[4].x < now[4].x - 50));
    Sleep(4000);
    end_desktop();
    start_desktop();
    wait(20, in_place);
    Sleep(17000);  // as above
    PostMessageW(GetParent(g_list), WM_COMMAND, 0x7103, 0);  // Refresh
    Sleep(4000);
    printf("after another start and Refresh: in their places %s\n", yes(in_place()));
    for (int i = 0; i < 5; ++i) folder(i, false);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\PocketNT\\Icons");
    return 0;
}
