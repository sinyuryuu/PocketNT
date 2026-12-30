// Text under a world transform that enlarges: Qt draws and measures all its letters that way on a screen with a high DPI.
#include <windows.h>
#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")

static const int W = 800, H = 200;
static unsigned* g_bits;

static RECT ink(HDC dc) {  // where the last text is
    GdiFlush();
    RECT r = {W, H, 0, 0};
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if ((g_bits[y * W + x] & 0xFF) < 128) {
                if (x < r.left) r.left = x;
                if (x >= r.right) r.right = x + 1;
                if (y < r.top) r.top = y;
                if (y >= r.bottom) r.bottom = y + 1;
            }
    RECT all = {0, 0, W, H};
    FillRect(dc, &all, (HBRUSH)GetStockObject(WHITE_BRUSH));
    return r;
}

static bool twice(int a, int b, int by) { return b >= 2 * a - by && b <= 2 * a + by; }
static const char* yes(bool b) { return b ? "yes" : "no"; }

// The area inside a glyph's outline, from its lines and curves, against that of its picture; and how many contours it has.
static void outline(HDC dc, wchar_t ch, UINT format) {
    MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS g;
    static BYTE b[65536];
    auto at = [](const POINTFX& p, double& x, double& y) { x = p.x.value + p.x.fract / 65536.0, y = p.y.value + p.y.fract / 65536.0; };
    DWORD n = GetGlyphOutlineW(dc, ch, format, &g, 0, 0, &same), got = GetGlyphOutlineW(dc, ch, format, &g, sizeof b, b, &same);
    double area = 0, x, y;
    int contours = 0, curves = 0;
    bool closed = true;
    for (DWORD o = 0; o < n;) {
        auto* h = (TTPOLYGONHEADER*)(b + o);
        double sx, sy;
        at(h->pfxStart, sx, sy);
        x = sx, y = sy;
        contours++;
        auto line = [&](double nx, double ny) { area += (x * ny - nx * y) / 2, x = nx, y = ny; };
        for (DWORD q = sizeof *h; q < h->cb;) {
            auto* c = (TTPOLYCURVE*)(b + o + q);
            for (int i = 0; i < c->cpfx; i++) {
                double px, py, nx, ny;
                at(c->apfx[i], px, py);
                if (c->wType == TT_PRIM_LINE) { line(px, py); continue; }
                double x0 = x, y0 = y;
                curves++;
                if (c->wType == TT_PRIM_QSPLINE) {
                    at(c->apfx[i + 1], nx, ny);
                    if (i + 2 < c->cpfx) nx = (px + nx) / 2, ny = (py + ny) / 2; else i++;
                    for (int t = 1; t <= 8; t++) { double u = t / 8.0, v = 1 - u; line(v * v * x0 + 2 * u * v * px + u * u * nx, v * v * y0 + 2 * u * v * py + u * u * ny); }
                } else {
                    double rx, ry;
                    at(c->apfx[i + 1], rx, ry), at(c->apfx[i + 2], nx, ny), i += 2;
                    for (int t = 1; t <= 8; t++) { double u = t / 8.0, v = 1 - u; line(v * v * v * x0 + 3 * u * v * v * px + 3 * u * u * v * rx + u * u * u * nx, v * v * v * y0 + 3 * u * v * v * py + 3 * u * u * v * ry + u * u * u * ny); }
                }
            }
            q += 4 + 8 * c->cpfx;
        }
        closed = closed && x - sx < 0.01 && sx - x < 0.01 && y - sy < 0.01 && sy - y < 0.01;
        o += h->cb;
    }
    DWORD m = GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &g, sizeof b, b, &same);
    double ink = 0;
    for (DWORD i = 0; i < m; i++) ink += b[i] / 64.0;
    if (area < 0) area = -area;
    printf("outline of %x: %s, %d contours, %s, %s, area as its picture's: %s\n", ch, n == got ? "whole" : "cut", contours, curves ? "curves" : "lines", closed ? "closed" : "open",
           yes(area > ink * 0.97 - 2 && area < ink * 1.03 + 2 && ink > 20));
}

// Text that is turned, by its font or by the world: as high as it was wide, and up from where it begins, or down.
static void turned(HDC dc) {
    auto font = [&](int tenths) { DeleteObject(SelectObject(dc, CreateFontW(-20, 0, tenths, tenths, 400, 0, 0, 0, 0, 0, 0, 0, 0, L"Arial"))); };
    auto say = [&](const char* how, const RECT& flat, bool up) {
        const RECT r = ink(dc);
        const int wide = r.right - r.left, high = r.bottom - r.top;
        auto near_to = [](int a, int b) { return abs(a - b) <= 2; };
        printf("%s: turned %s, %s from its beginning %s\n", how, yes(near_to(wide, flat.bottom - flat.top) && near_to(high, flat.right - flat.left)),
               up ? "up" : "down", yes(up ? near_to(r.bottom, 100) && r.top < 60 : near_to(r.top, 100) && r.bottom > 140));
    };
    font(0);
    TextOutW(dc, 100, 100, L"ABCDEF", 6);
    const RECT flat = ink(dc);
    font(900);
    TextOutW(dc, 100, 100, L"ABCDEF", 6);
    say("a font at 90 degrees", flat, true);
    font(2700);
    TextOutW(dc, 100, 100, L"ABCDEF", 6);
    say("a font at 270 degrees", flat, false);
    font(0);
    XFORM x = {0, -1, 1, 0, 100, 100};
    SetWorldTransform(dc, &x);
    TextOutW(dc, 0, 0, L"ABCDEF", 6);
    ModifyWorldTransform(dc, 0, MWT_IDENTITY);
    say("a world at 90 degrees", flat, true);
}

int main() {
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), W, -H, 1, 32}};
    HDC dc = CreateCompatibleDC(0);
    SelectObject(dc, CreateDIBSection(dc, &bi, 0, (void**)&g_bits, 0, 0));
    SelectObject(dc, CreateFontW(-40, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, L"Arial"));
    SetTextAlign(dc, TA_BASELINE);
    RECT all = {0, 0, W, H};
    FillRect(dc, &all, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    const int dx[4] = {40, 40, 40, 40};
    MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};

    TextOutW(dc, 10, 60, L"HHHH", 4);
    RECT a = ink(dc);
    ExtTextOutW(dc, 10, 60, 0, 0, L"HHHH", 4, dx);
    RECT s = ink(dc);
    GLYPHMETRICS g, g2;
    GetGlyphOutlineW(dc, 'H', GGO_METRICS, &g, 0, 0, &same);
    SIZE e, e2;
    GetTextExtentPoint32W(dc, L"HHHH", 4, &e);

    SetGraphicsMode(dc, GM_ADVANCED);
    XFORM x = {2, 0, 0, 2, 0, 0};
    SetWorldTransform(dc, &x);
    GetGlyphOutlineW(dc, 'H', GGO_METRICS, &g2, 0, 0, &same);
    GetTextExtentPoint32W(dc, L"HHHH", 4, &e2);
    TextOutW(dc, 10, 60, L"HHHH", 4);
    ModifyWorldTransform(dc, 0, MWT_IDENTITY);
    RECT b = ink(dc);
    SetWorldTransform(dc, &x);
    ExtTextOutW(dc, 10, 60, 0, 0, L"HHHH", 4, dx);
    ModifyWorldTransform(dc, 0, MWT_IDENTITY);
    RECT t = ink(dc);

    printf("the letters are twice as high: %s, as wide: %s\n", yes(twice(a.bottom - a.top, b.bottom - b.top, 2)), yes(twice(a.right - a.left, b.right - b.left, 6)));
    printf("they stand twice as far in: %s, on a line twice as far down: %s\n", yes(twice(a.left, b.left, 3)), yes(twice(a.bottom, b.bottom, 2)));
    printf("with given steps, twice as wide: %s\n", yes(twice(s.right - s.left, t.right - t.left, 3)));
    printf("a glyph's box is twice as big: %s\n", yes(twice(g.gmBlackBoxX, g2.gmBlackBoxX, 3) && twice(g.gmBlackBoxY, g2.gmBlackBoxY, 3)));
    printf("the text's size, in the program's units, stays: %s\n", yes(e.cx == e2.cx && e.cy == e2.cy));
    for (wchar_t ch : {L'H', L'O', L'g'}) outline(dc, ch, GGO_NATIVE), outline(dc, ch, GGO_BEZIER);
    turned(dc);
    return 0;
}
