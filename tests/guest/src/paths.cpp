// Paths: what is drawn between BeginPath and EndPath is kept, and then filled, drawn with the pen, or made a region or the clip. The points and
// pixels asked for are what Windows answers.
#include <windows.h>

#include <cstdio>
#include <initializer_list>
#include <string>

enum { W = 200, H = 160 };
constexpr COLORREF white = RGB(255, 255, 255), black = 0, red = RGB(255, 0, 0);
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
static int count(COLORREF c) {
    int n = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) n += GetPixel(dc, x, y) == c;
    return n;
}
// The path as kinds and points.
static bool path(const char* want) {
    static POINT p[2000];
    static BYTE kind[2000];
    std::string got;
    const int n = GetPath(dc, p, kind, 2000);
    for (int i = 0; i < n; ++i) got += (i ? " " : "") + std::to_string(kind[i]) + "(" + std::to_string(p[i].x) + "," + std::to_string(p[i].y) + ")";
    if (n < 0) got = "none";
    if (got == want) return true;
    printf("    %s\n", got.c_str());
    return false;
}
static void triangle() {
    MoveToEx(dc, 20, 20, nullptr);
    LineTo(dc, 120, 20);
    LineTo(dc, 20, 120);
}
static void boxes() {
    Rectangle(dc, 20, 20, 101, 81);
    Rectangle(dc, 60, 40, 141, 121);
}

int main() {
    begin();
    SetLastError(0);
    bool ok = !EndPath(dc) && GetLastError() == ERROR_CAN_NOT_COMPLETE;
    SetLastError(0);
    ok &= !FillPath(dc) && GetLastError() == ERROR_CAN_NOT_COMPLETE;
    ok &= !CloseFigure(dc) && AbortPath(dc) && path("none");
    check("without a path", ok);

    begin();
    ok = BeginPath(dc);
    triangle();
    ok &= CloseFigure(dc) && path("none") && !StrokePath(dc);
    LineTo(dc, 30, 130);
    ok &= EndPath(dc) && count(white) == W * H;
    check("kept and not drawn", ok && path("6(20,20) 2(120,20) 3(20,120) 6(20,120) 2(30,130)"));

    begin();
    BeginPath(dc);
    Rectangle(dc, 3, 4, 10, 12);
    const POINT bend[] = {{12, 2}, {15, 5}, {15, 9}}, corners[] = {{1, 1}, {9, 1}, {9, 9}};
    MoveToEx(dc, 9, 2, nullptr);
    PolyBezierTo(dc, bend, 3);
    Polygon(dc, corners, 3);
    Polyline(dc, corners, 3);
    EndPath(dc);
    check("shapes", path("6(9,4) 2(3,4) 2(3,11) 3(9,11) 6(9,2) 4(12,2) 4(15,5) 4(15,9) 6(1,1) 2(9,1) 3(9,9) 6(1,1) 2(9,1) 2(9,9)"));

    begin();
    BeginPath(dc);
    Ellipse(dc, 0, 0, 20, 10);
    EndPath(dc);
    ok = path("6(19,5) 4(19,2) 4(15,0) 4(10,0) 4(4,0) 4(0,2) 4(0,5) 4(0,7) 4(4,9) 4(10,9) 4(15,9) 4(19,7) 5(19,5)");
    BeginPath(dc);
    RoundRect(dc, 0, 0, 20, 10, 6, 4);
    EndPath(dc);
    ok &= path("6(19,2) 4(19,1) 4(18,0) 4(16,0) 2(3,0) 4(1,0) 4(0,1) 4(0,2) 2(0,7) 4(0,8) 4(1,9) 4(3,9) 2(16,9) 4(18,9) 4(19,8) 5(19,7)");
    BeginPath(dc);
    MoveToEx(dc, 0, 19, nullptr);
    ArcTo(dc, 2, 2, 28, 18, 28, 10, 15, 2);
    EndPath(dc);
    check("round shapes", ok && path("6(0,19) 2(27,10) 4(27,5) 4(21,2) 4(15,2)"));

    begin();
    const POINT curve[] = {{0, 0}, {30, 0}, {38, 10}, {38, 22}}, knot[] = {{21, 24}, {39, 1}, {2, 38}, {21, 30}};
    BeginPath(dc);
    PolyBezier(dc, curve, 4);
    EndPath(dc);
    ok = FlattenPath(dc) && path("6(0,0) 2(10,0) 2(19,2) 2(25,4) 2(30,7) 2(34,10) 2(36,14) 2(38,18) 2(38,22)");
    BeginPath(dc);
    PolyBezier(dc, knot, 4);
    EndPath(dc);
    ok &= FlattenPath(dc) && path("6(21,24) 2(24,20) 2(25,18) 2(26,17) 2(26,16) 2(24,18) 2(21,21) 2(17,26) 2(16,29) 2(16,31) 2(18,31) 2(21,30)");
    check("curves as lines", ok);

    begin();
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok = FillPath(dc) && is(30, 30, red) && is(20, 20, red) && is(115, 100, white) && is(125, 20, white) && count(black) == 0 && path("none");
    check("filled", ok);

    begin();
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok = StrokePath(dc) && is(60, 20, black) && is(20, 60, white) && is(30, 30, white) && count(red) == 0;
    begin();
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok &= StrokeAndFillPath(dc) && is(60, 20, black) && is(20, 60, black) && is(30, 30, red);
    check("the lines", ok);

    begin();
    BeginPath(dc);
    boxes();
    EndPath(dc);
    ok = FillPath(dc) && is(40, 30, red) && is(80, 60, white) && is(120, 100, red);
    SetPolyFillMode(dc, WINDING);
    BeginPath(dc);
    boxes();
    EndPath(dc);
    check("one over the other", ok && FillPath(dc) && is(40, 30, red) && is(80, 60, red) && is(120, 100, red));

    begin();
    HPEN pen = CreatePen(PS_SOLID, 10, 0);
    HGDIOBJ before = SelectObject(dc, pen);
    BeginPath(dc);
    MoveToEx(dc, 40, 40, nullptr);
    LineTo(dc, 120, 40);
    LineTo(dc, 120, 100);
    EndPath(dc);
    ok = WidenPath(dc);
    SetPolyFillMode(dc, WINDING);
    ok &= FillPath(dc) && is(80, 37, red) && is(80, 43, red) && is(80, 47, white) && is(80, 33, white) && is(37, 40, red) && is(117, 90, red) &&
          is(118, 42, red) && is(123, 90, red) && is(127, 90, white) && is(100, 70, white);
    SelectObject(dc, before);
    DeleteObject(pen);
    check("as wide as the pen", ok);

    begin();
    BeginPath(dc);
    Ellipse(dc, 0, 0, 20, 20);
    EndPath(dc);
    HRGN region = PathToRegion(dc);
    RECT box{};
    ok = region && GetRgnBox(region, &box) == COMPLEXREGION && box.left == 1 && box.top == 1 && box.right == 19 && box.bottom == 19;
    ok &= PtInRegion(region, 10, 10) && !PtInRegion(region, 2, 2) && path("none");
    DeleteObject(region);
    check("a region", ok);

    begin();
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok = SelectClipPath(dc, RGN_COPY);
    PatBlt(dc, 0, 0, W, H, PATCOPY);
    SelectClipRgn(dc, nullptr);
    ok &= is(30, 30, red) && is(115, 100, white) && is(10, 10, white);
    IntersectClipRect(dc, 0, 0, W, 60);
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok &= SelectClipPath(dc, RGN_DIFF);
    PatBlt(dc, 0, 0, W, H, BLACKNESS);
    SelectClipRgn(dc, nullptr);
    ok &= is(30, 30, red) && is(150, 30, black) && is(10, 10, black) && is(150, 100, white) && !SelectClipPath(dc, 6);
    check("the clip", ok);

    begin();
    SetViewportOrgEx(dc, 30, 10, nullptr);
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok = path("6(20,20) 2(120,20) 2(20,120)");
    SetViewportOrgEx(dc, 0, 0, nullptr);
    ok &= path("6(50,30) 2(150,30) 2(50,130)") && FillPath(dc) && is(60, 40, red) && is(40, 40, white);
    check("moved", ok);

    begin(LAYOUT_RTL);
    BeginPath(dc);
    triangle();
    EndPath(dc);
    ok = path("6(20,20) 2(120,20) 2(20,120)") && FillPath(dc) && is(30, 30, red);
    SetLayout(dc, 0);
    check("from the right", ok && is(W - 31, 30, red) && is(30, 30, white));

    begin();
    BeginPath(dc);
    triangle();
    EndPath(dc);
    const int saved = SaveDC(dc);
    AbortPath(dc);
    ok = path("none") && RestoreDC(dc, saved);
    check("saved", ok && path("6(20,20) 2(120,20) 2(20,120)"));

    // A letter both ways: the same place and about as much ink.
    begin();
    HFONT font = CreateFontW(-100, 0, 0, 0, FW_BOLD, 0, 0, 0, 0, 0, 0, NONANTIALIASED_QUALITY, 0, L"Arial");
    before = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    BeginPath(dc);
    TextOutW(dc, 20, 10, L"OL", 2);
    EndPath(dc);
    ok = count(white) == W * H && FillPath(dc);
    const int letters = count(red);
    SetTextColor(dc, black);
    TextOutW(dc, 20, 10, L"OL", 2);
    const int left = count(red), ink = count(black);
    if (!(letters > 2000 && left < letters / 10 && abs(ink - letters) < letters / 10)) ok = false, printf("    %d %d %d\n", letters, left, ink);
    SelectObject(dc, before);
    DeleteObject(font);
    check("letters", ok);

    begin();
    const POINT way[] = {{20, 20}, {100, 20}, {140, 20}, {140, 100}, {100, 100}, {20, 130}, {60, 130}};
    const BYTE kinds[] = {PT_MOVETO, PT_LINETO, PT_BEZIERTO, PT_BEZIERTO, PT_BEZIERTO | PT_CLOSEFIGURE, PT_MOVETO, PT_LINETO};
    ok = PolyDraw(dc, way, kinds, 7) && is(60, 20, black) && is(40, 130, black) && is(60, 60, black) && is(60, 80, white) && is(80, 130, white);
    check("PolyDraw", ok);

    printf("  %d wrong\n", wrong);
    return wrong;
}
