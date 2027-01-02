// What GetGlyphOutline says: how large a glyph is and where it starts in each format, its pictures, and its contours, also through a matrix
// and of a font that is turned, slanted or made bold. The font is made here, without instructions.
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

using Bytes = std::vector<BYTE>;

static void put(Bytes& b, std::initializer_list<int> v) { for (int x : v) { b.push_back(BYTE(x >> 8)); b.push_back(BYTE(x)); } }
static void put4(Bytes& b, DWORD v) { put(b, {int(v >> 16), int(v & 0xffff)}); }

struct Point { int x, y, on; };
using Contour = std::vector<Point>;
struct Shape { const char* name; int advance; std::vector<Contour> contours; };

static Bytes glyph(const Shape& s, int& left) {
    Bytes g;
    left = 0;
    if (s.contours.empty()) return g;
    int l = 9999, r = -9999, b = 9999, t = -9999, n = 0;
    for (auto& c : s.contours) for (auto& p : c) l = std::min(l, p.x), r = std::max(r, p.x), b = std::min(b, p.y), t = std::max(t, p.y);
    left = l;
    put(g, {int(s.contours.size()), l, b, r, t});
    for (auto& c : s.contours) put(g, {(n += int(c.size())) - 1});
    put(g, {0});
    for (auto& c : s.contours) for (auto& p : c) g.push_back(BYTE(p.on));
    int at = 0;
    for (auto& c : s.contours) for (auto& p : c) put(g, {p.x - at}), at = p.x;
    at = 0;
    for (auto& c : s.contours) for (auto& p : c) put(g, {p.y - at}), at = p.y;
    return g;
}

static Bytes font(const std::vector<Shape>& shapes) {
    const int n = int(shapes.size());
    Bytes glyf, loca, hmtx, head, hhea, maxp, os2, name, post, cmap;
    for (const Shape& s : shapes) {
        int left;
        const Bytes g = glyph(s, left);
        put4(loca, DWORD(glyf.size()));
        glyf.insert(glyf.end(), g.begin(), g.end());
        while (glyf.size() & 3) glyf.push_back(0);
        put(hmtx, {s.advance, left});
    }
    put4(loca, DWORD(glyf.size()));
    put4(head, 0x10000); put4(head, 0x10000); put4(head, 0); put4(head, 0x5f0f3cf5);
    put(head, {0, 1000, 0, 0, 0, 0, 0, 0, 0, 0, -100, -200, 1000, 1000, 0, 8, 2, 1, 0});
    put4(hhea, 0x10000); put(hhea, {800, -200, 0, 700, -60, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, n});
    put4(maxp, 0x10000); put(maxp, {n, 64, 8, 64, 8, 2, 8, 8, 8, 4, 64, 512, 4, 3});
    put(os2, {3, 500, 400, 5, 0, 650, 700, 0, 140, 650, 700, 0, 480, 50, 250, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x504e, 0x5420, 0x40, 0x21, 0x21 + n - 1,
              800, -200, 0, 800, 200, 0, 1, 0, 0, 500, 700, 0, 0x20, 1});
    put4(post, 0x30000); for (int i = 0; i < 7; i++) put4(post, 0);
    put(cmap, {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x21 + n - 1, 0xffff, 0, 0x21, 0xffff, (1 - 0x21) & 0xffff, 1, 0, 0});
    const wchar_t* names[] = {L"PocketNT Outline", L"Regular", L"PocketNT Outline", L"PocketNT Outline"};
    Bytes text;
    put(name, {0, 4, 6 + 4 * 12});
    for (int i = 0; i < 4; i++) {
        put(name, {3, 1, 0x409, i + 1, 2 * lstrlenW(names[i]), int(text.size())});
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

static FIXED fixed(double v) {
    const LONG l = LONG(v * 65536 + (v < 0 ? -0.5 : 0.5));
    FIXED f;
    memcpy(&f, &l, sizeof f);
    return f;
}
static double real(FIXED f) { return f.value + f.fract / 65536.0; }

static const struct { const char* name; UINT format; } kFormats[] = {{"metrics", GGO_METRICS}, {"bitmap", GGO_BITMAP}, {"gray2", GGO_GRAY2_BITMAP}, {"gray4", GGO_GRAY4_BITMAP},
                                                                     {"gray8", GGO_GRAY8_BITMAP}, {"native", GGO_NATIVE}, {"bezier", GGO_BEZIER}};

static BYTE data[65536];

static void contours(DWORD n) {
    for (DWORD o = 0; o < n;) {
        auto* h = reinterpret_cast<TTPOLYGONHEADER*>(data + o);
        printf("    from %g %g", real(h->pfxStart.x), real(h->pfxStart.y));
        for (DWORD p = o + sizeof *h; p < o + h->cb;) {
            auto* c = reinterpret_cast<TTPOLYCURVE*>(data + p);
            printf(c->wType == TT_PRIM_LINE ? ", line" : c->wType == TT_PRIM_QSPLINE ? ", spline" : ", curve");
            for (int i = 0; i < c->cpfx; i++) printf(" %.2f %.2f", real(c->apfx[i].x), real(c->apfx[i].y));
            p += DWORD(4 + c->cpfx * sizeof(POINTFX));
        }
        puts("");
        o += h->cb;
    }
}

// Each format on a line, those that say the same together.
static void glyph_lines(HDC dc, int glyph, const double (&m)[4], bool pictures) {
    const MAT2 mat{fixed(m[0]), fixed(m[1]), fixed(m[2]), fixed(m[3])};
    char last[100] = "";
    for (auto& f : kFormats) {
        GLYPHMETRICS g{};
        DWORD n = GetGlyphOutlineW(dc, glyph, f.format | GGO_GLYPH_INDEX, &g, 0, nullptr, &mat);
        char line[100];
        sprintf(line, "%u x %u at %ld %ld, on %d %d", g.gmBlackBoxX, g.gmBlackBoxY, g.gmptGlyphOrigin.x, g.gmptGlyphOrigin.y, g.gmCellIncX, g.gmCellIncY);
        if (strcmp(line, last)) printf("%s   %s: %s", *last ? "\n" : "", f.name, line);
        else printf("; %s", f.name);
        strcpy(last, line);
        if (f.format != GGO_METRICS) printf(" (%ld)", long(n));
    }
    puts("");
    if (!pictures) return;
    for (auto& f : kFormats) {
        GLYPHMETRICS g{};
        DWORD n = GetGlyphOutlineW(dc, glyph, f.format | GGO_GLYPH_INDEX, &g, 0, nullptr, &mat);
        if (f.format == GGO_METRICS || n == 0 || n == GDI_ERROR || n > sizeof data || GetGlyphOutlineW(dc, glyph, f.format | GGO_GLYPH_INDEX, &g, n, data, &mat) != n) continue;
        printf("   %s\n", f.name);
        if (f.format == GGO_NATIVE || f.format == GGO_BEZIER) {
            contours(n);
            continue;
        }
        const DWORD stride = n / g.gmBlackBoxY;
        for (DWORD y = 0; y < g.gmBlackBoxY; y++) {
            printf("    ");
            for (DWORD x = 0; x < g.gmBlackBoxX; x++) {
                if (f.format == GGO_BITMAP) putchar(data[y * stride + x / 8] >> (7 - x % 8) & 1 ? '#' : '.');
                else printf("%3d", data[y * stride + x]);
            }
            puts("");
        }
    }
}

int main() {
    const std::vector<Shape> shapes{
        {"missing", 500, {{{0, 0, 1}, {0, 500, 1}, {400, 500, 1}, {400, 0, 1}}}},
        {"box", 520, {{{130, 0, 1}, {130, 680, 1}, {390, 680, 1}, {390, 0, 1}}}},
        {"below", 610, {{{-70, -180, 1}, {-70, 220, 1}, {580, 220, 1}, {580, -180, 1}}}},
        {"round", 710, {{{350, -20, 1}, {40, -20, 0}, {40, 340, 1}, {40, 700, 0}, {350, 700, 1}, {660, 700, 0}, {660, 340, 1}, {660, -20, 0}}}},
        {"no point on", 700, {{{40, 0, 0}, {40, 600, 0}, {640, 600, 0}, {640, 0, 0}}}},
        {"start twice", 600, {{{100, 100, 1}, {100, 500, 1}, {500, 500, 1}, {500, 100, 1}, {100, 100, 1}}}},
        {"hole", 800, {{{60, 0, 1}, {60, 700, 1}, {740, 700, 1}, {740, 0, 1}}, {{200, 140, 1}, {600, 140, 1}, {600, 560, 1}, {200, 560, 1}}}},
        {"thin", 300, {{{111, 0, 1}, {111, 700, 1}, {126, 700, 1}, {126, 0, 1}}}},
        {"flat", 710, {{{50, 311, 1}, {50, 326, 1}, {650, 326, 1}, {650, 311, 1}}}},
        {"nothing", 310, {}},
    };
    Bytes file = font(shapes);
    DWORD count = 0;
    HANDLE added = AddFontMemResourceEx(file.data(), DWORD(file.size()), nullptr, &count);
    HDC dc = CreateCompatibleDC(nullptr);
    const struct { const char* name; int height, turned, weight; BOOL italic; } fonts[] = {
        {"plain", -20, 0, 400, FALSE}, {"large", -50, 0, 400, FALSE}, {"slanted", -20, 0, 400, TRUE}, {"bold", -20, 0, 700, FALSE}, {"turned", -20, 900, 400, FALSE}, {"askew", -20, 300, 400, FALSE}};
    const struct { const char* name; double m[4]; } matrices[] = {{"as it is", {1, 0, 0, 1}}, {"half", {0.5, 0, 0, 0.5}}, {"wide", {2, 0, 0, 1}}, {"turned", {0, 1, -1, 0}}, {"slanted", {1, 0, 0.25, 1}}};
    for (auto& f : fonts) {
        HFONT font = CreateFontW(f.height, 0, f.turned, f.turned, f.weight, f.italic, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"PocketNT Outline");
        HGDIOBJ old = SelectObject(dc, font);
        wchar_t face[32] = L"";
        GetTextFaceW(dc, 32, face);
        printf("%s: %ls\n", f.name, face);
        for (int i = 1; i < int(shapes.size()); i++)
            for (auto& m : matrices) {
                const bool first = &m == matrices;
                if (!first && (f.height != -20 || (i != 1 && i != 3 && i != 9))) continue;
                printf("  %s, %s\n", shapes[i].name, m.name);
                glyph_lines(dc, i, m.m, first && (&f == fonts || (!strcmp(f.name, "bold") && (i == 1 || i == 7 || i == 8)) || (!strcmp(f.name, "slanted") && i == 1)));
            }
        if (&f == fonts) {
            puts("with room for 0, 10 and 10000 bytes");
            const MAT2 same{fixed(1), fixed(0), fixed(0), fixed(1)};
            for (int i : {1, 9})
                for (auto& format : kFormats) {
                    printf("  %s, %s:", shapes[i].name, format.name);
                    for (DWORD room : {0, 10, 10000}) {
                        GLYPHMETRICS g;
                        memset(&g, 0x11, sizeof g);
                        const DWORD n = GetGlyphOutlineW(dc, i, format.format | GGO_GLYPH_INDEX, &g, room, data, &same);
                        printf(" %ld%s", long(n), g.gmCellIncX == 0x1111 ? " and no metrics" : "");
                    }
                    puts("");
                }
            GLYPHMETRICS g;
            printf("  no matrix: %ld\n", long(GetGlyphOutlineW(dc, 1, GGO_METRICS | GGO_GLYPH_INDEX, &g, 0, nullptr, nullptr)));
        }
        SelectObject(dc, old);
        DeleteObject(font);
    }
    DeleteDC(dc);
    if (added) RemoveFontMemResourceEx(added);
}
