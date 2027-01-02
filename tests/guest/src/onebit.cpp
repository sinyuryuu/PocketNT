#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
// Pictures of one bit per pixel. A DIB has a table with the two colours that it is drawn in, whatever the colours of the DC are: a scanned page, a
// barcode or an old icon is red and blue if its table says so. Only a monochrome bitmap, which has no table, takes the DC's text and background colours.
static const COLORREF kRed = RGB(255, 0, 0), kBlue = RGB(0, 0, 255), kGrey = RGB(128, 128, 128);
static HDC canvas;
static DWORD* pixels;
static const int kWide = 32, kHigh = 32;

static char letter(COLORREF c) {
    switch (c) {
    case RGB(0, 0, 0): return 'K';
    case RGB(255, 255, 255): return 'W';
    case RGB(255, 0, 0): return 'R';
    case RGB(0, 255, 0): return 'G';
    case RGB(0, 0, 255): return 'B';
    case RGB(0, 255, 255): return 'C';
    case RGB(255, 255, 0): return 'Y';
    case RGB(128, 128, 128): return '.';
    case CLR_INVALID: return '!';
    }
    return '?';
}
static void show(const char* what, HDC dc, int cx, int cy) {
    GdiFlush();
    printf("%s:", what);
    for (int y = 0; y < cy; ++y) {
        char line[64] = {};
        for (int x = 0; x < cx; ++x) line[x] = letter(GetPixel(dc, x, y));
        printf(" %s", line);
    }
    printf("\n");
}
static void clear() {
    GdiFlush();
    for (int i = 0; i < kWide * kHigh; ++i) pixels[i] = 0x808080;
}
static RGBQUAD quad(COLORREF c) { return {GetBValue(c), GetGValue(c), GetRValue(c), 0}; }

struct Info {
    BITMAPINFOHEADER h;
    RGBQUAD c[2];
    operator BITMAPINFO*() { return reinterpret_cast<BITMAPINFO*>(this); }
};
static Info picture(COLORREF zero, COLORREF one, int height = 2, DWORD used = 0) {
    Info i = {{sizeof(BITMAPINFOHEADER), 8, height, 1, 1, BI_RGB}, {quad(zero), quad(one)}};
    i.h.biClrUsed = used;
    return i;
}
// Two lines of eight: 1101 0000 above 0000 0001, which tells left from right and top from bottom.
alignas(4) static const BYTE kUp[8] = {0x01, 0, 0, 0, 0xD0, 0, 0, 0}, kDown[8] = {0xD0, 0, 0, 0, 0x01, 0, 0, 0};

static void set(const char* what, BITMAPINFO* i, const void* bits, UINT usage = DIB_RGB_COLORS) {
    char line[80];
    clear();
    SetDIBitsToDevice(canvas, 0, 0, 8, 2, 0, 0, 0, 2, bits, i, usage);
    sprintf(line, "%s, set", what);
    show(line, canvas, 8, 2);
    clear();
    StretchDIBits(canvas, 0, 0, 8, 2, 0, 0, 8, 2, bits, i, usage, SRCCOPY);
    sprintf(line, "%s, stretched", what);
    show(line, canvas, 8, 2);
}
static void from_bitmap(const char* what, HBITMAP b) {
    HDC m = CreateCompatibleDC(canvas);
    HGDIOBJ old = SelectObject(m, b);
    clear();
    BitBlt(canvas, 0, 0, 8, 2, m, 0, 0, SRCCOPY);
    show(what, canvas, 8, 2);
    SelectObject(m, old);
    DeleteDC(m);
}

static void tables() {
    Info i = picture(kRed, kBlue), two = picture(kRed, kBlue, 2, 2), down = picture(kRed, kBlue, -2), bw = picture(0, 0xFFFFFF), wb = picture(0xFFFFFF, 0);
    set("red and blue", i, kUp);
    set("from the top", down, kDown);
    set("two colours used", two, kUp);
    set("black and white", bw, kUp);
    set("white and black", wb, kUp);
    Info one = picture(kRed, kBlue, 2, 1);
    alignas(4) const BYTE none[8] = {};
    set("one colour used", one, none);
    struct { BITMAPCOREHEADER h; RGBTRIPLE c[2]; } core = {{sizeof(BITMAPCOREHEADER), 8, 2, 1, 1}, {{0, 0, 255}, {255, 0, 0}}};
    set("core header", reinterpret_cast<BITMAPINFO*>(&core), kUp);
    struct { BITMAPV5HEADER h; RGBQUAD c[2]; } five = {};
    five.h.bV5Size = sizeof five.h, five.h.bV5Width = 8, five.h.bV5Height = 2, five.h.bV5Planes = 1, five.h.bV5BitCount = 1;
    five.h.bV5CSType = LCS_sRGB, five.c[0] = quad(kRed), five.c[1] = quad(kBlue);
    set("version 5 header", reinterpret_cast<BITMAPINFO*>(&five), kUp);
}
static void parts() {
    Info i = picture(kRed, kBlue);
    clear();
    StretchDIBits(canvas, 0, 0, 16, 4, 0, 0, 8, 2, kUp, i, DIB_RGB_COLORS, SRCCOPY);
    show("twice as large", canvas, 16, 4);
    clear();
    StretchDIBits(canvas, 0, 0, 8, 2, 0, 0, 8, 2, kUp, i, DIB_RGB_COLORS, NOTSRCCOPY);
    show("inverted", canvas, 8, 2);
    clear();
    SetDIBitsToDevice(canvas, 0, 0, 3, 1, 1, 1, 0, 2, kUp, i, DIB_RGB_COLORS);
    show("a part of the upper line, set", canvas, 5, 2);
    clear();
    StretchDIBits(canvas, 0, 0, 3, 1, 1, 1, 3, 1, kUp, i, DIB_RGB_COLORS, SRCCOPY);
    show("a part of the upper line, stretched", canvas, 5, 2);
    clear();
    SetDIBitsToDevice(canvas, 0, 0, 8, 2, 0, 0, 1, 1, kUp + 4, i, DIB_RGB_COLORS);
    show("only the upper line given", canvas, 8, 2);
    // Made smaller, each pixel is the average of a red and a blue one.
    alignas(4) static const BYTE mixed[8] = {0x55, 0, 0, 0, 0x55, 0, 0, 0};
    SetStretchBltMode(canvas, HALFTONE);
    SetBrushOrgEx(canvas, 0, 0, nullptr);
    clear();
    StretchDIBits(canvas, 0, 0, 4, 2, 0, 0, 8, 2, mixed, i, DIB_RGB_COLORS, SRCCOPY);
    SetStretchBltMode(canvas, BLACKONWHITE);
    const COLORREF c = GetPixel(canvas, 1, 0);
    printf("half as wide, HALFTONE: %s\n", GetRValue(c) && GetBValue(c) && !GetGValue(c) ? "red and blue mixed" : "other colours");
    HRGN r = CreateRectRgn(2, 0, 6, 2);
    SelectClipRgn(canvas, r);
    clear();
    StretchDIBits(canvas, 0, 0, 8, 2, 0, 0, 8, 2, kUp, i, DIB_RGB_COLORS, SRCCOPY);
    SelectClipRgn(canvas, nullptr);
    DeleteObject(r);
    show("clipped", canvas, 8, 2);
}
// The table has places in the DC's palette instead of colours.
static void palette() {
    struct { BITMAPINFOHEADER h; WORD c[2]; } i = {{sizeof(BITMAPINFOHEADER), 8, 2, 1, 1, BI_RGB}, {1, 2}};
    PALETTEENTRY e[2] = {};
    GetPaletteEntries(static_cast<HPALETTE>(GetStockObject(DEFAULT_PALETTE)), 1, 2, e);
    auto is = [&](int x, int n) { return GetPixel(canvas, x, 0) == RGB(e[n].peRed, e[n].peGreen, e[n].peBlue) ? "right" : "wrong"; };
    clear();
    SetDIBitsToDevice(canvas, 0, 0, 8, 2, 0, 0, 0, 2, kUp, reinterpret_cast<BITMAPINFO*>(&i), DIB_PAL_COLORS);
    printf("colours of the palette, set: %s %s\n", is(7, 0), is(0, 1));
    clear();
    StretchDIBits(canvas, 0, 0, 8, 2, 0, 0, 8, 2, kUp, reinterpret_cast<BITMAPINFO*>(&i), DIB_PAL_COLORS, SRCCOPY);
    printf("colours of the palette, stretched: %s %s\n", is(7, 0), is(0, 1));
}
static void bitmaps() {
    Info i = picture(kRed, kBlue), bw = picture(0, 0xFFFFFF);
    HDC screen = GetDC(nullptr);
    HBITMAP b = CreateDIBitmap(screen, &i.h, CBM_INIT, kUp, i, DIB_RGB_COLORS);
    from_bitmap("CreateDIBitmap", b);
    DeleteObject(b);
    b = CreateCompatibleBitmap(screen, 8, 2);
    SetDIBits(screen, b, 0, 2, kUp, i, DIB_RGB_COLORS);
    from_bitmap("SetDIBits", b);
    DeleteObject(b);
    ReleaseDC(nullptr, screen);

    struct { Info i; BYTE bits[8]; } packed = {i};
    memcpy(packed.bits, kUp, sizeof kUp);
    HBRUSH brush = CreateDIBPatternBrushPt(&packed, DIB_RGB_COLORS);
    RECT r = {0, 0, 8, 2};
    clear();
    FillRect(canvas, &r, brush);
    show("a brush of a DIB", canvas, 8, 2);
    DeleteObject(brush);

    // No table: a bit that is clear is the text colour, one that is set the background colour.
    const WORD words[2] = {0x00D0, 0x0001};
    b = CreateBitmap(8, 2, 1, 1, words);
    from_bitmap("a monochrome bitmap", b);
    DeleteObject(b);

    // Into a monochrome bitmap, as the mask of an icon is made.
    HDC m = CreateCompatibleDC(canvas);
    b = CreateBitmap(8, 2, 1, 1, nullptr);
    HGDIOBJ old = SelectObject(m, b);
    SetDIBitsToDevice(m, 0, 0, 8, 2, 0, 0, 0, 2, kUp, bw, DIB_RGB_COLORS);
    show("black and white into a monochrome bitmap, set", m, 8, 2);
    PatBlt(m, 0, 0, 8, 2, BLACKNESS);
    StretchDIBits(m, 0, 0, 8, 2, 0, 0, 8, 2, kUp, bw, DIB_RGB_COLORS, SRCCOPY);
    show("black and white into a monochrome bitmap, stretched", m, 8, 2);
    SelectObject(m, old);
    DeleteObject(b);
    DeleteDC(m);
}
static void sections() {
    Info i = picture(kRed, kBlue);
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, i, DIB_RGB_COLORS, &bits, nullptr, 0);
    memcpy(bits, kUp, sizeof kUp);
    from_bitmap("a DIB section", b);
    HDC m = CreateCompatibleDC(canvas);
    HGDIOBJ old = SelectObject(m, b);
    clear();
    StretchBlt(canvas, 0, 0, 16, 2, m, 0, 0, 8, 2, SRCCOPY);
    show("a DIB section, twice as wide", canvas, 16, 2);
    clear();
    TransparentBlt(canvas, 0, 0, 8, 2, m, 0, 0, 8, 2, kRed);
    show("a DIB section, without the red", canvas, 8, 2);
    const RGBQUAD other[2] = {quad(0xFFFFFF), quad(0)};
    const UINT n = SetDIBColorTable(m, 0, 2, other);
    clear();
    BitBlt(canvas, 0, 0, 8, 2, m, 0, 0, SRCCOPY);
    printf("%u colours changed\n", n);
    show("a DIB section, white and black now", canvas, 8, 2);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(b);
}
static void file() {
    wchar_t name[MAX_PATH];
    GetTempPathW(MAX_PATH, name);
    wcscat(name, L"onebit.bmp");
    Info i = picture(kRed, kBlue);
    BITMAPFILEHEADER f = {0x4D42, sizeof f + sizeof i + sizeof kUp, 0, 0, sizeof f + sizeof i};
    HANDLE o = CreateFileW(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD got;
    WriteFile(o, &f, sizeof f, &got, nullptr);
    WriteFile(o, &i, sizeof i, &got, nullptr);
    WriteFile(o, kUp, sizeof kUp, &got, nullptr);
    CloseHandle(o);
    for (UINT flags : {0u, UINT(LR_CREATEDIBSECTION)}) {
        HBITMAP b = static_cast<HBITMAP>(LoadImageW(nullptr, name, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | flags));
        from_bitmap(flags ? "LoadImage, as a section" : "LoadImage", b);
        DeleteObject(b);
    }
    DeleteFileW(name);
}
// An icon of two colours: 8 black pixels, 8 that the mask leaves as they were, 8 blue ones, and 8 that are left again.
static void icon() {
    struct { Info i; BYTE color[32][4], mask[32][4]; } r = {picture(0, kBlue)};
    r.i.h.biWidth = 32, r.i.h.biHeight = 64;
    for (int y = 0; y < 32; ++y) {
        r.color[y][2] = 0xFF;
        r.mask[y][1] = r.mask[y][3] = 0xFF;
    }
    HICON h = CreateIconFromResourceEx(reinterpret_cast<BYTE*>(&r), sizeof r, TRUE, 0x30000, 32, 32, LR_DEFAULTCOLOR);
    clear();
    DrawIconEx(canvas, 0, 0, h, 32, 32, 0, nullptr, DI_NORMAL);
    show("an icon", canvas, 32, 1);
    DestroyIcon(h);
}

int main() {
    BITMAPINFO i = {{sizeof(BITMAPINFOHEADER), kWide, -kHigh, 1, 32, BI_RGB}};
    canvas = CreateCompatibleDC(nullptr);
    HBITMAP b = CreateDIBSection(nullptr, &i, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    SelectObject(canvas, b);
    for (int colours = 0; colours < 2; ++colours) {
        printf(colours ? "-- text green, background yellow\n" : "-- colours of a new DC\n");
        SetTextColor(canvas, colours ? RGB(0, 255, 0) : RGB(0, 0, 0));
        SetBkColor(canvas, colours ? RGB(255, 255, 0) : RGB(255, 255, 255));
        tables();
        parts();
        palette();
        bitmaps();
        sections();
        file();
        icon();
    }
    return 0;
}
