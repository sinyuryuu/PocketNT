// The code page that text of ANSI programs is read in, font by font, where Windows is Chinese (the kernel runs with --acp 936): a Western
// font is no exception there, or a program that asks for Arial or Tahoma shows mojibake. A font of another script keeps its own.
#include <windows.h>

#include <cstdio>
#include <initializer_list>

int main() {
    HDC dc = CreateCompatibleDC(nullptr);
    const char *bytes = "\xd6\xd0\xb9\xfa";  // China in GBK, four letters with accents in 1252, four others in 1251
    for (const char *face : {"Arial", "Tahoma", "Times New Roman"})
        for (int charset : {ANSI_CHARSET, DEFAULT_CHARSET, OEM_CHARSET, RUSSIAN_CHARSET}) {
            HFONT font = CreateFontA(-40, 0, 0, 0, FW_NORMAL, 0, 0, 0, charset, 0, 0, 0, 0, face), old = static_cast<HFONT>(SelectObject(dc, font));
            SIZE a{}, chinese{}, western{}, russian{};
            GetTextExtentPoint32A(dc, bytes, 4, &a);
            GetTextExtentPoint32W(dc, L"\u4e2d\u56fd", 2, &chinese);
            GetTextExtentPoint32W(dc, L"\u00d6\u00d0\u00b9\u00fa", 4, &western);
            GetTextExtentPoint32W(dc, L"\u0426\u0420\u2116\u044a", 4, &russian);
            printf("%s, character set %d: %s\n", face, charset,
                   a.cx == chinese.cx ? "Chinese" : a.cx == western.cx ? "Western" : a.cx == russian.cx ? "Russian" : "something else");
            DeleteObject(SelectObject(dc, old));
        }
}
