// An ANSI caller with less room than the text needs must not get a lead byte by itself.
#include <windows.h>
#include <cstdio>
#include <cstring>

static bool caption() {
    NONCLIENTMETRICSW m{};
    m.cbSize = sizeof m;
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0)) return false;
    if (GetSystemDefaultUILanguage() != 0x412 || GetACP() != 949) return m.lfCaptionFont.lfFaceName[0] != 0;
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = CreateFontIndirectW(&m.lfCaptionFont);
    HGDIOBJ old = SelectObject(dc, font);
    bool ok = old && GetTextCharset(dc) == HANGUL_CHARSET;
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteDC(dc);
    return ok;
}

static bool complete() {
    const UINT cp = GetACP();
    wchar_t text[] = L"a?z";
    text[1] = cp == 949 ? 0xD55C : cp == 932 ? 0x3042 : cp == 936 || cp == 950 || cp == 65001 ? 0x4E2D : L'b';
    HWND w = CreateWindowW(L"EDIT", text, WS_POPUP, 0, 0, 100, 30, nullptr, nullptr, nullptr, nullptr);
    if (!w) return false;
    char full[16] = {};
    int bytes = WideCharToMultiByte(cp, 0, text, 3, full, sizeof full, nullptr, nullptr);
    bool ok = bytes >= 3;
    for (int room = 1; room <= bytes + 1; ++room) {
        char buf[20];
        memset(buf, '#', sizeof buf);
        int got = static_cast<int>(SendMessageA(w, WM_GETTEXT, room, reinterpret_cast<LPARAM>(buf)));
        // One ASCII byte on each side of the middle character, plus a terminator.
        int want = room == 1 ? 0 : room < bytes ? 1 : room - 1;
        if (got != want || memcmp(buf, full, want) || buf[want] || buf[room] != '#') ok = false;
    }
    DestroyWindow(w);
    return ok;
}

int main() {
    printf("caption charset: %d\n", caption());
    printf("complete characters: %d\n", complete());
}
