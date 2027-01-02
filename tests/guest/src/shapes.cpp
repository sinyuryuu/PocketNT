// Arcs, pies, chords and filling up to a colour, in a picture in memory. What is asked of each are points that Windows draws so: inside, outside and
// on the line, none of them where a curve could be taken for the next pixel.
#include <windows.h>

#include <cstdio>

enum { W = 200, H = 160 };
constexpr COLORREF white = RGB(255, 255, 255), black = 0, red = RGB(255, 0, 0), blue = RGB(0, 0, 255);
static HDC dc;
static int wrong;

static void begin(DWORD layout = 0) {
    static HBITMAP bitmap;
    static HBRUSH brush = CreateSolidBrush(red);
    static void* bits;
    if (dc) DeleteDC(dc), DeleteObject(bitmap);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB};
    dc = CreateCompatibleDC(nullptr);
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(dc, bitmap);
    if (layout) SetLayout(dc, layout);
    PatBlt(dc, 0, 0, W, H, WHITENESS);
    SelectObject(dc, brush);
}
static void check(const char* what, bool right) {
    printf("  %s: %s\n", what, right ? "right" : "WRONG");
    wrong += !right;
}
static bool is(int x, int y, COLORREF c) {
    if (GetPixel(dc, x, y) == c) return true;
    printf("    at %d,%d: %06lx\n", x, y, GetPixel(dc, x, y));
    return false;
}
// A line crosses here, a pixel more or less to the side.
static bool line(int x, int y, int dx, int dy) {
    for (int i = -1; i <= 1; ++i)
        if (GetPixel(dc, x + i * dx, y + i * dy) == black) return true;
    printf("    no line at %d,%d\n", x, y);
    return false;
}
static int count(COLORREF c) {
    int n = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) n += GetPixel(dc, x, y) == c;
    return n;
}
static bool at(int x, int y) {
    POINT p;
    GetCurrentPositionEx(dc, &p);
    if (abs(p.x - x) <= 1 && abs(p.y - y) <= 1) return true;
    printf("    the position is %ld,%ld\n", p.x, p.y);
    return false;
}

int main() {
    // Around 100,80, 160 wide and 120 high; from the right to the top, against the clock.
    begin();
    bool ok = Arc(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("arc", ok && line(156, 37, 1, 0) && line(179, 75, 1, 0) && is(44, 38, white) && is(100, 80, white) && !count(red));
    begin();
    SetArcDirection(dc, AD_CLOCKWISE);
    ok = Arc(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("arc with the clock", ok && line(44, 37, 1, 0) && line(100, 139, 0, 1) && is(156, 38, white) && is(156, 37, white) && is(156, 36, white));
    begin();
    ok = Arc(dc, 20, 20, 180, 140, 0, 0, 0, 0);
    check("arc all around", ok && line(44, 37, 1, 0) && line(156, 37, 1, 0) && line(20, 80, 1, 0) && line(100, 139, 0, 1) && !count(red));
    begin();
    ok = Pie(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("pie", ok && is(130, 60, red) && is(90, 70, white) && is(130, 90, white) && line(100, 50, 1, 0) && line(140, 80, 0, 1) && line(156, 37, 1, 0));
    begin();
    ok = Pie(dc, 20, 20, 180, 140, 100, 20, 180, 80);
    check("the rest of it", ok && is(130, 60, white) && is(90, 70, red) && is(130, 90, red) && is(100, 130, red));
    begin();
    ok = Pie(dc, 180, 20, 20, 140, 180, 80, 100, 20);
    check("pie, its corners changed", ok && is(130, 60, red) && is(90, 70, white) && is(130, 90, white));
    begin();
    SelectObject(dc, GetStockObject(NULL_PEN));
    ok = Pie(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("pie without a pen", ok && is(130, 60, red) && !count(black));
    begin();
    ok = Chord(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("chord", ok && is(150, 50, red) && is(120, 60, white) && line(140, 50, 1, 0) && line(156, 37, 1, 0));
    begin(LAYOUT_RTL);
    ok = Pie(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    SetLayout(dc, 0);
    check("pie from the right", ok && is(70, 60, red) && is(110, 70, white) && is(70, 90, white));
    begin();
    SetViewportOrgEx(dc, 10, 15, nullptr);
    ok = Pie(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    SetViewportOrgEx(dc, 0, 0, nullptr);
    check("pie, moved", ok && is(140, 75, red) && is(100, 85, white));
    begin();
    HGDIOBJ old = SelectObject(dc, CreatePen(PS_SOLID, 9, black));
    ok = Arc(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    DeleteObject(SelectObject(dc, old));
    check("wide arc", ok && is(179, 75, black) && is(176, 75, black) && is(182, 75, black) && is(172, 75, white) && is(186, 75, white));
    begin();
    MoveToEx(dc, 190, 150, nullptr);
    ok = ArcTo(dc, 20, 20, 180, 140, 180, 80, 100, 20);
    check("arc from a position", ok && line(185, 115, 1, 0) && line(156, 37, 1, 0) && at(99, 20));
    begin();
    MoveToEx(dc, 100, 80, nullptr);
    ok = AngleArc(dc, 100, 80, 50, 0, 90);
    check("arc of an angle", ok && line(125, 80, 0, 1) && line(135, 45, 1, 0) && is(65, 45, white) && at(100, 30));
    begin();
    MoveToEx(dc, 100, 80, nullptr);
    ok = AngleArc(dc, 100, 80, 50, 90, -450);
    check("more than all around", ok && line(65, 45, 1, 0) && line(65, 115, 1, 0) && line(135, 115, 1, 0) && at(150, 80));

    HBRUSH b = CreateSolidBrush(blue);
    begin();
    Chord(dc, 20, 20, 180, 140, 0, 0, 0, 0);  // all of it
    SelectObject(dc, b);
    ok = ExtFloodFill(dc, 100, 80, red, FLOODFILLSURFACE);
    check("fill a surface", ok && is(100, 80, blue) && is(40, 80, blue) && is(25, 25, white) && !count(red));
    begin();
    Rectangle(dc, 20, 20, 180, 140);
    Rectangle(dc, 60, 40, 80, 60);
    SetPixel(dc, 120, 80, RGB(1, 2, 3));
    SelectObject(dc, b);
    ok = FloodFill(dc, 100, 80, black);
    check("fill up to a colour", ok && is(21, 21, blue) && is(120, 80, blue) && is(70, 50, red) && is(10, 10, white) && count(blue) == 158 * 118 - 20 * 20);
    begin();
    for (int i = 0; i < 40; ++i) SetPixel(dc, 20 + i, 60 - i, black), SetPixel(dc, 100 - i, 60 - i, black), SetPixel(dc, 20 + i, 60 + i, black), SetPixel(dc, 100 - i, 60 + i, black);
    SetPixel(dc, 60, 20, black), SetPixel(dc, 60, 100, black);
    SelectObject(dc, b);
    ok = FloodFill(dc, 60, 60, black);
    check("not through corners", ok && is(60, 60, blue) && is(22, 60, blue) && is(22, 50, white) && is(5, 5, white));
    begin();
    SelectObject(dc, b);
    IntersectClipRect(dc, 10, 10, 30, 30);
    const bool outside = FloodFill(dc, 5, 5, black), none = FloodFill(dc, 15, 15, white);
    const bool other = ExtFloodFill(dc, 15, 15, red, FLOODFILLSURFACE);
    ok = FloodFill(dc, 15, 15, black);
    SelectClipRgn(dc, nullptr);
    check("only where it may draw", ok && !outside && !none && !other && count(blue) == 400);
    begin(LAYOUT_RTL);
    Rectangle(dc, 20, 20, 80, 80);
    SelectObject(dc, b);
    ok = ExtFloodFill(dc, 30, 30, red, FLOODFILLSURFACE);
    SetLayout(dc, 0);
    check("fill from the right", ok && is(150, 50, blue) && is(50, 50, white));
    printf("  %d wrong\n", wrong);
    return wrong;
}
