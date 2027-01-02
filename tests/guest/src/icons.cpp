// Icons that a program makes and destroys leave nothing behind: Windows takes the bitmaps that they are made of.
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <initializer_list>

static DWORD count() { return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS); }

template <class F>
static void often(const char* what, F f) {
    const bool first = f();
    const DWORD before = count();
    for (int i = 0; i < 50; ++i) f();
    const DWORD after = count();
    printf("%s: %s, %s\n", what, first ? "done" : "failed", after < before + 10 ? "nothing stays" : "bitmaps stay");
}

static HICON from_file(int size) {
    HICON icon = nullptr;
    UINT id;
    PrivateExtractIconsW(L"C:\\Windows\\System32\\shell32.dll", 3, size, size, &icon, &id, 1, 0);
    return icon;
}

int main() {
    HBITMAP one = CreateBitmap(16, 16, 1, 1, nullptr);
    const DWORD with = count();
    DeleteObject(one);
    printf("a bitmap counts: %s\n", count() == with - 1 ? "yes" : "no");

    often("a large icon of a file", [] {
        HICON i = from_file(256);
        return i && DestroyIcon(i);
    });
    HICON icon = from_file(48);
    often("a copy", [&] {
        HICON i = CopyIcon(icon);
        return i && DestroyIcon(i);
    });
    often("a copy of another size", [&] {
        HICON i = static_cast<HICON>(CopyImage(icon, IMAGE_ICON, 20, 20, 0));
        return i && DestroyIcon(i);
    });
    often("one of bitmaps", [&] {
        ICONINFO info;
        if (!GetIconInfo(icon, &info)) return false;
        HICON i = CreateIconIndirect(&info);
        // These are the program's own, and still there.
        const bool own = DeleteObject(info.hbmColor) && DeleteObject(info.hbmMask);
        return own && i && DestroyIcon(i);
    });
    often("a cursor", [] {
        BYTE a[128], x[128];
        FillMemory(a, sizeof a, 0xFF);
        ZeroMemory(x, sizeof x);
        HCURSOR c = CreateCursor(nullptr, 1, 1, 32, 32, a, x);
        return c && DestroyCursor(c);
    });
    often("drawn", [&] {
        HDC dc = GetDC(nullptr), mem = CreateCompatibleDC(dc);
        HBITMAP b = CreateCompatibleBitmap(dc, 48, 48);
        HGDIOBJ old = SelectObject(mem, b);
        const bool ok = DrawIconEx(mem, 0, 0, icon, 48, 48, 0, nullptr, DI_NORMAL);
        SelectObject(mem, old);
        DeleteObject(b);
        DeleteDC(mem);
        ReleaseDC(nullptr, dc);
        return ok;
    });
    // The icon is as it was after all that.
    ICONINFO info;
    BITMAP b{};
    GetIconInfo(icon, &info);
    GetObjectW(info.hbmColor, sizeof b, &b);
    printf("the icon: %ldx%ld\n", b.bmWidth, b.bmHeight);
    // One that is loaded small is an icon too, and no cursor with a place that points.
    HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_AS_DATAFILE);
    HICON loaded = static_cast<HICON>(LoadImageW(shell, MAKEINTRESOURCEW(4), IMAGE_ICON, 16, 16, 0));
    HICON shared = static_cast<HICON>(LoadImageW(shell, MAKEINTRESOURCEW(4), IMAGE_ICON, 16, 16, LR_SHARED));
    HICON small = static_cast<HICON>(CopyImage(loaded, IMAGE_ICON, 20, 20, LR_COPYFROMRESOURCE));
    HICON copy = static_cast<HICON>(CopyImage(LoadCursorW(nullptr, MAKEINTRESOURCEW(32515)), IMAGE_CURSOR, 0, 0, 0));
    int icons = 0;
    const HICON all[] = {loaded, shared, small};
    for (HICON i : all) {
        ICONINFO of{};
        icons += GetIconInfo(i, &of) && of.fIcon;
    }
    ICONINFO cursor{};
    printf("loaded ones are icons: %d of 3, a copied cursor: %d\n", icons, GetIconInfo(copy, &cursor) ? int(cursor.fIcon) : -1);
    // Programs that record the screen ask for the picture of Windows' own pointers, and draw it.
    for (WORD id : {32512, 32513, 32514, 32646, 32649}) {
        ICONINFO info{};
        const BOOL got = GetIconInfo(LoadCursorW(nullptr, MAKEINTRESOURCEW(id)), &info);
        BITMAP b{};
        // The one for text has no colours, and both halves in its mask.
        const HBITMAP shown = info.hbmColor ? info.hbmColor : info.hbmMask;
        GetObjectW(shown, sizeof b, &b);
        const LONG rows = info.hbmColor ? b.bmHeight : b.bmHeight / 2;
        static DWORD bits[256 * 256];
        int seen = 0;
        if (info.hbmColor && b.bmWidth <= 256 && b.bmHeight <= 256)
            for (LONG n = GetBitmapBits(info.hbmColor, sizeof bits, bits) / 4, i = 0; i < n; ++i) seen += bits[i] >> 24 != 0;
        if (!info.hbmColor && b.bmHeight <= 512) {
            static BYTE mask[256 / 8 * 512];
            GetBitmapBits(shown, sizeof mask, mask);
            for (LONG y = 0; y < rows; ++y)
                for (LONG x = 0; x < b.bmWidth; ++x) seen += !(mask[y * b.bmWidthBytes + x / 8] >> (7 - x % 8) & 1) || (mask[(rows + y) * b.bmWidthBytes + x / 8] >> (7 - x % 8) & 1);
        }
        printf("pointer %u: %d, in colour %s, square %s, something in it %s, points at a corner %s\n", id, got, info.hbmColor ? "yes" : "no", b.bmWidth && b.bmWidth == rows ? "yes" : "no",
               seen > 20 && seen < b.bmWidth * rows ? "yes" : "no", info.xHotspot < 2 && info.yHotspot < 2 ? "yes" : "no");
        DeleteObject(info.hbmColor);
        DeleteObject(info.hbmMask);
    }
}
