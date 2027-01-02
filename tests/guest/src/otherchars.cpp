// Messages with a character in wParam, from an ANSI program to a Unicode window and the other way round, by each way of giving them.
#include <windows.h>
#include <stdio.h>

static UINT g_want;
static unsigned g_got[8];
static int g_count;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == g_want) {
        if (g_count < 8) g_got[g_count++] = static_cast<unsigned>(wp);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int main() {
    // A character that the ANSI code page has: of two bytes in those of Chinese, Japanese and Korean, of one in others
    const wchar_t all[] = {0x6E2C, 0x6D4B, 0x8A9E, 0xD55C, 0xE9, 0x43B, 0x3BB, 0x5D0, 0x627, 0xE01, L'x'};
    wchar_t c = 0;
    unsigned char b[4] = {};
    int n = 0;
    for (int i = 0; !c; ++i) {
        BOOL no = FALSE;
        n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, &all[i], 1, reinterpret_cast<char*>(b), 4, nullptr, &no);
        if (all[i] == L'x' || (n > 0 && n < 3 && !no)) c = all[i];
    }

    HINSTANCE mod = GetModuleHandleW(nullptr);
    WNDCLASSA a = {};
    a.lpfnWndProc = proc;
    a.hInstance = mod;
    a.lpszClassName = "OtherCharsA";
    RegisterClassA(&a);
    WNDCLASSW u = {};
    u.lpfnWndProc = proc;
    u.hInstance = mod;
    u.lpszClassName = L"OtherCharsW";
    RegisterClassW(&u);
    HWND to_ansi = CreateWindowExA(0, "OtherCharsA", "", 0, 0, 0, 90, 90, nullptr, nullptr, mod, nullptr);
    HWND to_wide = CreateWindowExW(0, L"OtherCharsW", L"", 0, 0, 0, 90, 90, nullptr, nullptr, mod, nullptr);
    const WNDPROC ansi_proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(to_ansi, GWLP_WNDPROC));
    const WNDPROC wide_proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(to_wide, GWLP_WNDPROC));

    // split: an ANSI window gets the bytes one after another. lead_low: an ANSI program gives the lead byte in the low half, and not in
    // the high one. beside: wParam's high word is something else, and stays.
    static const struct {
        UINT message;
        const char* name;
        bool split, lead_low, beside;
    } kMessages[] = {{WM_CHAR, "WM_CHAR", true, true, false},
                     {WM_DEADCHAR, "WM_DEADCHAR", false, true, false},
                     {WM_SYSCHAR, "WM_SYSCHAR", false, true, false},
                     {WM_SYSDEADCHAR, "WM_SYSDEADCHAR", false, true, false},
                     {WM_CHARTOITEM, "WM_CHARTOITEM", false, true, true},
                     {WM_MENUCHAR, "WM_MENUCHAR", false, true, true},
                     {WM_IME_CHAR, "WM_IME_CHAR", false, false, false},
                     {WM_IME_COMPOSITION, "WM_IME_COMPOSITION", false, false, false}};
    static const char* const kWays[] = {"SendMessage", "SendMessageTimeout", "SendNotifyMessage", "CallWindowProc"};
    for (const auto& m : kMessages) {
        g_want = m.message;
        for (int way = 0; way < 4; ++way) {
            printf("%s, %s:", m.name, kWays[way]);
            for (int wide = 0; wide < 2; ++wide) {
                const unsigned high = m.beside && way ? 0x12340000 : 0;
                const unsigned together = n == 2 ? b[0] << 8 | b[1] : b[0], turned = n == 2 ? b[1] << 8 | b[0] : b[0];
                WPARAM wp = high | (wide ? (m.lead_low ? turned : together) : c);
                if (wide && m.split && n == 2) wp = 'x';  // one byte a message: the test doublebyte has more of it
                unsigned want[2] = {high | (wide ? c : together), 0};
                int count = 1;
                if (wide && m.split && n == 2) want[0] = 'x';
                if (!wide && m.split && n == 2) want[0] = b[0], want[1] = b[1], count = 2;
                g_count = 0;
                DWORD_PTR r;
                HWND w = wide ? to_wide : to_ansi;
                switch (way * 2 + wide) {
                case 0: SendMessageW(w, m.message, wp, 0); break;
                case 1: SendMessageA(w, m.message, wp, 0); break;
                case 2: SendMessageTimeoutW(w, m.message, wp, 0, SMTO_NORMAL, 1000, &r); break;
                case 3: SendMessageTimeoutA(w, m.message, wp, 0, SMTO_NORMAL, 1000, &r); break;
                case 4: SendNotifyMessageW(w, m.message, wp, 0); break;
                case 5: SendNotifyMessageA(w, m.message, wp, 0); break;
                case 6: CallWindowProcW(ansi_proc, w, m.message, wp, 0); break;
                case 7: CallWindowProcA(wide_proc, w, m.message, wp, 0); break;
                }
                bool right = g_count == count;
                for (int i = 0; right && i < count; ++i) right = g_got[i] == want[i];
                printf(" to %s %s", wide ? "Unicode" : "ANSI", right ? "right" : "wrong");
                if (!right)
                    for (int i = 0; i < g_count; ++i) printf(" %x", g_got[i]);
            }
            puts("");
        }
    }
    DestroyWindow(to_ansi);
    DestroyWindow(to_wide);
}
