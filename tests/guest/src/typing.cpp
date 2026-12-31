// What Android's keyboard types, for a program with a low-level keyboard hook, as Remote Desktop is: a letter is its key, with the
// scan code, which is all that such a program passes on. A character without a key is VK_PACKET, and the hook finds it in the place of
// the scan code.
#include <windows.h>

#include <cstdio>

static WORD g_key, g_scan;  // the last key that the hook saw go down, other than Shift
static bool g_shift;

static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp) {
    auto *k = reinterpret_cast<KBDLLHOOKSTRUCT *>(lp);
    if (code == HC_ACTION && wp == WM_KEYDOWN) {
        if (k->vkCode == VK_SHIFT || k->vkCode == VK_LSHIFT || k->vkCode == VK_RSHIFT) g_shift = true;
        else g_key = static_cast<WORD>(k->vkCode), g_scan = static_cast<WORD>(k->scanCode);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

// The app sends what is typed in lines. Here they come from a file, which POCKETNT_INPUT names.
static void type(const char *what, const char *lines, WORD character = 0) {
    g_key = g_scan = 0, g_shift = false;
    HANDLE f = CreateFileW(L"C:\\t\\input.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(f, lines, lstrlenA(lines), &n, nullptr);
    CloseHandle(f);
    WORD key = 0, scan = 0;  // of the message
    for (const ULONGLONG end = GetTickCount64() + 5000; !key && GetTickCount64() < end; Sleep(10))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); DispatchMessageW(&m))
            if (m.message == WM_KEYDOWN && m.wParam != VK_SHIFT) key = static_cast<WORD>(m.wParam), scan = HIWORD(m.lParam) & 0xFF;
    // Which scan code it is depends on the language of Windows.
    const bool own = scan && scan == MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    printf("%s: key %x, %s, shift %d; the hook saw %s\n", what, key, own ? "its scan code" : scan ? "another scan code" : "no scan code", g_shift,
           !g_key ? "nothing"
           : g_key != key ? "another key"
           : g_scan == scan ? "the same"
           : key == VK_PACKET && g_scan == character ? "the character"
           : "another scan code");
}

// A whole sentence at once, as input methods and password managers type: every letter is what it was, however often its key comes.
static void sentence(HWND edit) {
    SetWindowTextA(edit, "");
    HANDLE f = CreateFileW(L"C:\\t\\input.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    static const char kLine[] = "t from Windows, Mm wW 1! !1\n";
    DWORD n = 0;
    WriteFile(f, kLine, sizeof kLine - 1, &n, nullptr);
    CloseHandle(f);
    Sleep(500);  // all of it is there before the first letter is taken
    for (const ULONGLONG end = GetTickCount64() + 5000; GetWindowTextLengthA(edit) < int(sizeof kLine) - 4 && GetTickCount64() < end; Sleep(10))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); DispatchMessageW(&m)) TranslateMessage(&m);
    char is[64];
    GetWindowTextA(edit, is, sizeof is);
    printf("a sentence: %s\n", is);
}

// The same under the name of Remote Desktop's control, by which the kernel knows it.
static void again(const wchar_t *name) {
    wchar_t own[MAX_PATH];
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    if (!lstrcmpiW(own, name)) return;
    puts("Remote Desktop, which takes characters, too");
    fflush(stdout);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi;
    if (!CopyFileW(own, name, FALSE) || !CreateProcessW(name, nullptr, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        printf("error %lu\n", GetLastError());
        return;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DeleteFileW(name);
}

int main() {
    HWND w = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | WS_VISIBLE, 0, 0, 200, 40, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    SetFocus(w);
    sentence(w);
    HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, hook, GetModuleHandleW(nullptr), 0);
    if (!h) printf("no hook: %lu\n", GetLastError());
    type("a letter", "t a\n", 'a');
    type("a capital", "t A\n", 'A');
    type("a character without a key", "t \xE4\xB8\xAD\n", 0x4E2D);
    type("a space", "t  \n");
    type("Backspace", "k 8 1\nk 8 0\n");
    UnhookWindowsHookEx(h);
    DestroyWindow(w);
    again(L"C:\\t\\mstscax.dll");
    return 0;
}
