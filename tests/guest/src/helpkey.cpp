// The help key: F1 comes as a key and as WM_KEYF1, and DefWindowProc makes that WM_HELP, for the window and those around it
#include <windows.h>

#include <cstdio>

constexpr UINT kKeyF1 = 0x4D;
static HWND g_owner, g_popup, g_child, g_deep;
static int g_depth;
static bool g_say, g_pass = true;

static const char* who(HWND w) { return w == g_owner ? "owner" : w == g_popup ? "popup" : w == g_child ? "child" : w == g_deep ? "grandchild" : "another"; }

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (!g_say || (m != WM_HELP && m != kKeyF1 && m != WM_KEYDOWN && m != WM_KEYUP)) return DefWindowProcA(w, m, wp, lp);
    printf("  %*s%s gets %s", g_depth * 2, "", who(w), m == WM_HELP ? "WM_HELP" : m == kKeyF1 ? "WM_KEYF1" : m == WM_KEYDOWN ? "WM_KEYDOWN" : "WM_KEYUP");
    if (m == WM_HELP) {
        const auto& h = *reinterpret_cast<HELPINFO*>(lp);
        printf(" the size %d type %d id %d of %s, context %d", h.cbSize == sizeof h, h.iContextType, h.iCtrlId, who(static_cast<HWND>(h.hItemHandle)), static_cast<int>(h.dwContextId));
    } else {
        printf(" %x", static_cast<int>(wp));
    }
    puts("");
    if (!g_pass) return 5;
    ++g_depth;
    const LRESULT r = DefWindowProcA(w, m, wp, lp);
    --g_depth;
    return r;
}

static HWND make(DWORD style, HWND parent, int id) {
    return CreateWindowExA(0, "HelpKey", "", style | WS_VISIBLE, 1, 2, 200, 200, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
}
static void tell(const char* what, HWND w, UINT m, LPARAM lp) {
    puts(what);
    g_say = true;
    printf("  answer %d\n", static_cast<int>(DefWindowProcA(w, m, 0, lp)));
    g_say = false;
}

int main(int argc, char**) {
    WNDCLASSA k = {};
    k.lpfnWndProc = proc;
    k.lpszClassName = "HelpKey";
    RegisterClassA(&k);
    g_owner = make(WS_POPUP, nullptr, 0);
    g_popup = make(WS_POPUP, g_owner, 0);
    g_child = make(WS_CHILD, g_popup, 55);
    g_deep = make(WS_CHILD, g_child, 66);
    tell("no help numbers", g_deep, kKeyF1, 0);
    printf("set: %d\n", SetWindowContextHelpId(g_owner, 99));
    tell("the owner has one", g_deep, kKeyF1, 0);
    SetWindowContextHelpId(g_popup, 88);
    tell("the popup has one", g_deep, kKeyF1, 0);
    SetWindowContextHelpId(g_deep, 77);
    tell("the window itself has one", g_deep, kKeyF1, 0);
    printf("numbers: %lu %lu %lu %lu\n", GetWindowContextHelpId(g_owner), GetWindowContextHelpId(g_popup), GetWindowContextHelpId(g_child), GetWindowContextHelpId(g_deep));
    SetLastError(0);
    printf("no window: %d, error %lu", SetWindowContextHelpId(nullptr, 1), GetLastError());
    SetLastError(0);
    printf("; %lu, error %lu\n", GetWindowContextHelpId(nullptr), GetLastError());
    tell("for a popup", g_popup, kKeyF1, 0);
    g_pass = false;
    tell("answered by the window", g_deep, kKeyF1, 0);
    g_pass = true;
    HELPINFO h = {sizeof h, HELPINFO_WINDOW, 7, g_child, 8, {1, 2}};
    tell("WM_HELP that somebody sent", g_child, WM_HELP, reinterpret_cast<LPARAM>(&h));
    if (argc > 1) return 0;  // without a desktop that gets keys
    SetForegroundWindow(g_popup);
    SetFocus(g_deep);
    g_say = true;
    static const int kKeys[][2] = {{0, VK_F1}, {0, VK_F2}};
    for (const auto& key : kKeys) {
        printf("F%d is pressed\n", key[1] - VK_F1 + 1);
        keybd_event(static_cast<BYTE>(key[1]), 0, 0, 0);
        keybd_event(static_cast<BYTE>(key[1]), 0, KEYEVENTF_KEYUP, 0);
        MSG m;
        for (int i = 0; i < 20; ++i, Sleep(10))
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    }
}
