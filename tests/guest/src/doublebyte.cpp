// Characters of two bytes, as in the code pages of Chinese, Japanese and Korean, in ANSI programs: the metric that says that there are
// such, CharNextA, and the WM_CHARs of one. With another code page a character is one byte, and the same has to hold.
#include <windows.h>
#include <stdio.h>

static char g_bytes[4];  // the character in the ANSI code page
static int g_length;
static wchar_t g_char;

static unsigned g_got[16];
static int g_count;
static void note(WPARAM w) {
    if (g_count < 16) g_got[g_count++] = static_cast<unsigned>(w);
}
static LRESULT CALLBACK proc_a(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CHAR) note(wp);
    return DefWindowProcA(w, m, wp, lp);
}
static LRESULT CALLBACK proc_w(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CHAR) note(wp);
    return DefWindowProcW(w, m, wp, lp);
}
static WNDPROC g_edit;
static LRESULT CALLBACK own_edit(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CHAR) wp = static_cast<unsigned char>(wp);  // as Delphi 7: a key is one char
    return CallWindowProcA(g_edit, w, m, wp, lp);
}

static void pump(HWND w, bool wide) {
    MSG m;
    while (wide ? PeekMessageW(&m, w, WM_CHAR, WM_CHAR, PM_REMOVE) : PeekMessageA(&m, w, WM_CHAR, WM_CHAR, PM_REMOVE)) {
        if (wide) DispatchMessageW(&m);
        else DispatchMessageA(&m);
    }
}
static bool as_bytes() {
    bool right = g_count == g_length;
    for (int i = 0; i < g_length; i++) right = right && g_got[i] == static_cast<unsigned char>(g_bytes[i]);
    g_count = 0;
    return right;
}
static bool as_one() {
    const bool right = g_count == 1 && g_got[0] == g_char;
    g_count = 0;
    return right;
}
static void post_bytes(HWND w) {
    for (int i = 0; i < g_length; i++) PostMessageA(w, WM_CHAR, static_cast<unsigned char>(g_bytes[i]), 1);
}

int main() {
    CPINFO info;
    GetCPInfo(CP_ACP, &info);
    const UINT acp = GetACP();
    g_char = acp == 932 ? 0x3042 : acp == 949 ? 0xD55C : info.MaxCharSize == 2 ? 0x4E2D : L'A';
    g_length = WideCharToMultiByte(CP_ACP, 0, &g_char, 1, g_bytes, sizeof g_bytes, nullptr, nullptr);
    printf("SM_DBCSENABLED fits the code page: %d\n", (GetSystemMetrics(SM_DBCSENABLED) != 0) == (info.MaxCharSize == 2));

    char text[16] = "a";
    lstrcatA(text, g_bytes);
    lstrcatA(text, "b");
    const char* second = CharNextA(text);
    printf("CharNextA: %d %d, CharPrevA: %d\n", static_cast<int>(second - text), CharNextA(second) - second == g_length, CharPrevA(text, second + g_length) == second);

    HINSTANCE i = GetModuleHandleA(nullptr);
    WNDCLASSA a = {};
    a.hInstance = i;
    a.lpfnWndProc = proc_a;
    a.lpszClassName = "ClassA";
    RegisterClassA(&a);
    WNDCLASSW w = {};
    w.hInstance = i;
    w.lpfnWndProc = proc_w;
    w.lpszClassName = L"ClassW";
    RegisterClassW(&w);
    HWND ansi = CreateWindowExA(0, "ClassA", "", WS_OVERLAPPEDWINDOW, 0, 0, 99, 99, nullptr, nullptr, i, nullptr);
    HWND wide = CreateWindowExW(0, L"ClassW", L"", WS_OVERLAPPEDWINDOW, 0, 0, 99, 99, nullptr, nullptr, i, nullptr);

    PostMessageW(ansi, WM_CHAR, g_char, 1);  // what a key or an input method leads to
    pump(ansi, false);
    printf("a typed character, ANSI program: a message for each byte %d\n", as_bytes());
    PostMessageW(ansi, WM_CHAR, g_char, 1);
    pump(ansi, true);
    printf("a typed character, ANSI window in a Unicode program: %d\n", as_bytes());
    SendMessageW(ansi, WM_CHAR, g_char, 1);
    printf("a sent character, ANSI window: %d\n", as_bytes());
    post_bytes(ansi);
    pump(ansi, false);
    printf("posted bytes, ANSI window: %d\n", as_bytes());
    post_bytes(wide);
    pump(wide, true);
    printf("posted bytes, Unicode window: one character %d\n", as_one());
    post_bytes(wide);
    pump(wide, false);
    printf("posted bytes, Unicode window in an ANSI program: %d\n", as_one());
    for (int k = 0; k < g_length; k++) SendMessageA(wide, WM_CHAR, static_cast<unsigned char>(g_bytes[k]), 1);
    printf("sent bytes, Unicode window: %d\n", as_one());

    WNDCLASSA c = {};
    GetClassInfoA(nullptr, "EDIT", &c);
    g_edit = c.lpfnWndProc;
    c.hInstance = i;
    c.lpfnWndProc = own_edit;
    c.lpszClassName = "OwnEdit";
    c.style &= ~CS_GLOBALCLASS;
    RegisterClassA(&c);
    HWND edit = CreateWindowExA(0, "OwnEdit", "", WS_CHILD, 0, 0, 90, 20, ansi, nullptr, i, nullptr);
    PostMessageW(edit, WM_CHAR, L'x', 1);
    PostMessageW(edit, WM_CHAR, g_char, 1);
    PostMessageW(edit, WM_CHAR, L'y', 1);
    pump(edit, false);
    wchar_t typed[16] = L"";
    GetWindowTextW(edit, typed, 16);
    const wchar_t wanted[] = {L'x', g_char, L'y', 0};
    printf("typed into an edit control of a program that takes a byte at a time, as of Delphi: %d\n", lstrcmpW(typed, wanted) == 0);
}
