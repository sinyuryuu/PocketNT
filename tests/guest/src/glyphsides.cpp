// Where a glyph goes that has another start in the font's table of widths (hmtx) than in its outline (glyf): the former counts. The font is
// made here: squares of 100, and glyphs made of them. Shown are the outline's squares, the widths that programs are told, and where text drawn
// at half the size begins.
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <vector>

using Bytes = std::vector<BYTE>;

static void put(Bytes& b, std::initializer_list<int> v) { for (int x : v) { b.push_back(BYTE(x >> 8)); b.push_back(BYTE(x)); } }
static void put4(Bytes& b, DWORD v) { put(b, {int(v >> 16), int(v & 0xffff)}); }

// A square that begins at `at`; its head can say something else.
static Bytes square(int at, int said) {
    Bytes g;
    put(g, {1, said, 0, at + 100, 100, 3, 0});
    for (int i = 0; i < 4; i++) g.push_back(1);
    put(g, {at, 0, 100, 0, 0, 100, 0, -100});
    return g;
}

enum { kMetrics = 0x200, kCode = 0x100 };
// Two others, the second 300 to the right. Either can give its metrics to the whole, which can have instructions (none here).
static Bytes two(int first, int first_flags, int second, int second_flags) {
    Bytes g;
    put(g, {-1, 0, 0, 400, 100, 0x23 | first_flags, first, 0, 0, 3 | second_flags, second, 300, 0});
    if (second_flags & kCode) put(g, {0});
    return g;
}

struct Case { const char* name; int bearing; Bytes glyph; };

static Bytes font(const std::vector<Case>& glyphs) {
    const int n = int(glyphs.size());
    Bytes glyf, loca, hmtx, head, hhea, maxp, os2, name, post, cmap;
    for (const Case& c : glyphs) {
        put4(loca, DWORD(glyf.size()));
        glyf.insert(glyf.end(), c.glyph.begin(), c.glyph.end());
        while (glyf.size() & 3) glyf.push_back(0);
        put(hmtx, {500, c.bearing});
    }
    put4(loca, DWORD(glyf.size()));
    put4(head, 0x10000); put4(head, 0x10000); put4(head, 0); put4(head, 0x5f0f3cf5);
    put(head, {0, 1000, 0, 0, 0, 0, 0, 0, 0, 0, -100, 0, 1000, 1000, 0, 8, 2, 1, 0});
    put4(hhea, 0x10000); put(hhea, {800, -200, 0, 500, -60, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, n});
    put4(maxp, 0x10000); put(maxp, {n, 64, 8, 64, 8, 2, 8, 8, 8, 4, 64, 512, 4, 3});
    put(os2, {3, 500, 400, 5, 0, 650, 700, 0, 140, 650, 700, 0, 480, 50, 250, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x504e, 0x5420, 0x40, 0x21, 0x21 + n - 1,
              800, -200, 0, 800, 200, 0, 1, 0, 0, 500, 700, 0, 0x20, 1});
    put4(post, 0x30000); for (int i = 0; i < 7; i++) put4(post, 0);
    put(cmap, {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x21 + n - 1, 0xffff, 0, 0x21, 0xffff, (1 - 0x21) & 0xffff, 1, 0, 0});
    const wchar_t* names[] = {L"PocketNT Sides", L"Regular", L"PocketNT Sides", L"PocketNT Sides"};
    const int ids[] = {1, 2, 3, 4};
    Bytes text;
    put(name, {0, 4, 6 + 4 * 12});
    for (int i = 0; i < 4; i++) {
        put(name, {3, 1, 0x409, ids[i], 2 * lstrlenW(names[i]), int(text.size())});
        for (const wchar_t* p = names[i]; *p; p++) put(text, {*p});
    }
    name.insert(name.end(), text.begin(), text.end());
    struct { const char* tag; const Bytes* data; } tables[] = {{"OS/2", &os2}, {"cmap", &cmap}, {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
                                                               {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}, {"name", &name}, {"post", &post}};
    constexpr int kTables = ARRAYSIZE(tables);
    Bytes file, all;
    put4(file, 0x10000); put(file, {kTables, 128, 3, kTables * 16 - 128});
    for (auto& t : tables) {
        DWORD sum = 0;
        for (size_t i = 0; i < t.data->size(); i++) sum += DWORD((*t.data)[i]) << (24 - 8 * (i & 3));
        for (int i = 0; i < 4; i++) file.push_back(BYTE(t.tag[i]));
        put4(file, sum); put4(file, DWORD(12 + kTables * 16 + all.size())); put4(file, DWORD(t.data->size()));
        all.insert(all.end(), t.data->begin(), t.data->end());
        while (all.size() & 3) all.push_back(0);
    }
    file.insert(file.end(), all.begin(), all.end());
    return file;
}

// From where to where each contour goes.
static void outline(HDC dc, int glyph) {
    static BYTE data[8192];
    MAT2 m{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS gm;
    DWORD n = GetGlyphOutlineW(dc, glyph, GGO_NATIVE | GGO_GLYPH_INDEX, &gm, sizeof data, data, &m);
    if (n == GDI_ERROR) n = 0;
    for (DWORD o = 0; o < n;) {
        auto* h = reinterpret_cast<TTPOLYGONHEADER*>(data + o);
        int from = h->pfxStart.x.value, to = from;
        for (DWORD p = o + sizeof *h; p < o + h->cb;) {
            auto* c = reinterpret_cast<TTPOLYCURVE*>(data + p);
            for (int i = 0; i < c->cpfx; i++) {
                from = std::min(from, int(c->apfx[i].x.value));
                to = std::max(to, int(c->apfx[i].x.value));
            }
            p += DWORD(4 + c->cpfx * sizeof(POINTFX));
        }
        printf(" %d to %d,", from, to);
        o += h->cb;
    }
}

enum { W = 600, H = 300, PEN = 200 };

int main() {
    std::vector<Case> glyphs{
        {"missing", 0, square(0, 0)},
        {"as it is", 0, square(0, 0)},
        {"to the right", 80, square(0, 0)},
        {"to the left", -60, square(0, 0)},
        {"back", 0, square(40, 40)},
        {"head is wrong", 0, square(40, -20)},
        {"nothing", 50, {}},
        {"two", 0, two(2, 0, 3, 0)},
        {"two, moved", 30, two(2, 0, 3, 0)},
        {"as the first", 30, two(2, kMetrics, 3, 0)},
        {"as the second", 30, two(2, 0, 3, kMetrics)},
        {"as the last", 30, two(2, kMetrics, 3, kMetrics)},
        {"of two", 0, two(9, kMetrics, 1, 0)},
        {"code", 30, two(2, 0, 3, kCode)},
        {"code, as first", 30, two(2, kMetrics, 3, kCode)},
    };
    Bytes file = font(glyphs);
    DWORD count = 0;
    HANDLE added = AddFontMemResourceEx(file.data(), DWORD(file.size()), nullptr, &count);
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), W, -H, 1, 32}};
    DWORD* pixels;
    HBITMAP picture = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    SelectObject(dc, picture);
    HFONT whole = CreateFontW(-1000, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"PocketNT Sides");
    HFONT half = CreateFontW(-500, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"PocketNT Sides");
    HGDIOBJ old = SelectObject(dc, whole);
    wchar_t face[32] = L"";
    GetTextFaceW(dc, 32, face);
    printf("%lu font: %ls\n", count, face);
    if (!lstrcmpW(face, L"PocketNT Sides"))
        for (int i = 1; i < int(glyphs.size()); i++) {
            SelectObject(dc, whole);
            printf("%-15s", glyphs[i].name);
            outline(dc, i);
            ABC abc{};
            if (!glyphs[i].glyph.empty() && GetCharABCWidthsI(dc, i, 1, nullptr, &abc)) printf(" widths %d %u %d,", abc.abcA, abc.abcB, abc.abcC);
            SelectObject(dc, half);
            PatBlt(dc, 0, 0, W, H, WHITENESS);
            const WORD glyph = WORD(i);
            ExtTextOutW(dc, PEN, -200, ETO_GLYPH_INDEX, nullptr, reinterpret_cast<LPCWSTR>(&glyph), 1, nullptr);
            GdiFlush();
            int from = W;
            for (int at = 0; at < W * H; at++)
                if (!(pixels[at] & 0xffffff)) from = std::min(from, at % W);
            if (from < W) printf(" drawn from %d\n", from - PEN);
            else puts(" nothing drawn");
        }
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(picture);
    DeleteObject(whole);
    DeleteObject(half);
    if (added) RemoveFontMemResourceEx(added);
}
