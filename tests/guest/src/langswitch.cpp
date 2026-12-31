// Alt+Shift changes language. Ctrl+Shift reaches editors for text direction and optionally cycles keyboards.
#include <windows.h>

#include <cstdio>

static int g_changes;
static HKL g_changed;
static WCHAR g_char;
static bool g_direction;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (g_direction && (m == WM_KEYDOWN || m == WM_KEYUP) && wp == VK_SHIFT) {
        printf("shift %s scan %02x ctrl %d shift %d left %d right %d\n", m == WM_KEYDOWN ? "down" : "up",
               (int)(lp >> 16 & 0xff), GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0,
               GetKeyState(VK_LSHIFT) < 0, GetKeyState(VK_RSHIFT) < 0);
    }
    if (m == WM_INPUTLANGCHANGE) {
        g_changes++;
        g_changed = (HKL)lp;
        printf("input language change: hkl %08x charset %d\n", (unsigned)(UINT_PTR)lp, (int)wp);
    }
    if (m == WM_CHAR) {
        g_char = static_cast<WCHAR>(wp);
        printf("character: %04x\n", (unsigned)static_cast<unsigned short>(wp));
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void pump(int ms, bool until_char = false) {
    const DWORD until = GetTickCount() + ms;
    MSG m;
    while ((!until_char || !g_char) && (int)(until - GetTickCount()) > 0) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(5);
    }
}

// Keys with the character that the Android keyboard gives them, as the app sends them: the key and what it types there.
static void send_keys(const char* lines) {
    g_char = 0;
    HANDLE f = CreateFileW(L"C:\\t\\input.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD written = 0;
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, lines, lstrlenA(lines), &written, nullptr);
        CloseHandle(f);
    }
    pump(3000, true);
}

static void press(WORD a, WORD b) {
    INPUT in[4] = {};
    in[0].type = in[1].type = in[2].type = in[3].type = INPUT_KEYBOARD;
    in[0].ki.wVk = a;
    in[1].ki.wVk = b;
    in[2].ki.wVk = b;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = a;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
    pump(100);
}

static void show(const char* when, const WCHAR* name) {
    printf("%s: %ls %08x changes %d", when, name, (unsigned)(UINT_PTR)GetKeyboardLayout(0), g_changes);
    if (g_changed) printf(" last %08x", (unsigned)(UINT_PTR)g_changed);
    printf("\n");
}

static void typed() {
    BYTE keys[256] = {};
    WCHAR b[8] = {};
    const int n = ToUnicode('A', MapVirtualKeyW('A', MAPVK_VK_TO_VSC), keys, b, 8, 0);
    printf("a: %d %04x\n", n, n > 0 ? (unsigned)b[0] : 0);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"langswitch";
    RegisterClassW(&c);
    HWND w = CreateWindowW(L"langswitch", L"langswitch", WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(w);
    SetFocus(w);
    pump(200);

    WCHAR name[KL_NAMELENGTH] = {};
    if (argc == 2 && !lstrcmpA(argv[1], "direction")) {
        printf("bidi %d\n", GetSystemMetrics(SM_MIDEASTENABLED) != 0);
        press(VK_MENU, VK_LSHIFT);
        g_direction = true;
        // Both Hebrew keyboards are available. Neither Ctrl+Shift should change the active one.
        send_keys("k 162 1\nk 161 1\nk 161 0\nk 162 0\nk 65 1 97\nk 65 0\n");
        GetKeyboardLayoutNameW(name);
        show("ctrl+right shift", name);
        send_keys("k 163 1\nk 160 1\nk 160 0\nk 163 0\nk 65 1 97\nk 65 0\n");
        GetKeyboardLayoutNameW(name);
        show("ctrl+left shift", name);
        DestroyWindow(w);
        return 0;
    }
    HKL list[4] = {};
    const int n = GetKeyboardLayoutList(4, list);
    printf("list: %d %08x %08x\n", n, n > 0 ? (unsigned)(UINT_PTR)list[0] : 0, n > 1 ? (unsigned)(UINT_PTR)list[1] : 0);
    GetKeyboardLayoutNameW(name);
    show("start", name);
    typed();

    press(VK_MENU, VK_SHIFT);
    GetKeyboardLayoutNameW(name);
    show("after alt+shift", name);
    typed();

    // Ctrl+Right Shift goes to the next keyboard and Ctrl+Left Shift to the previous one, as on Windows.
    send_keys("k 162 1\nk 161 1\nk 161 0\nk 162 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("after ctrl+right shift", name);
    send_keys("k 163 1\nk 160 1\nk 160 0\nk 163 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("after ctrl+left shift", name);

    // Android's key lines, with the US layout on the phone. Test both orders of the modifiers.
    send_keys("k 18 1\nk 16 1\nk 16 0\nk 18 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("Hebrew", name);
    typed();
    // Both Hebrew layouts type the same letters. Right Alt+E distinguishes them even when Android supplies 'e'.
    send_keys("k 165 1\nk 69 1 101\nk 69 0\nk 165 0\n");
    send_keys("k 17 1\nk 161 1\nk 17 0\nk 161 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("Hebrew Standard", name);
    send_keys("k 165 1\nk 69 1 101\nk 69 0\nk 165 0\n");
    // Android kept Ctrl+Shift+Space. Its modifiers must not change the Windows keyboard.
    send_keys("k 17 1\nk 16 1\nk 0 1\nk 16 0\nk 17 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("after Android shortcut", name);
    // A third key cancels Ctrl+Shift. Holding Win rules out both switch chords.
    send_keys("k 162 1\nk 161 1\nk 37 1\nk 37 0\nk 161 0\nk 162 0\n"
              "k 91 1\nk 162 1\nk 160 1\nk 160 0\nk 162 0\nk 18 1\nk 161 1\nk 161 0\nk 18 0\nk 91 0\n"
              "k 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("after other shortcuts", name);
    // Shift before Ctrl, then release Shift first. Cycle back to the first Hebrew layout.
    send_keys("k 16 1\nk 17 1\nk 16 0\nk 17 0\nk 165 1\nk 69 1 101\nk 69 0\nk 165 0\n");
    GetKeyboardLayoutNameW(name);
    show("Hebrew again", name);
    send_keys("k 16 1\nk 18 1\nk 18 0\nk 16 0\nk 65 1 97\nk 65 0\n");
    GetKeyboardLayoutNameW(name);
    show("after alt+shift again", name);

    ActivateKeyboardLayout(list[1], 0);
    GetKeyboardLayoutNameW(name);
    show("after activate", name);

    ActivateKeyboardLayout(list[0], 0);
    GetKeyboardLayoutNameW(name);
    show("after activate back", name);

    // What the Android keyboard says the key types overrides the Windows layout on the default layout (German Y is a
    // German Z on Android's keyboard), and after a switch the Windows layout translates it.
    send_keys("k 89 1 122\nk 89 0\n");
    ActivateKeyboardLayout(list[1], 0);
    send_keys("k 65 1 97\nk 65 0\n");
    ActivateKeyboardLayout(list[0], 0);
    send_keys("k 89 1 122\nk 89 0\n");

    // The phone supplies an AltGr character even when the Windows default (US) has no AltGr.
    send_keys("k 165 1\nk 69 1 8364\nk 69 0\nk 165 0\n");

    // Hebrew from the Android keyboard, both as the character of a key and as text it commits.
    send_keys("k 65 1 1513\nk 65 0\n");
    send_keys("t \xD7\xA9\n");

    DestroyWindow(w);
    return 0;
}
