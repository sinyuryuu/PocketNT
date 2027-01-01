// Glyphs whose parts the instructions of their font put in place. The font is made here: squares, and for each group of instructions
// a glyph of two squares. Shown is where the squares' points are, in font units. What a faulty program did does not count.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using Bytes = std::vector<BYTE>;

static void put(Bytes& b, std::initializer_list<int> v) { for (int x : v) { b.push_back(BYTE(x >> 8)); b.push_back(BYTE(x)); } }
static void put4(Bytes& b, DWORD v) { put(b, {int(v >> 16), int(v & 0xffff)}); }

enum : BYTE {
    SVTCAy, SVTCAx, SPVTCAy, SPVTCAx, SFVTCAy, SFVTCAx, SPVTL, SPVTLr, SFVTL, SFVTLr, SPVFS, SFVFS, GPV, GFV, SFVTPV, ISECT, SRP0, SRP1, SRP2, SZP0, SZP1,
    SZP2, SZPS, SLOOP, RTG, RTHG, SMD, ELSE, JMPR, SCVTCI, SSWCI, SSW, DUP, POP, CLEAR, SWAP, DEPTH, CINDEX, MINDEX, ALIGNPTS, UTP = 0x29, LOOPCALL, CALL,
    FDEF, ENDF, MDAP, MDAPr, IUPy, IUPx, SHP2, SHP1, SHC2, SHC1, SHZ2, SHZ1, SHPIX, IP, MSIRP, MSIRPr, ALIGNRP, RTDG, MIAP, MIAPr, WS = 0x42, RS, WCVTP, RCVT,
    GC, GCo, SCFS, MD, MDo, MPPEM, MPS, FLIPON, FLIPOFF, LT = 0x50, LTEQ, GT, GTEQ, EQ, NEQ, ODD, EVEN, IF, EIF, AND, OR, NOT, DELTAP1, SDB, SDS, ADD, SUB,
    DIV, MUL, ABS, NEG, FLOOR, CEILING, ROUND, WCVTF = 0x70, DELTAP2, DELTAP3, DELTAC1, SROUND = 0x76, JROT = 0x78, JROF, ROFF, RUTG = 0x7c, RDTG,
    FLIPPT = 0x80, FLIPRGON, FLIPRGOFF, SDPVTL = 0x86, SDPVTLr, GETINFO, IDEF = 0x89, ROLL, MAX, MIN, MDRP = 0xc0, MDRPmr = 0xcc, MIRP = 0xe0, MIRPmr = 0xec
};

// A program: instructions, and numbers that it puts on the stack.
struct Code {
    Bytes b;
    Code& operator()(std::initializer_list<int> ops) { for (int o : ops) b.push_back(BYTE(o)); return *this; }
    Code& n(std::initializer_list<int> v) { b.push_back(0x41); b.push_back(BYTE(v.size())); put(b, v); return *this; }
};

static Bytes square(const Bytes& code) {
    Bytes g;
    put(g, {1, 0, 0, 100, 100, 3, int(code.size())});
    g.insert(g.end(), code.begin(), code.end());
    for (int f : {1, 1, 1, 1}) g.push_back(BYTE(f));
    put(g, {0, 0, 100, 0, 0, 100, 0, -100});
    return g;
}

// Two squares, the second 300 to the right, or its point b on point a of the first.
static Bytes two(int part, const Bytes& code, int a = -1, int b = 0) {
    Bytes g;
    put(g, {-1, 0, 0, 400, 100, 0x23, part, 0, 0, a < 0 ? 0x103 : 0x101, part, a < 0 ? 300 : a, a < 0 ? 0 : b, int(code.size())});
    g.insert(g.end(), code.begin(), code.end());
    return g;
}

static Bytes font(const std::vector<Bytes>& glyphs, const Bytes& fpgm, const Bytes& prep, const Bytes& cvt) {
    const int n = int(glyphs.size());
    Bytes glyf, loca, hmtx, head, hhea, maxp, os2, name, post, cmap;
    for (const Bytes& g : glyphs) {
        put4(loca, DWORD(glyf.size()));
        glyf.insert(glyf.end(), g.begin(), g.end());
        while (glyf.size() & 3) glyf.push_back(0);
        put(hmtx, {500, 0});
    }
    put4(loca, DWORD(glyf.size()));
    put4(head, 0x10000); put4(head, 0x10000); put4(head, 0); put4(head, 0x5f0f3cf5);
    put(head, {0, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1000, 1000, 0, 8, 2, 1, 0});
    put4(hhea, 0x10000); put(hhea, {800, -200, 0, 500, 0, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, n});
    put4(maxp, 0x10000); put(maxp, {n, 64, 8, 64, 8, 2, 8, 8, 8, 4, 64, 512, 4, 2});
    put(os2, {3, 500, 400, 5, 0, 650, 700, 0, 140, 650, 700, 0, 480, 50, 250, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x504e, 0x5420, 0x40, 0x21, 0x21 + n - 1,
              800, -200, 0, 800, 200, 0, 1, 0, 0, 500, 700, 0, 0x20, 1});
    put4(post, 0x30000); for (int i = 0; i < 7; i++) put4(post, 0);
    put(cmap, {0, 1, 3, 1, 0, 12, 4, 32, 0, 4, 4, 1, 0, 0x21 + n - 1, 0xffff, 0, 0x21, 0xffff, (1 - 0x21) & 0xffff, 1, 0, 0});
    const wchar_t* names[] = {L"PocketNT Code", L"Regular", L"PocketNT Code", L"PocketNT Code"};
    const int ids[] = {1, 2, 3, 4};
    Bytes text;
    put(name, {0, 4, 6 + 4 * 12});
    for (int i = 0; i < 4; i++) {
        put(name, {3, 1, 0x409, ids[i], 2 * lstrlenW(names[i]), int(text.size())});
        for (const wchar_t* p = names[i]; *p; p++) put(text, {*p});
    }
    name.insert(name.end(), text.begin(), text.end());
    struct { const char* tag; const Bytes* data; } tables[] = {{"OS/2", &os2}, {"cmap", &cmap}, {"cvt ", &cvt}, {"fpgm", &fpgm}, {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
                                                               {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}, {"name", &name}, {"post", &post}, {"prep", &prep}};
    Bytes file, all;
    put4(file, 0x10000); put(file, {13, 128, 3, 80});
    DWORD at = 12 + 13 * 16;
    for (auto& t : tables) {
        DWORD sum = 0;
        for (size_t i = 0; i < t.data->size(); i++) sum += DWORD((*t.data)[i]) << (24 - 8 * (i & 3));
        for (int i = 0; i < 4; i++) file.push_back(BYTE(t.tag[i]));
        put4(file, sum); put4(file, at); put4(file, DWORD(t.data->size()));
        all.insert(all.end(), t.data->begin(), t.data->end());
        while (all.size() & 3) all.push_back(0);
        at = DWORD(12 + 13 * 16 + all.size());
    }
    file.insert(file.end(), all.begin(), all.end());
    return file;
}

static void show(HDC dc, const char* what, int glyph) {
    static BYTE data[8192];
    MAT2 m{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS gm;
    DWORD n = GetGlyphOutlineW(dc, glyph, GGO_NATIVE | GGO_GLYPH_INDEX, &gm, sizeof data, data, &m);
    printf("%-10s", what);
    if (n == GDI_ERROR) { puts(" none"); return; }
    auto one = [](POINTFX p) {
        auto v = [](FIXED f) { return (f.value * 65536 + f.fract) / 65536.0; };
        printf(" %g,%g", v(p.x), v(p.y));
    };
    for (DWORD o = 0; o < n;) {
        auto* h = reinterpret_cast<TTPOLYGONHEADER*>(data + o);
        printf(o ? " |" : "");
        one(h->pfxStart);
        // Back at the start a contour is closed, whether that is told or not.
        auto back = [&](const TTPOLYCURVE* c, int i, DWORD end) {
            return c->wType == TT_PRIM_LINE && i + 1 == c->cpfx && end == o + h->cb && !memcmp(&c->apfx[i], &h->pfxStart, sizeof(POINTFX));
        };
        for (DWORD p = o + sizeof *h; p < o + h->cb;) {
            auto* c = reinterpret_cast<TTPOLYCURVE*>(data + p);
            if (c->wType == TT_PRIM_QSPLINE) printf(" (");
            const DWORD end = p + 4 + DWORD(c->cpfx * sizeof(POINTFX));
            for (int i = 0; i < c->cpfx; i++)
                if (!back(c, i, end)) one(c->apfx[i]);
            if (c->wType == TT_PRIM_QSPLINE) printf(" )");
            p = end;
        }
        o += h->cb;
    }
    puts("");
}

int main() {
    struct Case { const char* name; Bytes glyph; };
    std::vector<Case> cases;
    auto add = [&](const char* name, Code c, int part = 1) { cases.push_back({name, two(part, c.b)}); };
    add("none", Code());
    add("moved", Code()({SVTCAx}).n({4, 5, 6, 7, 4})({SLOOP}).n({-50 * 64})({SHPIX}));
    add("relative", Code()({SVTCAx}).n({4, 150 * 64, 0})({MDAPr}).n({0})({SRP0, MSIRPr}).n({5, 6, 7, 3})({SLOOP, SHP2}));
    add("contour", Code()({SVTCAy}).n({4, 33 * 64})({SHPIX}).n({1, 4})({SRP2, SHC2}));
    add("zone", Code()({SVTCAy}).n({0, 20 * 64})({SHPIX}).n({1, 0})({SRP1, SHZ1}));
    add("function", Code()({SVTCAx}).n({4, 1, 0})({CALL}).n({5, 1, 0})({CALL}));
    add("repeated", Code()({SVTCAy}).n({7, 6, 5, 4, 4, 1})({LOOPCALL}));
    add("defined", Code()({SVTCAy}).n({6})({0xa2}));
    add("size", Code()({SVTCAx, MPPEM}).n({999})({GT, IF}).n({5, 10 * 64})({SHPIX, ELSE}).n({5, 20 * 64})({SHPIX, EIF, MPPEM}).n({1000})({GT, IF}).n({6, 10 * 64})({SHPIX, ELSE}).n({6, 20 * 64})({SHPIX, EIF}));
    add("jumps", Code()({SVTCAx}).n({5})({DUP}).n({-20 * 64})({SHPIX}).n({1})({SUB, DUP}).n({0, 2})({CINDEX}).n({3})({GT, SWAP, POP}).n({-31})({SWAP, JROT, POP}));
    add("sums", Code()({SVTCAy}).n({4, 7 * 64, 3 * 64})({MUL}).n({2 * 64})({DIV}).n({-5})({ABS, ADD, NEG, SHPIX}).n({5, 130})({FLOOR, SHPIX}).n({6, 130})({CEILING, SHPIX}).n({7, 9, 5})({MAX}).n({64})({MIN, SHPIX}));
    add("logic", Code()({SVTCAy}).n({4, 64, 1, 0})({AND, NOT, IF, SHPIX, ELSE, POP, POP, EIF}).n({5, 64, 1, 0})({OR, IF, SHPIX, EIF}).n({6, 64, 64, 128})({LT}).n({64, 64})({EQ, AND, IF, SHPIX, EIF}).n({7, 64, 64})({ODD, IF, SHPIX, EIF}));
    add("stack", Code()({SVTCAx}).n({64, 4, 128})({ROLL, SWAP, POP, DEPTH, ADD, SHPIX}).n({5, 100, 200, 3})({MINDEX}).n({64})({SHPIX, CLEAR}));
    add("between", Code()({SVTCAx}).n({6, 60 * 64})({SHPIX}).n({1, 4, 0, 6})({SRP2, SRP1, IP, IP}));
    add("rest", Code()({SVTCAx}).n({5, 40 * 64})({SHPIX, IUPx, SVTCAy}).n({6, 40 * 64})({SHPIX}).n({0})({MDAP, IUPy}));
    add("aligned", Code()({SVTCAx}).n({4, 1})({SRP0, ALIGNRP}).n({2, 6})({ALIGNPTS}));
    add("crossed", Code().n({6, 0, 2, 4, 7})({ISECT}).n({5, 0, 1, 3, 2})({ISECT}));
    add("slanted", Code().n({0, 6})({SPVTL, SFVTPV}).n({7, 30 * 64})({SHPIX}).n({0, 6})({SPVTLr, SFVTCAx}).n({5, 5})({GC}).n({64})({ADD, SCFS}));
    add("dual", Code()({SVTCAy}).n({6, 50 * 64})({SHPIX}).n({0, 6})({SDPVTLr, SFVTCAy}).n({0})({SRP0}).n({5})({MDRP}));
    add("distance", Code()({SVTCAx, RTHG}).n({0})({SRP0}).n({4, 2})({MIRPmr}).n({5, 3})({MIRP}).n({4, 7})({SWAP, SRP0, MDRPmr}));
    add("measured", Code()({SVTCAx}).n({4, 30 * 64})({SHPIX}).n({5, 0, 4})({MD}).n({10 * 64})({DIV, SHPIX}).n({6, 0, 4})({MDo}).n({10 * 64})({DIV, SHPIX}));
    add("values", Code()({SVTCAy}).n({1, 5 * 64})({WS}).n({4, 1})({RS, SHPIX}).n({1, 7})({WCVTF}).n({5, 1})({RCVT, SHPIX}).n({1, 96})({WCVTP}).n({6, 1})({RCVT, SHPIX}));
    add("twilight", Code()({SVTCAx}).n({0})({SZPS}).n({2, 1})({MIAP}).n({1})({SZP1, SZP2}).n({2})({SRP0}).n({4, 10 * 64})({MSIRP}));
    add("delta", Code()({SVTCAx}).n({996})({SDB}).n({0})({SDS}).n({0x4f, 4, 0x38, 5, 2})({DELTAP1}).n({980})({SDB}).n({0x40, 6, 1})({DELTAP2}));
    add("curves", Code().n({5, 2, 2})({SLOOP, FLIPPT}).n({6, 7})({FLIPRGOFF}).n({7, 7})({FLIPRGON}));
    add("parts too", Code()({SVTCAx}).n({4, 10 * 64})({SHPIX}), 2);
    add("start", Code()({SVTCAx}).n({8, 25 * 64})({SHPIX}));
    add("left round", Code()({SVTCAx}).n({4, 20})({SHPIX}).n({4})({MDAPr}));
    struct { const char* name; BYTE op; int n; } rounds[] = {{"to grid", RTG, 0}, {"to half", RTHG, 0}, {"to double", RTDG, 0}, {"down", RDTG, 0}, {"up", RUTG, 0}, {"off", ROFF, 0}, {"super 48", SROUND, 0x48}, {"super 9a", SROUND, 0x9a}, {"super 15", SROUND, 0x15}, {"super 60", SROUND, 0x60}};
    for (auto& r : rounds) {
        Code c;
        c({SVTCAx}).n({4, 20, 5, 45, 6, -45, 7, -20})({SHPIX, SHPIX, SHPIX, SHPIX});
        if (r.n) c.n({r.n});
        c({r.op}).n({4, 5, 6, 7})({MDAPr, MDAPr, MDAPr, MDAPr, SVTCAy}).n({4, -75})({ROUND, SHPIX}).n({5, 75})({ROUND, SHPIX});
        add(r.name, c);
    }
    add("odd, even", Code()({SVTCAx, RTHG}).n({4, 45})({ODD}).n({64 * 64})({MUL, SHPIX}).n({5, 110})({EVEN}).n({64 * 64})({MUL, SHPIX}));
    add("version", Code()({SVTCAx}).n({4, 1, 0x88})({POP, GETINFO}).n({64 * 64})({MUL, SHPIX}));
    add("points", Code()({SVTCAx}).n({4})({MPS, SHPIX}));
    add("no point", Code()({SVTCAx}).n({4, 64})({SHPIX}).n({100, 64})({SHPIX}));
    add("no value", Code()({SVTCAx}).n({4, 64})({SHPIX, POP}));
    add("no end", Code()({SVTCAx}).n({4, 64})({SHPIX}).n({-4})({JMPR}));
    cases.push_back({"points met", two(1, {}, 2, 0)});
    cases.push_back({"met, moved", two(1, Code()({SVTCAy}).n({4, 64})({SHPIX}).b, 1, 3)});

    Code fpgm, prep;
    fpgm.n({0})({FDEF, MIAP, ENDF}).n({1})({FDEF}).n({8 * 64})({SHPIX, ENDF}).n({0xa2})({IDEF}).n({12 * 64})({SHPIX, ENDF});
    prep({RTHG}).n({200 * 64})({SCVTCI});
    Bytes cvt;
    put(cvt, {50, 250, 280, -410});
    std::vector<Bytes> glyphs{square({}), square({}), square(Code()({SVTCAy}).n({2, 3, 15 * 64, 3, 5 * 64})({SHPIX, SHPIX}).b)};
    for (auto& c : cases) glyphs.push_back(c.glyph);
    Bytes file = font(glyphs, fpgm.b, prep.b, cvt);
    DWORD count = 0;
    HANDLE added = AddFontMemResourceEx(file.data(), DWORD(file.size()), nullptr, &count);
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT f = CreateFontW(-1000, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"PocketNT Code");
    SelectObject(dc, f);
    wchar_t face[32] = L"";
    GetTextFaceW(dc, 32, face);
    printf("%lu font: %ls\n", count, face);
    if (!lstrcmpW(face, L"PocketNT Code")) for (size_t i = 0; i < cases.size(); i++) show(dc, cases[i].name, int(i) + 3);
    DeleteDC(dc);
    DeleteObject(f);
    if (added) RemoveFontMemResourceEx(added);
}
