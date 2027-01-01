// WM_NOTIFYFORMAT: whether a window wants the notifications of its controls as ANSI or as Unicode. It depends on how the window was
// made, not on its class or its procedure. A tree view of a Delphi program asks for the text of its items with them.
#define _WIN32_IE 0x0600
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static LRESULT CALLBACK proc_a(HWND w, UINT m, WPARAM wp, LPARAM lp) { return DefWindowProcA(w, m, wp, lp); }
static LRESULT CALLBACK proc_w(HWND w, UINT m, WPARAM wp, LPARAM lp) { return DefWindowProcW(w, m, wp, lp); }

static void show(const char* what, HWND w) {
    printf("%s: DefWindowProc A %d, W %d, again %d\n", what, (int)DefWindowProcA(w, WM_NOTIFYFORMAT, 0, NF_QUERY),
           (int)DefWindowProcW(w, WM_NOTIFYFORMAT, 0, NF_QUERY), (int)DefWindowProcA(w, WM_NOTIFYFORMAT, 0, NF_REQUERY));
}

static int g_a, g_w;
static bool g_ansi;
static LRESULT CALLBACK parent(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NOTIFY) {
        const UINT code = ((NMHDR*)lp)->code;
        if (code == TVN_GETDISPINFOA) {
            g_a++;
            TVITEMA& item = ((NMTVDISPINFOA*)lp)->item;
            if (item.mask & TVIF_TEXT) lstrcpynA(item.pszText, "the ANSI text", item.cchTextMax);
            return 0;
        }
        if (code == TVN_GETDISPINFOW) {
            g_w++;
            TVITEMW& item = ((NMTVDISPINFOW*)lp)->item;
            if (item.mask & TVIF_TEXT) lstrcpynW(item.pszText, L"the Unicode text", item.cchTextMax);
            return 0;
        }
    }
    return g_ansi ? DefWindowProcA(w, m, wp, lp) : DefWindowProcW(w, m, wp, lp);
}

static WNDPROC g_tree;
static LRESULT CALLBACK own_tree(HWND w, UINT m, WPARAM wp, LPARAM lp) { return CallWindowProcA(g_tree, w, m, wp, lp); }

static void tree(const char* what, bool ansi, bool own) {
    g_a = g_w = 0;
    g_ansi = ansi;
    HINSTANCE i = GetModuleHandleA(nullptr);
    HWND p = ansi ? CreateWindowExA(0, "ParentA", "", WS_OVERLAPPEDWINDOW, 0, 0, 300, 300, nullptr, nullptr, i, nullptr)
                  : CreateWindowExW(0, L"ParentW", L"", WS_OVERLAPPEDWINDOW, 0, 0, 300, 300, nullptr, nullptr, i, nullptr);
    HWND t = CreateWindowExA(0, own ? "OwnTree" : WC_TREEVIEWA, "", WS_CHILD | WS_VISIBLE, 0, 0, 200, 200, p, nullptr, i, nullptr);
    TVINSERTSTRUCTA s = {};
    s.hParent = TVI_ROOT;
    s.hInsertAfter = TVI_LAST;
    s.item.mask = TVIF_TEXT;
    s.item.pszText = LPSTR_TEXTCALLBACKA;
    char text[40] = "";
    TVITEMA q = {};
    q.mask = TVIF_TEXT;
    q.hItem = (HTREEITEM)SendMessageA(t, TVM_INSERTITEMA, 0, (LPARAM)&s);
    q.pszText = text;
    q.cchTextMax = sizeof text;
    SendMessageA(t, TVM_GETITEMA, 0, (LPARAM)&q);
    printf("%s: asks for ANSI %d, for Unicode %d: '%s'\n", what, g_a != 0, g_w != 0, text);
    DestroyWindow(p);
}

int main() {
    HINSTANCE i = GetModuleHandleA(nullptr);
    WNDCLASSA a = {};
    a.hInstance = i;
    a.lpfnWndProc = proc_a;
    a.lpszClassName = "ClassA";
    RegisterClassA(&a);
    a.lpfnWndProc = parent;
    a.lpszClassName = "ParentA";
    RegisterClassA(&a);
    WNDCLASSW w = {};
    w.hInstance = i;
    w.lpfnWndProc = proc_w;
    w.lpszClassName = L"ClassW";
    RegisterClassW(&w);
    w.lpfnWndProc = parent;
    w.lpszClassName = L"ParentW";
    RegisterClassW(&w);

    HWND aa = CreateWindowExA(0, "ClassA", "", 0, 0, 0, 9, 9, nullptr, nullptr, i, nullptr), aw = CreateWindowExW(0, L"ClassA", L"", 0, 0, 0, 9, 9, nullptr, nullptr, i, nullptr);
    HWND wa = CreateWindowExA(0, "ClassW", "", 0, 0, 0, 9, 9, nullptr, nullptr, i, nullptr), ww = CreateWindowExW(0, L"ClassW", L"", 0, 0, 0, 9, 9, nullptr, nullptr, i, nullptr);
    show("ANSI class, ANSI window", aa);
    show("ANSI class, Unicode window", aw);
    show("Unicode class, ANSI window", wa);
    show("Unicode class, Unicode window", ww);
    SetWindowLongPtrW(aa, GWLP_WNDPROC, (LONG_PTR)proc_w);
    show("ANSI window, now with a Unicode procedure", aa);
    SetWindowLongPtrA(ww, GWLP_WNDPROC, (LONG_PTR)proc_a);
    show("Unicode window, now with an ANSI procedure", ww);
    show("ANSI button", CreateWindowExA(0, "BUTTON", "", WS_CHILD, 0, 0, 9, 9, aw, nullptr, i, nullptr));
    show("Unicode button", CreateWindowExW(0, L"BUTTON", L"", WS_CHILD, 0, 0, 9, 9, aa, nullptr, i, nullptr));
    show("ANSI window for messages", CreateWindowExA(0, "ClassA", "", 0, 0, 0, 9, 9, HWND_MESSAGE, nullptr, i, nullptr));
    struct { DLGTEMPLATE t; WORD rest[6]; } dialog = {};
    show("ANSI dialog", CreateDialogIndirectParamA(i, &dialog.t, nullptr, nullptr, 0));
    show("Unicode dialog", CreateDialogIndirectParamW(i, &dialog.t, nullptr, nullptr, 0));

    INITCOMMONCONTROLSEX e = {sizeof e, ICC_TREEVIEW_CLASSES};
    InitCommonControlsEx(&e);
    WNDCLASSA c = {};
    if (!GetClassInfoA(nullptr, WC_TREEVIEWA, &c)) GetClassInfoA(i, WC_TREEVIEWA, &c);
    g_tree = c.lpfnWndProc;
    c.style &= ~CS_GLOBALCLASS;
    c.hInstance = i;
    c.lpfnWndProc = own_tree;
    c.lpszClassName = "OwnTree";
    RegisterClassA(&c);
    tree("tree in an ANSI window", true, false);
    tree("own class of the tree, as Delphi makes it", true, true);
    tree("tree in a Unicode window", false, false);
}
