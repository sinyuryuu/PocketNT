// Messages with pointers from one program to the windows of another: what arrives and what comes back.
#include <windows.h>

#include <cstdio>
#include <cstring>

// ---- the other program: a window with controls, and one that looks at what it gets ----

enum { kEdit = 1, kList, kCombo, kScroll, kMulti, kLooks };
struct Shared {  // the same for a 32-bit and a 64-bit program
    BYTE data[512];
    int answer;
    DWORD a, b;
    UINT msg;
    int wp, id, unicode;
};
static Shared* g_shared;

// Byte i of a structure on its way there, and on its way back
static BYTE there(int i) { return static_cast<BYTE>(1 + i % 64); }
static BYTE back(int i) { return static_cast<BYTE>(0x21 + i % 64); }

struct What {
    const char* name;
    UINT msg;
    WPARAM wp;
    int size;
};
#define W(m, wp, t) {#m, m, wp, sizeof(t)}
static const What kStructures[] = {
    W(WM_GETMINMAXINFO, 0, MINMAXINFO), W(WM_STYLECHANGING, 1, STYLESTRUCT), W(WM_STYLECHANGED, 1, STYLESTRUCT), W(WM_SIZING, 1, RECT), W(WM_MOVING, 0, RECT),
    W(WM_NCCALCSIZE, 0, RECT), W(WM_WINDOWPOSCHANGING, 0, WINDOWPOS), W(WM_WINDOWPOSCHANGED, 0, WINDOWPOS), W(WM_HELP, 0, HELPINFO), W(WM_GETDLGCODE, 9, MSG),
    W(WM_NEXTMENU, VK_LEFT, MDINEXTMENU), W(WM_DRAWITEM, 5, DRAWITEMSTRUCT), W(WM_MEASUREITEM, 5, MEASUREITEMSTRUCT), W(WM_DELETEITEM, 5, DELETEITEMSTRUCT),
    W(WM_COMPAREITEM, 5, COMPAREITEMSTRUCT), W(CB_GETCOMBOBOXINFO, 0, COMBOBOXINFO), W(CB_GETDROPPEDCONTROLRECT, 0, RECT), W(LB_GETITEMRECT, 0, RECT),
    W(EM_GETRECT, 0, RECT), W(EM_SETRECT, 0, RECT), W(EM_SETRECTNP, 0, RECT), W(SBM_SETSCROLLINFO, 0, SCROLLINFO), W(SBM_GETSCROLLINFO, 0, SCROLLINFO),
    W(SBM_GETSCROLLBARINFO, 0, SCROLLBARINFO), W(WM_MDIGETACTIVE, 0, BOOL), W(EM_SETTABSTOPS, 3, int[3]), W(LB_SETTABSTOPS, 3, int[3]),
};
static bool sized(UINT m) { return m == CB_GETCOMBOBOXINFO || m == SBM_SETSCROLLINFO || m == SBM_GETSCROLLINFO || m == SBM_GETSCROLLBARINFO || m == WM_HELP; }

// "two" and two characters that are not ASCII, but are in the code page of this Windows
static const wchar_t* special() {
    static wchar_t t[] = L"two \x4e2d\x6587";
    CPINFO i;
    if (const char c = static_cast<char>(0xE9); GetCPInfo(CP_ACP, &i) && i.MaxCharSize == 1 && MultiByteToWideChar(CP_ACP, 0, &c, 1, t + 4, 1) == 1) t[5] = t[4];
    return t;
}

static LRESULT CALLBACK looks(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (InSendMessage())
        for (const What& k : kStructures)
            if (k.msg == m) {
                BYTE* b = reinterpret_cast<BYTE*>(lp);
                if (IsBadReadPtr(b, k.size)) return 3;
                const int first = sized(m) ? 8 : 0;
                const bool right = b[first] == there(first) && b[first + 1] == there(first + 1);
                if (!IsBadWritePtr(b, k.size))
                    for (int i = first; i < k.size; ++i) b[i] = back(i);
                return right ? 1 : 2;
            }
    return DefWindowProcW(w, m, wp, lp);
}

static LRESULT CALLBACK main_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m == WM_APP) {  // the same message from inside
        Shared& s = *g_shared;
        HWND h = GetDlgItem(w, s.id);
        const bool two = s.msg == EM_GETSEL || s.msg == CB_GETEDITSEL;
        const WPARAM p = two ? reinterpret_cast<WPARAM>(&s.a) : s.wp;
        const LPARAM q = two ? reinterpret_cast<LPARAM>(&s.b) : reinterpret_cast<LPARAM>(s.data);
        s.answer = static_cast<int>(s.unicode ? SendMessageW(h, s.msg, p, q) : SendMessageA(h, s.msg, p, q));
        return 1;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static Shared* shared() {
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), "AcrossShared");
    return static_cast<Shared*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 0));
}

static int other() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    g_shared = shared();
    WNDCLASSW k = {};
    k.lpfnWndProc = looks;
    k.lpszClassName = L"AcrossLooks";
    RegisterClassW(&k);
    k.lpfnWndProc = main_proc;
    k.lpszClassName = L"AcrossMain";
    RegisterClassW(&k);
    HWND w = CreateWindowExW(0, L"AcrossMain", L"", WS_POPUP, 0, 0, 400, 400, nullptr, nullptr, nullptr, nullptr);
    auto make = [&](const wchar_t* name, DWORD style, int id) {
        return CreateWindowExW(0, name, L"", WS_CHILD | style, 10, 10, 200, 100, w, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    };
    SetWindowTextW(make(L"EDIT", 0, kEdit), L"first text");
    HWND l = make(L"LISTBOX", LBS_EXTENDEDSEL | LBS_HASSTRINGS | LBS_USETABSTOPS, kList), c = make(L"COMBOBOX", CBS_DROPDOWN, kCombo);
    const wchar_t* const kItems[] = {L"one", special(), L"three"};
    for (const wchar_t* t : kItems) {
        SendMessageW(l, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t));
        SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t));
    }
    SendMessageW(l, LB_SETSEL, TRUE, 0);
    SendMessageW(l, LB_SETSEL, TRUE, 2);
    SetScrollRange(make(L"SCROLLBAR", 0, kScroll), SB_CTL, 3, 77, FALSE);
    SetWindowTextW(make(L"EDIT", ES_MULTILINE, kMulti), L"line one\r\nline two\r\nline three");
    make(L"AcrossLooks", 0, kLooks);
    SetPropA(w, "ready", w);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) DispatchMessageW(&m);
    return 0;
}

// ---- this program ----

static char g_program[MAX_PATH];  // the other one, when it is not this one
static HWND g_main;
static PROCESS_INFORMATION g_other;
static bool g_wide;

static void start() {
    char me[MAX_PATH], line[MAX_PATH + 20];
    GetModuleFileNameA(nullptr, me, MAX_PATH);
    snprintf(line, sizeof line, "\"%s\" other", g_program[0] ? g_program : me);
    STARTUPINFOA si = {sizeof si};
    CreateProcessA(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &g_other);
    for (int i = 0; i < 500; ++i, Sleep(10))
        if ((g_main = FindWindowA("AcrossMain", nullptr)) && GetPropA(g_main, "ready")) return;
    puts("the other program did not start");
    ExitProcess(1);
}
// Whether the other program survived; otherwise there is a new one.
static void alive() {
    if (WaitForSingleObject(g_other.hProcess, 30) != WAIT_OBJECT_0) return;
    DWORD code = 0;
    GetExitCodeProcess(g_other.hProcess, &code);
    printf("    THE OTHER PROGRAM ENDED with %lx\n", code);
    start();
}
static bool send(int id, UINT m, WPARAM wp, LPARAM lp, DWORD_PTR* r) {
    *r = 0;
    HWND h = GetDlgItem(g_main, id);
    return g_wide ? SendMessageTimeoutW(h, m, wp, lp, 0, 3000, r) : SendMessageTimeoutA(h, m, wp, lp, 0, 3000, r);
}

static void text_in(const char* name, int id, UINT m, WPARAM wp, const wchar_t* text) {
    char narrow[100];
    WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, 100, nullptr, nullptr);
    DWORD_PTR r;
    const bool ok = send(id, m, wp, g_wide ? reinterpret_cast<LPARAM>(text) : reinterpret_cast<LPARAM>(narrow), &r);
    printf("  %s: %s %d\n", name, ok ? "answer" : "NO ANSWER", static_cast<int>(r));
    alive();
}
static void text_out(const char* name, int id, UINT m, WPARAM wp, int first = 0, const wchar_t* want = nullptr) {
    wchar_t b[100];
    for (wchar_t& c : b) c = g_wide ? L'#' : 0x2323;
    if (first) *reinterpret_cast<WORD*>(b) = static_cast<WORD>(first);
    DWORD_PTR r;
    const bool ok = send(id, m, wp, reinterpret_cast<LPARAM>(b), &r);
    if (want) {  // its bytes depend on the language of Windows
        char narrow[100];
        const int length = WideCharToMultiByte(CP_ACP, 0, want, -1, narrow, 100, nullptr, nullptr) - 1;
        const bool same = g_wide ? !lstrcmpW(b, want) : !memcmp(b, narrow, length + 1);
        printf("  %s: %s, the text is %s, its length %s\n", name, ok ? "answer" : "NO ANSWER", same ? "right" : "WRONG", static_cast<int>(r) == (g_wide ? lstrlenW(want) : length) ? "right" : "WRONG");
        return alive();
    }
    printf("  %s: %s %d, text", name, ok ? "answer" : "NO ANSWER", static_cast<int>(r));
    const int unit = g_wide ? 2 : 1, n = 14;
    for (int i = 0; i < n; ++i) {
        const unsigned v = unit == 2 ? b[i] : reinterpret_cast<BYTE*>(b)[i];
        if (v == '#' || (m == EM_GETLINE && i == static_cast<int>(r))) break;  // that one has no end of its own
        printf(v > 32 && v < 127 ? " %c" : " %x", v);
    }
    puts("");
    alive();
}
// A structure or numbers that come back: the same as for the program itself
static void out(const char* name, int id, UINT m, WPARAM wp, int size, DWORD first = 0, DWORD second = 0) {
    BYTE b[512];
    memset(b, 0x77, sizeof b);
    if (first) memcpy(b, &first, 4);
    if (second) memcpy(b + 4, &second, 4);
    Shared& s = *g_shared;
    memcpy(s.data, b, sizeof b);
    s.msg = m, s.wp = static_cast<int>(wp), s.id = id, s.unicode = g_wide;
    DWORD_PTR r, done;
    const bool ok = send(id, m, wp, reinterpret_cast<LPARAM>(b), &r);
    alive();
    SendMessageTimeoutW(g_main, WM_APP, 0, 0, 0, 3000, &done);
    int changed = 0;
    for (int i = 0; i < size; ++i) changed += b[i] != (i < 4 && first ? reinterpret_cast<BYTE*>(&first)[i] : i >= 4 && i < 8 && second ? reinterpret_cast<BYTE*>(&second)[i - 4] : 0x77);
    printf("  %s: %s, the answer is %s, %s\n", name, ok ? "came" : "NO ANSWER", static_cast<int>(r) == static_cast<int>(s.answer) ? "right" : "WRONG",
           !memcmp(b, s.data, size) ? (changed ? "the data is right" : "nothing changed, as inside") : changed ? "the data is WRONG" : "NO DATA came back");
}
static void two(const char* name, int id, UINT m) {
    DWORD a = 0x7777, b = 0x7777;
    DWORD_PTR r, done;
    const bool ok = send(id, m, reinterpret_cast<WPARAM>(&a), reinterpret_cast<LPARAM>(&b), &r);
    alive();
    Shared& s = *g_shared;
    s.msg = m, s.id = id, s.unicode = g_wide, s.a = s.b = 0x7777;
    SendMessageTimeoutW(g_main, WM_APP, 0, 0, 0, 3000, &done);
    printf("  %s: %s, the numbers are %s (%lx %lx)\n", name, ok ? "came" : "NO ANSWER",
           a == s.a && b == s.b ? "right" : "WRONG", a, b);
}

// Messages that nobody waits for: those with pointers are refused, whoever's window it is.
static int g_got;
static LRESULT CALLBACK counts(HWND w, UINT m, WPARAM wp, LPARAM lp) { return ++g_got, m == WM_NCCREATE; }
template <class F>
static void refused(const char* name, F f) {
    printf("  %s:", name);
    for (int m = 1, from = 0; m <= WM_USER; ++m) {
        const bool no = m < WM_USER && f(m);
        if (no && !from) from = m;
        if (!no && from) printf(from == m - 1 ? " %x" : " %x-%x", from, m - 1), from = 0;
        MSG x;
        while (PeekMessageA(&x, nullptr, 0, 0, PM_REMOVE)) {}
    }
    puts("");
}
// A 32-bit user32 finds the structures of two of them wrong before the kernel is asked.
static bool is_refused(UINT m, BOOL ok) { return !ok && (GetLastError() == ERROR_MESSAGE_SYNC_ONLY || m == 0x38 || m == WM_HELP); }
static void without_answer() {
    WNDCLASSA k = {};
    k.lpfnWndProc = counts;
    k.lpszClassName = "AcrossCounts";
    RegisterClassA(&k);
    HWND w = CreateWindowA("AcrossCounts", "", WS_POPUP, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    static BYTE data[4096];
    static bool no[WM_USER];
    refused("PostMessage", [&](UINT m) {
        memset(data, 0, sizeof data);
        SetLastError(0);
        return no[m] = is_refused(m, PostMessageA(w, m, 0, reinterpret_cast<LPARAM>(data)));
    });
    refused("PostMessage without a pointer", [&](UINT m) { return SetLastError(0), is_refused(m, PostMessageA(w, m, 0, 0)); });
    int sent = 0, called = 0;
    for (UINT m = 1; m < WM_USER; ++m) {
        if (!no[m]) continue;
        memset(data, 0, sizeof data);
        g_got = 0;
        sent += SendNotifyMessageA(w, m, 0, reinterpret_cast<LPARAM>(data)) || g_got;
        g_got = 0;
        called += SendMessageCallbackA(w, m, 0, reinterpret_cast<LPARAM>(data), nullptr, 0) || g_got;
    }
    printf("  of these SendNotifyMessage sends %d, SendMessageCallback %d\n", sent, called);
    SetLastError(0);
    const BOOL posted = PostMessageA(GetDlgItem(g_main, kLooks), WM_GETTEXT, 20, reinterpret_cast<LPARAM>(data));
    printf("  PostMessage of WM_GETTEXT to another program: %d, error %lu\n", posted, GetLastError());
    SetLastError(0);
    const BOOL noted = SendNotifyMessageA(GetDlgItem(g_main, kLooks), WM_GETTEXT, 20, reinterpret_cast<LPARAM>(data));
    printf("  SendNotifyMessage of it: %d, error %lu\n", noted, GetLastError());
    alive();
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && !strcmp(argv[1], "other")) return other();
    if (argc > 1) strcpy(g_program, argv[1]);
    g_shared = shared();
    start();
    puts("structures");
    for (const What& k : kStructures) {
        BYTE b[256];
        memset(b, 0x77, sizeof b);
        for (int i = 0; i < k.size; ++i) b[i] = there(i);
        if (sized(k.msg)) *reinterpret_cast<DWORD*>(b) = k.size, *reinterpret_cast<DWORD*>(b + 4) = 0x1F;
        DWORD_PTR r;
        SetLastError(0);
        const bool ok = send(kLooks, k.msg, k.wp, reinterpret_cast<LPARAM>(b), &r);
        const DWORD e = GetLastError();
        const char* came = r == 1 ? "arrives" : r == 2 ? "arrives WRONG" : r == 3 ? "arrives unreadable" : "?";
        const int last = k.size - 1;
        printf("  %s: ", k.name);
        if (ok) printf("%s, %s\n", came, b[last] == back(last) ? "comes back changed" : b[last] == there(last) ? "the sender's stays" : "the sender's is BROKEN");
        else printf("not sent, error %lu\n", e);
        alive();
    }
    for (int wide = 0; wide < 2; ++wide) {
        g_wide = wide;
        puts(wide ? "controls, Unicode" : "controls, ANSI");
        text_out("WM_GETTEXT", kEdit, WM_GETTEXT, 20);
        text_in("WM_SETTEXT", kEdit, WM_SETTEXT, 0, L"new text");
        out("EM_GETRECT", kEdit, EM_GETRECT, 0, sizeof(RECT));
        two("EM_GETSEL", kEdit, EM_GETSEL);
        text_out("EM_GETLINE", kMulti, EM_GETLINE, 1, 40);
        text_in("EM_REPLACESEL", kMulti, EM_REPLACESEL, 0, L"x\x4e2d");
        text_out("LB_GETTEXT", kList, LB_GETTEXT, wide ? 2 : 1, 0, special());  // the first time put one before it
        out("LB_GETITEMRECT", kList, LB_GETITEMRECT, 1, sizeof(RECT));
        out("LB_GETSELITEMS", kList, LB_GETSELITEMS, 2, 8);
        text_in("LB_FINDSTRING", kList, LB_FINDSTRING, static_cast<WPARAM>(-1), L"thr");
        text_in("LB_FINDSTRINGEXACT", kList, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), special());
        text_in("LB_ADDSTRING", kList, LB_ADDSTRING, 0, L"four");
        text_in("LB_INSERTSTRING", kList, LB_INSERTSTRING, 0, L"zero");
        text_out("CB_GETLBTEXT", kCombo, CB_GETLBTEXT, 1, 0, special());
        out("CB_GETDROPPEDCONTROLRECT", kCombo, CB_GETDROPPEDCONTROLRECT, 0, sizeof(RECT));
        two("CB_GETEDITSEL", kCombo, CB_GETEDITSEL);
        text_in("CB_FINDSTRINGEXACT", kCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), L"three");
        text_in("CB_SELECTSTRING", kCombo, CB_SELECTSTRING, static_cast<WPARAM>(-1), L"tw");
        text_in("CB_ADDSTRING", kCombo, CB_ADDSTRING, 0, L"four");
        out("SBM_GETSCROLLINFO", kScroll, SBM_GETSCROLLINFO, 0, sizeof(SCROLLINFO), sizeof(SCROLLINFO), SIF_RANGE | SIF_POS | SIF_PAGE);
        out("SBM_GETSCROLLBARINFO", kScroll, SBM_GETSCROLLBARINFO, 0, sizeof(SCROLLBARINFO), sizeof(SCROLLBARINFO));
        out("CB_GETCOMBOBOXINFO", kCombo, CB_GETCOMBOBOXINFO, 0, sizeof(COMBOBOXINFO), sizeof(COMBOBOXINFO));
    }
    puts("without an answer");
    without_answer();
    puts("functions");
    COMBOBOXINFO i = {sizeof i};
    HWND c = GetDlgItem(g_main, kCombo);
    const BOOL ok = GetComboBoxInfo(c, &i);
    printf("  GetComboBoxInfo: %d, itself %d, its edit control %d, its list %d\n", ok, i.hwndCombo == c, i.hwndItem && GetParent(i.hwndItem) == c, IsWindow(i.hwndList));
    alive();
    printf("  GetListBoxInfo: %lu\n", GetListBoxInfo(GetDlgItem(g_main, kList)));
    char t[40] = "";
    printf("  GetWindowText of another program's control: %d", GetWindowTextA(GetDlgItem(g_main, kEdit), t, 40));
    printf(" '%s'\n", t);
    alive();
    PostMessageA(g_main, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(g_other.hProcess, 3000)) TerminateProcess(g_other.hProcess, 9);
}
