// The structures that messages carry: they are others in 32-bit programs. What the window and the hooks of its thread get from
// another thread, and whether the sender has what the window changed.
#include <windows.h>

#include <cstdio>
#include <cstring>

struct What {
    const char* name;
    UINT msg;
    WPARAM wp;
    int size;
};
#define W(m, wp, t) {#m, m, wp, sizeof(t)}
static const What kList[] = {
    W(WM_HELP, 0, HELPINFO), W(WM_GETDLGCODE, 9, MSG), W(WM_NEXTMENU, VK_LEFT, MDINEXTMENU), W(CB_GETCOMBOBOXINFO, 0, COMBOBOXINFO),
    W(WM_GETMINMAXINFO, 0, MINMAXINFO), W(WM_STYLECHANGING, (WPARAM)GWL_STYLE, STYLESTRUCT), W(WM_SIZING, 1, RECT), W(WM_NCCALCSIZE, 0, RECT),
    W(WM_WINDOWPOSCHANGING, 0, WINDOWPOS), W(WM_WINDOWPOSCHANGED, 0, WINDOWPOS), W(WM_DRAWITEM, 5, DRAWITEMSTRUCT), W(WM_MEASUREITEM, 5, MEASUREITEMSTRUCT),
    W(WM_DELETEITEM, 5, DELETEITEMSTRUCT), W(WM_COMPAREITEM, 5, COMPAREITEMSTRUCT),
};
static const What* g_now;
static BYTE g_sent[128];
static char g_hooks[200];
static HWND g_window;
static HANDLE g_ready;
static HHOOK g_call[2], g_ret;

// Padding is not looked at: between the 32-bit values of a structure nothing has to arrive.
static bool whole(const void* at) {
    if (!at || IsBadReadPtr(at, g_now->size)) return false;
    const BYTE* b = static_cast<const BYTE*>(at);
#ifdef _WIN64
    return b[0] == g_sent[0] && b[1] == g_sent[1];
#else
    return !memcmp(b, g_sent, g_now->size);
#endif
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (!g_now || m != g_now->msg || !(InSendMessageEx(nullptr) & ISMEX_SEND)) return DefWindowProcA(w, m, wp, lp);
    strcat(g_hooks, whole(reinterpret_cast<void*>(lp)) ? " window" : " window:WRONG");
    BYTE* b = reinterpret_cast<BYTE*>(lp);
    if (!IsBadWritePtr(b, g_now->size))
        for (int i = m == CB_GETCOMBOBOXINFO ? 4 : 0; i < g_now->size; ++i) b[i] = static_cast<BYTE>(0x21 + i % 64);
    return 7;
}

static void hook(const char* who, int code, UINT m, LPARAM lp) {
    if (code >= 0 && g_now && m == g_now->msg) strcat(strcat(g_hooks, who), whole(reinterpret_cast<void*>(lp)) ? "" : ":WRONG");
}
static LRESULT CALLBACK first(int code, WPARAM wp, LPARAM lp) {
    hook(" first-hook", code, reinterpret_cast<CWPSTRUCT*>(lp)->message, reinterpret_cast<CWPSTRUCT*>(lp)->lParam);
    return CallNextHookEx(g_call[0], code, wp, lp);
}
static LRESULT CALLBACK second(int code, WPARAM wp, LPARAM lp) {
    hook(" second-hook", code, reinterpret_cast<CWPSTRUCT*>(lp)->message, reinterpret_cast<CWPSTRUCT*>(lp)->lParam);
    return CallNextHookEx(g_call[1], code, wp, lp);
}

// What comes with a window that is really made: its size and its place
static LRESULT CALLBACK made(int code, WPARAM wp, LPARAM lp) {
    const auto& m = *reinterpret_cast<CWPSTRUCT*>(lp);
    char name[30] = "";
    GetClassNameA(m.hwnd, name, 30);
    if (code >= 0 && !strcmp(name, "Made")) {
        if (m.message == WM_NCCREATE || m.message == WM_CREATE) {
            const auto& c = *reinterpret_cast<CREATESTRUCTA*>(m.lParam);
            printf("  hook: %s %d,%d %dx%d, its parameter %d, the instance %d\n", m.message == WM_CREATE ? "WM_CREATE" : "WM_NCCREATE", c.x, c.y, c.cx, c.cy,
                   static_cast<int>(reinterpret_cast<INT_PTR>(c.lpCreateParams)), c.hInstance == GetModuleHandleA(nullptr));
        } else if (m.message == WM_WINDOWPOSCHANGED) {
            const auto& p = *reinterpret_cast<WINDOWPOS*>(m.lParam);
            printf("  hook: WM_WINDOWPOSCHANGED %d,%d %dx%d, the window %d\n", p.x, p.y, p.cx, p.cy, p.hwnd == m.hwnd);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

static DWORD WINAPI thread(void*) {
    g_window = CreateWindowExA(0, "Carried", "", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
    g_call[0] = SetWindowsHookExA(WH_CALLWNDPROC, first, nullptr, GetCurrentThreadId());
    g_call[1] = SetWindowsHookExA(WH_CALLWNDPROC, second, nullptr, GetCurrentThreadId());
    SetEvent(g_ready);
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0)) DispatchMessageA(&m);
    return 0;
}

int main() {
    WNDCLASSA k = {};
    k.lpfnWndProc = proc;
    k.lpszClassName = "Carried";
    RegisterClassA(&k);
    k.lpfnWndProc = DefWindowProcA;
    k.lpszClassName = "Made";
    RegisterClassA(&k);
    g_ready = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    CreateThread(nullptr, 0, thread, nullptr, 0, nullptr);
    WaitForSingleObject(g_ready, INFINITE);
    for (const What& w : kList) {
        alignas(16) BYTE b[128];
        memset(b, 0x77, sizeof b);
        for (int i = 0; i < w.size; ++i) b[i] = static_cast<BYTE>(1 + i % 64);
        if (w.msg == WM_HELP || w.msg == CB_GETCOMBOBOXINFO) *reinterpret_cast<DWORD*>(b) = w.size;
        memcpy(g_sent, b, sizeof b);
        g_hooks[0] = 0;
        g_now = &w;
        DWORD_PTR answer = 0;
        SendMessageTimeoutA(g_window, w.msg, w.wp, reinterpret_cast<LPARAM>(b), 0, 3000, &answer);
        g_now = nullptr;
        // Of what only goes to the window, Windows has the window change a copy.
        const bool back = w.msg == WM_NEXTMENU || w.msg == CB_GETCOMBOBOXINFO || w.msg == WM_GETMINMAXINFO || w.msg == WM_STYLECHANGING || w.msg == WM_SIZING ||
                          w.msg == WM_NCCALCSIZE || w.msg == WM_WINDOWPOSCHANGING || w.msg == WM_MEASUREITEM;
        printf("%s:%s, answer %d%s\n", w.name, g_hooks, static_cast<int>(answer),
               !back ? "" : b[4] == 0x25 && b[w.size - 1] == static_cast<BYTE>(0x21 + (w.size - 1) % 64) ? ", the sender has the changes" : ", the sender does NOT have the changes");
    }
    puts("a window that is made:");
    SetWindowsHookExA(WH_CALLWNDPROC, made, nullptr, GetCurrentThreadId());
    HWND h = CreateWindowExA(0, "Made", "", WS_POPUP, 11, 12, 130, 140, nullptr, nullptr, GetModuleHandleA(nullptr), reinterpret_cast<void*>(INT_PTR{77}));
    SetWindowPos(h, nullptr, 21, 22, 230, 240, SWP_NOZORDER | SWP_NOACTIVATE);
    HWND combo = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | CBS_DROPDOWN, 10, 10, 200, 120, h, nullptr, nullptr, nullptr);
    COMBOBOXINFO i = {};
    i.cbSize = sizeof i;
    const BOOL ok = GetComboBoxInfo(combo, &i);
    printf("GetComboBoxInfo: %d, the size %d, itself %d, its edit control %d, its list %d\n", ok, i.cbSize == sizeof i, i.hwndCombo == combo,
           i.hwndItem && GetParent(i.hwndItem) == combo, IsWindow(i.hwndList));
    i.cbSize -= 4;
    printf("  with a wrong size: %d, error %lu\n", GetComboBoxInfo(combo, &i), GetLastError());
    i.cbSize += 4;
    printf("  of no window: %d, error %lu\n", GetComboBoxInfo(nullptr, &i), GetLastError());
}
