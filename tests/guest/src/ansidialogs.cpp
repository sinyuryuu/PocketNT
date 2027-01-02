// Dialogs and MDI clients of ANSI and Unicode programs: of which kind they are, and that the procedures that programs of both kinds get for
// them can be called, each with text of its kind, and are not only handles for CallWindowProc.
#include <windows.h>
#include <stdio.h>

static INT_PTR CALLBACK nothing(HWND, UINT, WPARAM, LPARAM) { return FALSE; }

static void say(const char* what, HWND h) {
    const auto narrow = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(h, GWLP_WNDPROC)), wide = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(h, GWLP_WNDPROC));
    auto callable = [](WNDPROC p) {
        MEMORY_BASIC_INFORMATION code = {};
        VirtualQuery(reinterpret_cast<void*>(p), &code, sizeof code);
        return code.State == MEM_COMMIT;
    };
    printf("%s: Unicode %d, procedures that can be called %d %d, %s\n", what, IsWindowUnicode(h), callable(narrow), callable(wide), narrow == wide ? "the same" : "two");
    if (narrow == wide) return;  // it takes only one kind of text
    if (callable(narrow)) {
        char text[20] = "";
        narrow(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>("abc"));
        narrow(h, WM_GETTEXT, 20, reinterpret_cast<LPARAM>(text));
        printf("  text through that for ANSI: %s\n", text);
    }
    if (callable(wide)) {
        wchar_t text[20] = L"";
        wide(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"def"));
        wide(h, WM_GETTEXT, 20, reinterpret_cast<LPARAM>(text));
        printf("  text through that for Unicode: %ls\n", text);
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
    // A class that has DefWindowProc itself still makes windows.
    WNDCLASSA ca = {};
    ca.lpfnWndProc = DefWindowProcA, ca.hInstance = i, ca.lpszClassName = "PntOwnA";
    WNDCLASSW cw = {};
    cw.lpfnWndProc = DefWindowProcW, cw.hInstance = i, cw.lpszClassName = L"PntOwnW";
    RegisterClassA(&ca), RegisterClassW(&cw);
    HWND da = CreateWindowExA(0, "PntOwnA", "abc", 0, 0, 0, 50, 50, nullptr, nullptr, i, nullptr), dw = CreateWindowExW(0, L"PntOwnW", L"def", 0, 0, 0, 50, 50, nullptr, nullptr, i, nullptr);
    char text[2][20] = {};
    GetWindowTextA(da, text[0], 20), GetWindowTextA(dw, text[1], 20);
    printf("windows of DefWindowProc: %s %s\n", text[0], text[1]);
}
