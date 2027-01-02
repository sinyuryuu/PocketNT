// How text is drawn in a font that the test makes: slanted where the font has no italic letters, and a contour that has control points of
// curves only.
#include <windows.h>
#include <algorithm>
#include <cstdio>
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
    const wchar_t* names[] = {L"PocketNT Slanted", L"Regular", L"PocketNT Slanted", L"PocketNT Slanted"};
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

enum { W = 400, H = 300 };

int main() {
    const std::vector<Shape> shapes{
        {"missing", 500, {{{0, 0, 1}, {0, 500, 1}, {400, 500, 1}, {400, 0, 1}}}},
        {"box", 520, {{{130, 0, 1}, {130, 680, 1}, {390, 680, 1}, {390, 0, 1}}}},
        {"curves only", 700, {{{40, 0, 0}, {40, 600, 0}, {640, 600, 0}, {640, 0, 0}}}},
    };
    Bytes file = font(shapes);
    DWORD count = 0;
    HANDLE added = AddFontMemResourceEx(file.data(), DWORD(file.size()), nullptr, &count);
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), W, -H, 1, 32}};
    DWORD* pixels;
    HBITMAP picture = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    SelectObject(dc, picture);
    for (BOOL italic : {FALSE, TRUE}) {
        HFONT made = CreateFontW(-200, 0, 0, 0, 400, italic, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"PocketNT Slanted");
        HGDIOBJ old = SelectObject(dc, made);
        wchar_t face[32] = L"";
        GetTextFaceW(dc, 32, face);
        printf("%ls%s\n", face, italic ? ", italic" : "");
        for (WORD i = 1; i < 3; i++) {
            PatBlt(dc, 0, 0, W, H, WHITENESS);
            ExtTextOutW(dc, 50, 50, ETO_GLYPH_INDEX, nullptr, reinterpret_cast<LPCWSTR>(&i), 1, nullptr);
            GdiFlush();
            int top = H, bottom = -1, first[H], last[H];
            for (int y = 0; y < H; y++) {
                first[y] = W, last[y] = -1;
                for (int x = 0; x < W; x++)
                    if (!(pixels[y * W + x] & 0xffffff)) first[y] = std::min(first[y], x), last[y] = x;
                if (last[y] >= 0) top = std::min(top, y), bottom = y;
            }
            printf("  %s: ", shapes[i].name);
            if (bottom <= top) {
                puts("nothing");
                continue;
            }
            // A few pixels from the ends, where the corners of a box are.
            const int a = top + 2, b = bottom - 2;
            printf("about %d high, the left side goes %.2f to the right for each row up", (bottom - top + 3) / 5 * 5, double(first[a] - first[b]) / (b - a));
            int wider = 0;
            for (int y = a; y <= (a + b) / 2; y++) wider = std::max(wider, std::abs((last[y] - first[y]) - (last[bottom - (y - top)] - first[bottom - (y - top)])));
            printf(", above and below %s\n", wider <= 2 ? "the same" : "different");
        }
        SelectObject(dc, old);
        DeleteObject(made);
    }
    DeleteDC(dc);
    DeleteObject(picture);
    if (added) RemoveFontMemResourceEx(added);
}
