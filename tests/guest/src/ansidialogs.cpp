// Dialogs and MDI clients of ANSI and Unicode programs: of which kind they are, and that the procedure that a program gets for them is
// one that it can call, not only a handle for CallWindowProc.
#include <windows.h>
#include <stdio.h>

static INT_PTR CALLBACK nothing(HWND, UINT, WPARAM, LPARAM) { return FALSE; }

static void say(const char* what, HWND h) {
    const bool wide = IsWindowUnicode(h);
    const auto proc = reinterpret_cast<WNDPROC>(wide ? GetWindowLongPtrW(h, GWLP_WNDPROC) : GetWindowLongPtrA(h, GWLP_WNDPROC));
    MEMORY_BASIC_INFORMATION code = {};
    VirtualQuery(reinterpret_cast<void*>(proc), &code, sizeof code);
    printf("%s: Unicode %d, a procedure that can be called %d\n", what, wide, code.State == MEM_COMMIT);
    if (code.State != MEM_COMMIT) return;
    if (wide) {
        wchar_t text[20] = L"";
        proc(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"abc"));
        proc(h, WM_GETTEXT, 20, reinterpret_cast<LPARAM>(text));
        printf("  text through it: %ls\n", text);
    } else {
        char text[20] = "";
        proc(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>("abc"));
        proc(h, WM_GETTEXT, 20, reinterpret_cast<LPARAM>(text));
        printf("  text through it: %s\n", text);
    }
}

int main() {
    HINSTANCE i = GetModuleHandleA(nullptr);
    alignas(4) static WORD space[64];
    auto* dialog = reinterpret_cast<DLGTEMPLATE*>(space);
    dialog->style = WS_POPUP | WS_CAPTION;
    dialog->cx = dialog->cy = 50;
    HWND a = CreateDialogIndirectParamA(i, dialog, nullptr, nothing, 0), w = CreateDialogIndirectParamW(i, dialog, nullptr, nothing, 0);
    say("a dialog of CreateDialogA", a);
    say("a dialog of CreateDialogW", w);
    CLIENTCREATESTRUCT client = {};
    say("an MDI client of CreateWindowExA", CreateWindowExA(0, "MDICLIENT", "", WS_CHILD, 0, 0, 50, 50, a, nullptr, i, &client));
    say("an MDI client of CreateWindowExW", CreateWindowExW(0, L"MDICLIENT", L"", WS_CHILD, 0, 0, 50, 50, a, nullptr, i, &client));
}
