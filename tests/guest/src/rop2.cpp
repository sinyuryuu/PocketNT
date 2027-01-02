// SetROP2: how a pen and the inside of a shape are mixed with what is there. Programs draw a selection's frame or a crosshair in
// R2_NOT, R2_XORPEN or R2_NOTXORPEN, and take it away by drawing it again. At joints, under a wide outline and in a Rectangle a pixel
// is mixed once. Any other thin outline goes over the inside, and where thin lines cross they are mixed twice. Which pixels of a round
// or sloping outline those are is a matter of each one's geometry, so the test says in words how many of them there are.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>

constexpr int kSize = 64;
constexpr DWORD kGround = 0x123456;
static DWORD* px;
static HDC dc;

static void clear(DWORD v = kGround) {
    GdiFlush();
    for (int i = 0; i < kSize * kSize; ++i) px[i] = v;
}
static DWORD at(int x, int y) {
    GdiFlush();
    return px[y * kSize + x] & 0xFFFFFF;
}

static const POINT kSteps[] = {{6, 50}, {6, 10}, {30, 10}, {30, 50}, {56, 50}, {56, 20}};  // no two lines share more than a joint
static const POINT kPolygon[] = {{8, 8}, {56, 14}, {44, 54}, {14, 46}};
static const char* const kShapes[] = {"LineTo", "Polyline", "PolylineTo", "PolyBezier", "Rectangle", "Ellipse", "RoundRect", "Polygon"};
static void draw(int shape) {
    static const POINT curve[] = {{6, 50}, {16, 0}, {46, 0}, {56, 50}};
    switch (shape) {
    case 0: MoveToEx(dc, 5, 7, nullptr); LineTo(dc, 50, 40); LineTo(dc, 50, 10); LineTo(dc, 20, 50); break;
    case 1: Polyline(dc, kSteps, 6); break;
    case 2: MoveToEx(dc, 2, 50, nullptr); PolylineTo(dc, kSteps, 6); break;
    case 3: PolyBezier(dc, curve, 4); break;
    case 4: Rectangle(dc, 10, 12, 50, 40); break;
    case 5: Ellipse(dc, 10, 12, 50, 40); break;
    case 6: RoundRect(dc, 10, 12, 50, 40, 12, 12); break;
    case 7: Polygon(dc, kPolygon, 4); break;
    }
}

static const char* share(int n, int of) { return n * 10 < of ? "none or a few" : n * 4 < of ? "some" : n * 4 <= of * 3 ? "about half" : "most"; }

int main() {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), kSize, -kSize, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0));
    const COLORREF orange = RGB(255, 128, 0);
    HPEN pen = CreatePen(PS_SOLID, 1, orange), wide = CreatePen(PS_SOLID, 5, orange), dashed = CreatePen(PS_DASH, 1, orange);
    HBRUSH brush = CreateSolidBrush(orange), other = CreateSolidBrush(RGB(0, 64, 255)), hatched = CreateHatchBrush(HS_CROSS, orange);
    HGDIOBJ no_pen = GetStockObject(NULL_PEN), no_brush = GetStockObject(NULL_BRUSH);

    static const char* const names[] = {"BLACK", "NOTMERGEPEN", "MASKNOTPEN", "NOTCOPYPEN", "MASKPENNOT", "NOT", "XORPEN", "NOTMASKPEN",
                                        "MASKPEN", "NOTXORPEN", "NOP", "MERGENOTPEN", "COPYPEN", "MERGEPENNOT", "MERGEPEN", "WHITE"};
    printf("at first: %d\n", GetROP2(dc));
    for (int mode = R2_BLACK; mode <= R2_WHITE; ++mode) {
        SetROP2(dc, mode);
        clear();
        SelectObject(dc, pen);
        MoveToEx(dc, 0, 10, nullptr);
        LineTo(dc, kSize, 10);
        SelectObject(dc, no_pen);
        SelectObject(dc, brush);
        Rectangle(dc, 10, 20, 50, 50);
        printf("R2_%s: line %06lx, inside %06lx\n", names[mode - 1], at(30, 10), at(30, 35));
    }

    // Once it is there, twice it is gone, with the byte of a pixel that is no colour.
    SetBkMode(dc, TRANSPARENT);
    const struct { const char* name; HGDIOBJ pen, brush; } tools[] = {
        {"thin", pen, no_brush}, {"wide", wide, no_brush}, {"dashed", dashed, no_brush}, {"thin and filled", pen, other},
        {"wide and filled", wide, other}, {"thin and hatched", pen, hatched}, {"no pen", no_pen, other}};
    for (const auto& t : tools) {
        int there = 0, expected = 0, left = 0;
        for (int mode : {R2_NOT, R2_XORPEN, R2_NOTXORPEN})
            for (int shape = 0; shape < 8; ++shape) {
                SetROP2(dc, mode);
                SelectObject(dc, t.pen);
                SelectObject(dc, t.brush);
                clear(0x5A000000 | kGround);
                draw(shape);
                GdiFlush();
                int changed = 0;
                for (int i = 0; i < kSize * kSize; ++i) changed += (px[i] & 0xFFFFFF) != kGround;
                there += changed != 0;
                expected += t.pen != no_pen || shape >= 4;
                draw(shape);
                GdiFlush();
                for (int i = 0; i < kSize * kSize; ++i) left += px[i] != (0x5A000000 | kGround);
            }
        printf("%s: %d of %d shapes drawn, %d pixels left after the second time\n", t.name, there, expected, left);
    }

    // The same pixels as in R2_COPYPEN, the pen's and the brush's.
    static DWORD plain[kSize * kSize];
    constexpr DWORD kPen = 0xFF8000, kBrush = 0x0040FF;
    for (int width : {1, 2, 5}) {
        HPEN p = CreatePen(PS_SOLID, width, orange);
        SelectObject(dc, p);
        SelectObject(dc, other);
        for (int shape = 1; shape < 8; ++shape) {
            SetROP2(dc, R2_COPYPEN);
            clear(0);
            draw(shape);
            GdiFlush();
            memcpy(plain, px, sizeof plain);
            SetROP2(dc, R2_XORPEN);
            clear();
            draw(shape);
            GdiFlush();
            int outline = 0, both = 0, wrong = 0;
            for (int i = 0; i < kSize * kSize; ++i) {
                const DWORD c = plain[i] & 0xFFFFFF, v = (px[i] & 0xFFFFFF) ^ kGround;
                outline += c == kPen;
                if (v == c) continue;
                if (c == kPen && v == (kPen ^ kBrush)) ++both;
                else ++wrong;
            }
            if (shape < 4) printf("%s, pen of %d: %d pixels differ from R2_COPYPEN's\n", kShapes[shape], width, both + wrong);
            else printf("%s, pen of %d: over the inside goes of the outline %s; otherwise wrong: %s\n", kShapes[shape], width, share(both, outline), share(wrong, outline));
        }
        // A cross in one call, and where it turns.
        const POINT cross[] = {{6, 15}, {40, 15}, {40, 5}, {20, 5}, {20, 30}};
        clear();
        Polyline(dc, cross, 5);
        printf("lines with a pen of %d: where they cross %06lx, where they join %06lx\n", width, at(20, 15), at(40, 15));
        SelectObject(dc, pen);
        DeleteObject(p);
    }

    // Where a thin outline goes over the inside, the brush comes first: with pen and not screen, each order has its own colour.
    SelectObject(dc, other);
    for (int shape = 5; shape < 8; ++shape) {
        SetROP2(dc, R2_COPYPEN);
        clear(0);
        draw(shape);
        GdiFlush();
        memcpy(plain, px, sizeof plain);
        SetROP2(dc, R2_MASKPENNOT);
        clear();
        draw(shape);
        GdiFlush();
        int outline = 0, pen_last = 0, brush_last = 0;
        for (int i = 0; i < kSize * kSize; ++i) {
            if ((plain[i] & 0xFFFFFF) != kPen) continue;
            const DWORD v = px[i] & 0xFFFFFF;
            ++outline;
            pen_last += v == (kPen & ~(kBrush & ~kGround));
            brush_last += v == (kBrush & ~(kPen & ~kGround));
        }
        printf("%s: brush, then pen: %s; pen, then brush: %s\n", kShapes[shape], share(pen_last, outline), share(brush_last, outline));
    }

    SetROP2(dc, R2_NOT);
    SelectObject(dc, no_brush);
    clear();
    Rectangle(dc, 10, 12, 50, 40);
    printf("a frame without a brush: side %06lx, corner %06lx, inside %06lx\n", at(30, 12), at(10, 12), at(30, 30));
    SelectObject(dc, no_pen);
    clear();
    Rectangle(dc, 10, 12, 50, 40);
    Ellipse(dc, 10, 12, 50, 40);
    printf("neither pen nor brush: %06lx %06lx\n", at(30, 12), at(30, 30));

    clear();
    SelectObject(dc, other);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, 20, 20, 40, 30);
    Rectangle(dc, 10, 12, 50, 40);
    printf("clipped: within %06lx, outside %06lx\n", at(30, 25), at(30, 35));
    SetROP2(dc, R2_BLACK);
    RestoreDC(dc, saved);
    Rectangle(dc, 10, 12, 50, 40);
    printf("after RestoreDC: mode %d, %06lx %06lx\n", GetROP2(dc), at(30, 25), at(30, 35));

    clear();
    PatBlt(dc, 0, 0, 30, kSize, PATCOPY);
    const RECT right{30, 0, kSize, kSize};
    FillRect(dc, &right, brush);
    printf("PatBlt and FillRect have no mix mode: %06lx %06lx\n", at(10, 10), at(40, 10));

    // A monochrome bitmap: a pixel is 0 or 1.
    HBITMAP mono = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    SelectObject(dc, mono);
    const auto ones = [&] {
        static BYTE bits[kSize * kSize / 8];
        GetBitmapBits(mono, sizeof bits, bits);
        int n = 0;
        for (BYTE b : bits)
            for (; b; b &= b - 1) ++n;
        return n;
    };
    const auto frame = [&](const char* name, int mode, HGDIOBJ p) {
        PatBlt(dc, 0, 0, kSize, kSize, BLACKNESS);
        PatBlt(dc, 0, 0, kSize / 2, kSize, WHITENESS);
        SetROP2(dc, mode);
        SelectObject(dc, p);
        SelectObject(dc, no_brush);
        const int before = ones();
        Rectangle(dc, 8, 8, 24, 24);  // all on the white half
        Rectangle(dc, 40, 8, 50, 18);
        const int once = ones();
        Rectangle(dc, 8, 8, 24, 24);
        Rectangle(dc, 40, 8, 50, 18);
        printf("monochrome, %s: %d, %d, %d\n", name, before, once, ones());
    };
    frame("R2_NOT", R2_NOT, GetStockObject(BLACK_PEN));
    frame("R2_XORPEN in white", R2_XORPEN, GetStockObject(WHITE_PEN));
    frame("R2_XORPEN in black", R2_XORPEN, GetStockObject(BLACK_PEN));
    frame("R2_XORPEN in light grey", R2_XORPEN, CreatePen(PS_SOLID, 1, RGB(200, 200, 200)));
    frame("R2_NOTXORPEN in black", R2_NOTXORPEN, GetStockObject(BLACK_PEN));
    printf("modes before: %d", SetROP2(dc, R2_WHITE));
    printf(" %d\n", SetROP2(dc, R2_COPYPEN));
}
