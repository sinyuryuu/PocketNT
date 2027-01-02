// Other pictures for Windows' own cursors: SetSystemCursor, and what Control Panel > Mouse does, which writes the setting and calls
// SystemParametersInfo(SPI_SETCURSORS). The cursor stays the same one. The settings are put back.
#include <initializer_list>

#include <stdio.h>
#include <windows.h>

namespace {

DWORD sum(HCURSOR cursor) {
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), 64, -64, 1, 32}};
    DWORD* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    for (int i = 0; i < 64 * 64; ++i) bits[i] = 0x808080;
    DrawIconEx(dc, 0, 0, cursor, 0, 0, 0, nullptr, DI_NORMAL);
    GdiFlush();
    DWORD all = 2166136261u;
    for (int i = 0; i < 64 * 64; ++i) all = (all ^ (bits[i] & 0xFFFFFF)) * 16777619u;
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return all;
}

HCURSOR arrow() { return LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); }
HCURSOR cross() { return LoadCursorW(nullptr, MAKEINTRESOURCEW(32515)); }
HCURSOR from_file(const wchar_t* path) { return static_cast<HCURSOR>(LoadImageW(nullptr, path, IMAGE_CURSOR, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE)); }

void set(const wchar_t* value) { RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"Arrow", REG_EXPAND_SZ, value, (lstrlenW(value) + 1) * 2); }

}  // namespace

int main() {
    HCURSOR was = arrow();
    const DWORD before = sum(was);
    HCURSOR given = static_cast<HCURSOR>(CopyIcon(cross()));
    printf("SetSystemCursor: %d\n", SetSystemCursor(given, 32512));
    ICONINFO info;
    printf("the arrow is %s, with the picture of %s; the one given is %s\n", arrow() == was ? "the same cursor" : "another cursor", sum(arrow()) == sum(cross()) ? "the cross" : "something else",
           GetIconInfo(given, &info) ? "still there" : "gone");
    HCURSOR other = static_cast<HCURSOR>(CopyIcon(cross()));
    printf("a number that is none: %d; one of those for scrolling: %d\n", SetSystemCursor(other, 32500), SetSystemCursor(other, 32652));
    printf("SPI_SETCURSORS: %d, and the arrow is %s\n", SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0), sum(arrow()) == before ? "as before" : "another");

    wchar_t kept[400]{};
    DWORD size = sizeof kept - 2;
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"Arrow", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, kept, &size);
    for (const wchar_t* file : {L"C:\\Windows\\Cursors\\larrow.cur", L"%SystemRoot%\\cursors\\aero_busy.ani", L"%SystemRoot%\\cursors\\arrow_r.cur", L"C:\\Windows\\Cursors\\none.cur", L""}) {
        set(file);
        const DWORD still = sum(arrow());
        SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, SPIF_SENDCHANGE);
        wchar_t path[400];
        ExpandEnvironmentStringsW(file, path, 400);
        HCURSOR wanted = *path && !wcsstr(path, L"none") ? from_file(path) : static_cast<HCURSOR>(LoadImageW(GetModuleHandleW(L"user32"), MAKEINTRESOURCEW(100), IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE));
        printf("\"%ls\": %s, the same cursor: %d%s\n", file, sum(arrow()) == sum(wanted) ? "its picture" : "another picture", arrow() == was, still == sum(arrow()) ? " (no change)" : "");
    }
    set(kept);
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, SPIF_SENDCHANGE);
    printf("put back: %s\n", sum(arrow()) == before ? "as before" : "another");
}
