// How long a text is for who asks: for an ANSI caller the bytes of it, for a Unicode one its characters, whatever kind the window is.
// With a code page of Chinese, Japanese or Korean these are not the same number.
#include <windows.h>
#include <stdio.h>

static LRESULT CALLBACK proc_a(HWND w, UINT m, WPARAM a, LPARAM b) { return DefWindowProcA(w, m, a, b); }
static LRESULT CALLBACK proc_w(HWND w, UINT m, WPARAM a, LPARAM b) { return DefWindowProcW(w, m, a, b); }
// One that has less to give than it says.
static int g_asked[2];
static LRESULT CALLBACK proc_less(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_GETTEXTLENGTH) return g_asked[0]++, 5;
    if (m == WM_GETTEXT) return g_asked[1]++, lstrcpynW(reinterpret_cast<wchar_t*>(b), L"xy", static_cast<int>(a)), 2;
    return DefWindowProcW(w, m, a, b);
}

int main() {
    HINSTANCE i = GetModuleHandleA(nullptr);
    const UINT acp = GetACP();
    wchar_t text[] = L"a??z";
    text[1] = acp == 932 ? 0x3042 : acp == 949 ? 0xD55C : acp == 936 || acp == 950 ? 0x4E2D : L'b';
    text[2] = acp == 932 ? 0x3044 : acp == 949 ? 0xAE00 : acp == 936 || acp == 950 ? 0x6587 : L'c';
    const int characters = lstrlenW(text), bytes = WideCharToMultiByte(CP_ACP, 0, text, characters, nullptr, 0, nullptr, nullptr);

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
    w.lpfnWndProc = proc_less;
    w.lpszClassName = L"Less";
    RegisterClassW(&w);
    HWND parent = CreateWindowExA(0, "ClassA", "", WS_OVERLAPPEDWINDOW, 0, 0, 99, 99, nullptr, nullptr, i, nullptr);

    static const char* const names[] = {"ClassA", "ClassW", "Edit", "Static", "Button"};
    for (const char* name : names) {
        HWND h = CreateWindowExA(0, name, "", WS_CHILD, 0, 0, 9, 9, parent, nullptr, i, nullptr);
        printf("%s, empty: %d %d\n", name, GetWindowTextLengthA(h), GetWindowTextLengthW(h));
        SetWindowTextW(h, text);
        DWORD_PTR late = 0;
        SendMessageTimeoutA(h, WM_GETTEXTLENGTH, 0, 0, 0, 5000, &late);
        const auto pa = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(h, GWLP_WNDPROC)), pw = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(h, GWLP_WNDPROC));
        printf("  GetWindowTextLength %d %d, SendMessage %d %d, SendMessageTimeout %d, CallWindowProc %d %d\n", GetWindowTextLengthA(h) == bytes,
               GetWindowTextLengthW(h) == characters, SendMessageA(h, WM_GETTEXTLENGTH, 0, 0) == bytes, SendMessageW(h, WM_GETTEXTLENGTH, 0, 0) == characters,
               late == static_cast<DWORD_PTR>(bytes), CallWindowProcA(pa, h, WM_GETTEXTLENGTH, 0, 0) == bytes, CallWindowProcW(pw, h, WM_GETTEXTLENGTH, 0, 0) == characters);
    }

    HWND list = CreateWindowExA(0, "ListBox", "", WS_CHILD, 0, 0, 90, 90, parent, nullptr, i, nullptr);
    HWND combo = CreateWindowExA(0, "ComboBox", "", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 90, 90, parent, nullptr, i, nullptr);
    SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    printf("an item of a list %d %d, of a combo box %d %d, the chosen one %d %d\n", SendMessageA(list, LB_GETTEXTLEN, 0, 0) == bytes,
           SendMessageW(list, LB_GETTEXTLEN, 0, 0) == characters, SendMessageA(combo, CB_GETLBTEXTLEN, 0, 0) == bytes,
           SendMessageW(combo, CB_GETLBTEXTLEN, 0, 0) == characters, GetWindowTextLengthA(combo) == bytes, GetWindowTextLengthW(combo) == characters);
    printf("one that is not there: %d %d\n", static_cast<int>(SendMessageA(list, LB_GETTEXTLEN, 9, 0)), static_cast<int>(SendMessageA(combo, CB_GETLBTEXTLEN, 9, 0)));

    HWND less = CreateWindowExW(0, L"Less", L"", WS_CHILD, 0, 0, 9, 9, parent, nullptr, i, nullptr);
    g_asked[0] = g_asked[1] = 0;
    const int said = static_cast<int>(SendMessageA(less, WM_GETTEXTLENGTH, 0, 0));
    printf("a window that says 5 and gives 2: %d, asked %d for the length and %d for the text\n", said, g_asked[0], g_asked[1]);
}
