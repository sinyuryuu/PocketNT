// Which size a font gets for a LOGFONT's height, and the heights and widths of it. A size is whole; a font can have tables of how far its glyphs
// go up and down at each size (VDMX) and how wide they are (hdmx). The fonts are made here, one without such tables and others with them.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

using Bytes = std::vector<BYTE>;

static void put(Bytes& b, std::initializer_list<int> v) { for (int x : v) { b.push_back(BYTE(x >> 8)); b.push_back(BYTE(x)); } }
static void put4(Bytes& b, DWORD v) { put(b, {int(v >> 16), int(v & 0xffff)}); }

enum { kGlyphs = 5, kFirst = 8, kLast = 40 };

// Of the sizes 8 to 40: up 9/8 of the size and down 1/4, except that 12 is as high as 13, and 20 to 22 are left out.
static Bytes vdmx(int set) {
    Bytes b, rows;
    int n = 0;
    for (int em = kFirst; em <= kLast; em++) {
        if (em >= 20 && em <= 22) continue;
        const int of = em == 12 ? 13 : em;
        put(rows, {em, of * 9 / 8, -(of / 4)});
        n++;
    }
    put(b, {1, 1, 1, set << 8 | 1, 1 << 8 | 1, 12, n, kFirst << 8 | kLast});
    b.insert(b.end(), rows.begin(), rows.end());
    return b;
}

// Of the sizes 10 to 16: every glyph twice as wide as the size says, and one more for each glyph.
static Bytes hdmx() {
    Bytes b;
    put(b, {0, 7, 0, 8});
    for (int em = 10; em <= 16; em++)
        for (int x : {em, 2 * em + 3, 0, 2 * em, 2 * em + 1, 2 * em + 2, 2 * em + 3, 0}) b.push_back(BYTE(x));
    return b;
}

static Bytes font(const wchar_t* called, const Bytes& heights, const Bytes& widths) {
    Bytes glyf, loca, hmtx, head, hhea, maxp, os2, name, post, cmap;
    for (int i = 0; i < kGlyphs; i++) {
        put4(loca, DWORD(glyf.size()));
        put(glyf, {1, 0, 0, 400, 700, 3, 0});
        for (int k = 0; k < 4; k++) glyf.push_back(1);
        put(glyf, {0, 0, 400, 0, 0, 700, 0, -700, 0});
        put(hmtx, {310 + 110 * i, 0});
    }
    put4(loca, DWORD(glyf.size()));
    put4(head, 0x10000); put4(head, 0x10000); put4(head, 0); put4(head, 0x5f0f3cf5);
    put(head, {0x18, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1230, 700, 0, 8, 2, 1, 0});
    put4(hhea, 0x10000); put(hhea, {900, -300, 0, 800, 0, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, kGlyphs});
    put4(maxp, 0x10000); put(maxp, {kGlyphs, 4, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0});
    put(os2, {3, 520, 400, 5, 0, 650, 700, 0, 140, 650, 700, 0, 480, 50, 250, 0, 0x0200, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x504e, 0x5420, 0x40, 0x21,
              0x21 + kGlyphs - 2, 900, -300, 0, 900, 300, 0, 1, 0, 0, 500, 700, 0, 0x20, 1});
    put4(post, 0x30000); for (int i = 0; i < 7; i++) put4(post, 0);
    put(cmap, {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x21 + kGlyphs - 2, 0xffff, 0, 0x21, 0xffff, (1 - 0x21) & 0xffff, 1, 0, 0});
    const wchar_t* names[] = {called, L"Regular", called, called};
    const int ids[] = {1, 2, 3, 4};
    Bytes text;
    put(name, {0, 4, 6 + 4 * 12});
    for (int i = 0; i < 4; i++) {
        put(name, {3, 1, 0x409, ids[i], 2 * lstrlenW(names[i]), int(text.size())});
        for (const wchar_t* p = names[i]; *p; p++) put(text, {*p});
    }
    name.insert(name.end(), text.begin(), text.end());
    struct Table { const char* tag; const Bytes* data; };
    std::vector<Table> tables{{"OS/2", &os2}};
    if (!heights.empty()) tables.push_back({"VDMX", &heights});
    tables.insert(tables.end(), {{"cmap", &cmap}, {"glyf", &glyf}});
    if (!widths.empty()) tables.push_back({"hdmx", &widths});
    tables.insert(tables.end(), {{"head", &head}, {"hhea", &hhea}, {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}, {"name", &name}, {"post", &post}});
    const int n = int(tables.size());
    Bytes file, all;
    put4(file, 0x10000); put(file, {n, 128, 3, n * 16 - 128});
    for (auto& t : tables) {
        DWORD sum = 0;
        for (size_t i = 0; i < t.data->size(); i++) sum += DWORD((*t.data)[i]) << (24 - 8 * (i & 3));
        for (int i = 0; i < 4; i++) file.push_back(BYTE(t.tag[i]));
        put4(file, sum); put4(file, DWORD(12 + n * 16 + all.size())); put4(file, DWORD(t.data->size()));
        all.insert(all.end(), t.data->begin(), t.data->end());
        while (all.size() & 3) all.push_back(0);
    }
    file.insert(file.end(), all.begin(), all.end());
    return file;
}

static void widths(HDC dc) {
    int w[4] = {};
    GetCharWidth32W(dc, 0x21, 0x24, w);
    SIZE line{};
    GetTextExtentPoint32W(dc, L"!\"#$", 4, &line);
    printf(" widths");
    for (int x : w) printf(" %d", x);
    printf(" line %ld", line.cx);
}

static void show(HDC dc, const wchar_t* face, int height) {
    HFONT f = CreateFontW(height, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    HGDIOBJ old = SelectObject(dc, f);
    TEXTMETRICW t;
    GetTextMetricsW(dc, &t);
    printf("%4d: size %ld, %ld up %ld down, average %ld largest %ld,", height, t.tmHeight - t.tmInternalLeading, t.tmAscent, t.tmDescent, t.tmAveCharWidth, t.tmMaxCharWidth);
    widths(dc);
    puts("");
    SelectObject(dc, old);
    DeleteObject(f);
}

int main() {
    const wchar_t* names[] = {L"PocketNT Plain", L"PocketNT Tables", L"PocketNT Other Set"};
    const Bytes none, files[] = {font(names[0], none, none), font(names[1], vdmx(1), hdmx()), font(names[2], vdmx(0), none)};
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), 64, -64, 1, 32}};
    void* pixels;
    HBITMAP picture = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
    HGDIOBJ before = SelectObject(dc, picture);
    SetGraphicsMode(dc, GM_ADVANCED);
    HANDLE added[3];
    for (int i = 0; i < 3; i++) {
        DWORD count = 0;
        added[i] = AddFontMemResourceEx(const_cast<BYTE*>(files[i].data()), DWORD(files[i].size()), nullptr, &count);
        printf("%ls, %lu font\n", names[i], count);
        for (int h : {-7, -11, -12, -15, -16, -21, -50, 7, 9, 10, 13, 14, 16, 17, 18, 21, 22, 26, 28, 33, 60}) show(dc, names[i], h);
    }
    puts("the widths of the table");
    struct { const char* say; int height, turn, weight, italic, quality; float x, y; } cases[] = {
        {"bold", -12, 0, 700, 0, CLEARTYPE_QUALITY, 1, 1},       {"italic", -12, 0, 400, 1, CLEARTYPE_QUALITY, 1, 1},
        {"no antialiasing", -12, 0, 400, 0, NONANTIALIASED_QUALITY, 1, 1}, {"natural", -12, 0, 400, 0, CLEARTYPE_NATURAL_QUALITY, 1, 1},
        {"turned", -12, 900, 400, 0, CLEARTYPE_QUALITY, 1, 1},   {"size not in it", -17, 0, 400, 0, CLEARTYPE_QUALITY, 1, 1},
    };
    for (auto& c : cases) {
        HFONT f = CreateFontW(c.height, 0, c.turn, c.turn, c.weight, DWORD(c.italic), 0, 0, DEFAULT_CHARSET, 0, 0, DWORD(c.quality), 0, names[1]);
        HGDIOBJ old = SelectObject(dc, f);
        printf("%-15s", c.say);
        widths(dc);
        puts("");
        SelectObject(dc, old);
        DeleteObject(f);
    }
    SelectObject(dc, before);
    DeleteDC(dc);
    DeleteObject(picture);
    for (HANDLE h : added) if (h) RemoveFontMemResourceEx(h);
}
