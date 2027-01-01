// Which formats there are while a program has the clipboard open, and those that Windows makes of them once it is closed.
// A rich edit control gives its text by OLE, which puts only those there that are not there yet.
#include <windows.h>
#include <richedit.h>
#include <cstdio>

static void list(const char* when) {
    printf("  %s:", when);
    for (UINT f = 0; (f = EnumClipboardFormats(f)) != 0;) printf(" %u", f);
    printf(", %d. There is", CountClipboardFormats());
    for (const UINT f : {1u, 2u, 7u, 8u, 13u, 16u, 17u})
        if (IsClipboardFormatAvailable(f)) printf(" %u", f);
    printf("\n");
}

static void text(const char* what) {
    printf("%s:", what);
    const HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t* t = h ? static_cast<wchar_t*>(GlobalLock(h)) : L"";
    while (*t) printf(" %x", *t++);
    if (h) GlobalUnlock(h);
    else printf(" none, error %lu", GetLastError());
    printf("\n");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HWND w = CreateWindowW(L"STATIC", L"", WS_OVERLAPPED, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    const UINT sets[][3] = {{CF_TEXT}, {CF_UNICODETEXT}, {CF_OEMTEXT}, {CF_DIB}, {CF_BITMAP}, {CF_DIB, CF_UNICODETEXT}, {777, CF_TEXT, CF_DIBV5}, {CF_LOCALE, CF_TEXT}, {777}};
    for (const auto& s : sets) {
        OpenClipboard(w);
        EmptyClipboard();
        const DWORD before = GetClipboardSequenceNumber();
        printf("given:");
        for (const UINT f : s)
            if (f) printf(" %u", f), SetClipboardData(f, nullptr);
        printf("\n");
        list("open");
        CloseClipboard();
        OpenClipboard(w);
        list("closed");
        CloseClipboard();
        printf("  the number: +%lu\n", GetClipboardSequenceNumber() - before);
    }

    OpenClipboard(w);
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 8);
    lstrcpyA(static_cast<char*>(GlobalLock(g)), "ansi");
    GlobalUnlock(g);
    SetClipboardData(CF_TEXT, g);
    text("open");
    CloseClipboard();
    OpenClipboard(w);
    text("closed");
    CloseClipboard();

    OleInitialize(nullptr);
    for (const wchar_t* dll : {L"msftedit.dll", L"riched20.dll"}) {
        LoadLibraryW(dll);
        HWND e = CreateWindowW(dll[0] == L'm' ? L"RICHEDIT50W" : L"RichEdit20W", L"\u00fc \u4f60 \u0411 \u05d0", WS_CHILD | ES_MULTILINE, 0, 0, 9, 9, w, nullptr, nullptr, nullptr);
        SendMessageW(e, EM_SETSEL, 0, -1);
        SendMessageW(e, WM_COPY, 0, 0);
        OpenClipboard(w);
        text("rich edit");
        CloseClipboard();
    }
}
