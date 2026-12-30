// GetObjectType tells a memory DC from others. GDI+ goes by it: in a memory DC it draws as far as the bitmap goes, also where that is
// larger than the screen, as the picture of a window can be that is partly outside. Which way up a DIB section is, it finds out with
// SetBitmapBits, of one pixel.
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cstdio>
#include <initializer_list>

// Draws an L and tells where its foot is. `height` as in a BITMAPINFO, 0 for a bitmap like the screen's. From the right the L is mirrored.
static void letter(const char* what, int height, DWORD layout = 0) {
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, 100, height, 1, 32};
    void* bits;
    HBITMAP b = height ? CreateDIBSection(dc, &bi, 0, &bits, nullptr, 0) : CreateCompatibleBitmap(screen, 100, 60);
    SelectObject(dc, b);
    PatBlt(dc, 0, 0, 100, 60, BLACKNESS);
    SetLayout(dc, layout);
    {
        Gdiplus::Graphics g(dc);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        g.FillRectangle(&white, 0, 0, 10, 60);
        g.FillRectangle(&white, 0, 50, 100, 10);
    }
    GdiFlush();
    SetLayout(dc, 0);
    printf("%s: %06lx %06lx %06lx\n", what, GetPixel(dc, 5, 30), GetPixel(dc, 95, 5), GetPixel(dc, 95, 55));
    DeleteDC(dc);
    DeleteObject(b);
    ReleaseDC(nullptr, screen);
}

// What GetObject says of a DIB section with colour masks, which GDI+ draws by; and white, red and blue, as they are in memory.
static void masked(const char* what, WORD depth, DWORD r, DWORD g, DWORD b) {
    struct {
        BITMAPINFOHEADER h;
        DWORD masks[3];
    } bi{{sizeof bi.h, 30, -10, 1, depth, BI_BITFIELDS}, {r, g, b}};
    HDC dc = CreateCompatibleDC(nullptr);
    BYTE* bits;
    HBITMAP h = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), 0, reinterpret_cast<void**>(&bits), nullptr, 0);
    SelectObject(dc, h);
    DIBSECTION d;
    GetObjectW(h, sizeof d, &d);
    printf("%s: %ld high, compression %lu, masks %lx %lx %lx,", what, d.dsBmih.biHeight, d.dsBmih.biCompression, d.dsBitfields[0],
           d.dsBitfields[1], d.dsBitfields[2]);
    {
        Gdiplus::Graphics to(dc);
        int x = 0;
        for (DWORD c : {0xFFFFFFFF, 0xFFFF0000, 0xFF0000FF}) {
            Gdiplus::SolidBrush brush{Gdiplus::Color(c)};
            to.FillRectangle(&brush, x, 0, 10, 10);
            x += 10;
        }
    }
    GdiFlush();
    const DWORD all = r | g | b;
    for (int x : {5, 15, 25}) printf(" %lx", (depth == 16 ? reinterpret_cast<WORD*>(bits)[x] : reinterpret_cast<DWORD*>(bits)[x]) & all);
    puts("");
    DeleteDC(dc);
    DeleteObject(h);
}

// Two bytes at the start of a bitmap of two rows of eight, and all that it has then.
static void part(const char* what, int height) {
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, 2, height, 1, 32};
    BYTE* bits;
    HBITMAP b = CreateDIBSection(nullptr, &bi, 0, reinterpret_cast<void**>(&bits), nullptr, 0);
    for (int i = 0; i < 16; ++i) bits[i] = static_cast<BYTE>(i);
    const BYTE two[] = {0xAA, 0xBB};
    printf("%s: %ld,", what, SetBitmapBits(b, sizeof two, two));
    GdiFlush();
    for (int i = 0; i < 16; ++i) printf(" %02x", bits[i]);
    puts("");
    DeleteObject(b);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    printf("screen: %lu\n", GetObjectType(screen));
    printf("memory: %lu\n", GetObjectType(dc));
    SetLayout(screen, LAYOUT_RTL);
    printf("screen from the right: %lu, layout %lu\n", GetObjectType(screen), GetLayout(screen));

    const int w = GetSystemMetrics(SM_CXSCREEN) + 200, h = GetSystemMetrics(SM_CYSCREEN) + 100;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, w, -h, 1, 32};
    DWORD* bits;
    SelectObject(dc, CreateDIBSection(dc, &bi, 0, reinterpret_cast<void**>(&bits), nullptr, 0));
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&token, &in, nullptr);
    {
        Gdiplus::Graphics g(dc);
        Gdiplus::Rect r;
        g.GetVisibleClipBounds(&r);
        printf("all of the bitmap: %d\n", r.X == 0 && r.Y == 0 && r.Width == w && r.Height == h);
        Gdiplus::SolidBrush red(Gdiplus::Color(255, 200, 0, 0));
        g.FillRectangle(&red, 0, 0, w, h);
    }
    GdiFlush();
    printf("first and last pixel: %06lx %06lx\n", bits[0] & 0xFFFFFF, bits[w * h - 1] & 0xFFFFFF);

    letter("letter, compatible", 0);
    letter("letter, top-down", -60);
    letter("letter, bottom-up", 60);
    letter("letter from the right, top-down", -60, LAYOUT_RTL);
    letter("letter from the right, bottom-up", 60, LAYOUT_RTL);
    masked("565", 16, 0xF800, 0x7E0, 0x1F);
    masked("red and blue swapped", 32, 0xFF, 0xFF00, 0xFF0000);
    part("part of a row, top-down", -2);
    part("part of a row, bottom-up", 2);
}
