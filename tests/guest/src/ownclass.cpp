#include <windows.h>
#include <ddeml.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
// Classes made of the controls' own, by a program that has its text as ANSI.
static WNDPROC g_old[5];
static LRESULT made(int i, HWND w, UINT m, WPARAM a, LPARAM b) { return CallWindowProcA(g_old[i], w, m, a, b); }
static LRESULT CALLBACK p0(HWND w, UINT m, WPARAM a, LPARAM b) { return made(0, w, m, a, b); }
static LRESULT CALLBACK p1(HWND w, UINT m, WPARAM a, LPARAM b) { return made(1, w, m, a, b); }
static LRESULT CALLBACK p2(HWND w, UINT m, WPARAM a, LPARAM b) { return made(2, w, m, a, b); }
static LRESULT CALLBACK p3(HWND w, UINT m, WPARAM a, LPARAM b) { return made(3, w, m, a, b); }
static LRESULT CALLBACK p4(HWND w, UINT m, WPARAM a, LPARAM b) { return made(4, w, m, a, b); }
static HDDEDATA CALLBACK told(UINT, UINT, HCONV, HSZ, HSZ, HDDEDATA, ULONG_PTR, ULONG_PTR) { return nullptr; }
int main() {
    const char* names[] = {"BUTTON", "EDIT", "STATIC", "COMBOBOX", "LISTBOX"};
    WNDPROC procs[] = {p0, p1, p2, p3, p4};
    for (int i = 0; i < 5; ++i) {
        WNDCLASSA wc = {};
        GetClassInfoA(nullptr, names[i], &wc);
        g_old[i] = wc.lpfnWndProc;
        char cls[32];
        sprintf(cls, "Own%s", names[i]);
        wc.lpfnWndProc = procs[i], wc.hInstance = GetModuleHandleA(nullptr), wc.lpszClassName = cls;
        RegisterClassA(&wc);
        HWND w = CreateWindowExA(0, cls, "first", WS_POPUP | (i == 4 ? LBS_HASSTRINGS : i == 3 ? CBS_DROPDOWN : 0), 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
        char a[24], b[24];
        wchar_t c[24] = {};
        for (int n = 0; n < 2; ++n) {
            memset(a, '#', sizeof a), memset(b, '#', sizeof b);
            const int la = (int)SendMessageA(w, WM_GETTEXTLENGTH, 0, 0), ga = (int)SendMessageA(w, WM_GETTEXT, 20, (LPARAM)a);
            const int gb = GetWindowTextA(w, b, 20), gc = GetWindowTextW(w, c, 20);
            printf("%s: unicode %d, length %d, sent %d '%.10s', got %d '%.10s', wide %d '%.10ls'\n", names[i], IsWindowUnicode(w), la, ga, a, gb, b, gc, c);
            if (n) break;
            const LRESULT set = SendMessageA(w, WM_SETTEXT, 0, (LPARAM)"second");
            printf("  set %d\n", (int)set);
        }
        if (i == 4)
            for (const char* s : {"Catal\xe0", "Chinese", "English (Original)"}) {
                char text[64];
                memset(text, '#', sizeof text);
                const LRESULT at = SendMessageA(w, LB_ADDSTRING, 0, (LPARAM)s), len = SendMessageA(w, LB_GETTEXTLEN, at, 0);
                const LRESULT got = SendMessageA(w, LB_GETTEXT, at, (LPARAM)text);
                int end = sizeof text;
                while (end && text[end - 1] == '#') --end;
                printf("  item %d: length %d, got %d, %d bytes written, the same %d\n", (int)at, (int)len, (int)got, end, !strcmp(s, text));
            }
        DestroyWindow(w);
    }
    DWORD dde = 0;
    const UINT began = DdeInitializeA(&dde, told, APPCLASS_STANDARD, 0);
    printf("dde: %u, ends %d\n", began, DdeUninitialize(dde));
}
