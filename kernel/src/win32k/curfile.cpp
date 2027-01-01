// Windows' own cursors: the files that Control Panel\Cursors names, or the cursors user32 has for those without one. Which cursor comes
// from where was measured on Windows 11; the formats of .cur and .ani files and of resources are documented.
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../fs.hpp"
#include "../registry.hpp"
#include "internal.hpp"
#include "window.hpp"

namespace pn::win32k {

namespace {

constexpr char16_t kUser[] = u"S-1-5-21-1385281523-3014575127-2380912836-1000";

struct Known {
    u32 id, group;         // the IDC_ number, and user32's cursor for when there is no setting
    const char16_t* name;  // of the setting
};
constexpr Known kKnown[] = {
    {32512, 100, u"Arrow"},    {32513, 101, u"IBeam"},    {32514, 102, u"Wait"},   {32515, 103, u"Crosshair"},   {32516, 104, u"UpArrow"}, {32631, 113, u"NWPen"},
    {32642, 105, u"SizeNWSE"}, {32643, 106, u"SizeNESW"}, {32644, 107, u"SizeWE"}, {32645, 108, u"SizeNS"},      {32646, 109, u"SizeAll"}, {32648, 110, u"No"},
    {32649, 114, u"Hand"},     {32650, 111, u"AppStarting"}, {32651, 112, u"Help"}, {32663, 116, nullptr},       {32671, 117, u"Pin"},     {32672, 118, u"Person"},
};

const Known* known(u32 id) {
    for (const Known& k : kKnown)
        if (k.id == id) return &k;
    return nullptr;
}

struct Bytes {
    const u8* p;
    size_t n;
    template <typename T>
    T rd(size_t at) const {
        T v{};
        if (at <= n && sizeof(T) <= n - at) std::memcpy(&v, p + at, sizeof(T));
        return v;
    }
    Bytes part(size_t at, size_t size) const { return at > n ? Bytes{p, 0} : Bytes{p + at, std::min(size, n - at)}; }
};

// A BITMAPINFOHEADER, its colours, the picture and the mask below it, both from the bottom up; the height is that of both.
bool read_bitmap(Bytes b, CursorPicture& out) {
    const u32 header = b.rd<u32>(0), bpp = b.rd<u16>(14);
    const i32 w = b.rd<i32>(4), h = b.rd<i32>(8) / 2;
    if (header < 40 || header > 124 || w <= 0 || h <= 0 || w > 256 || h > 256 || b.rd<u32>(16) != 0) return false;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return false;
    u32 used = b.rd<u32>(32);
    if (bpp <= 8 && (!used || used > 1u << bpp)) used = 1u << bpp;
    if (bpp > 8 && used > 256) return false;
    const size_t colors = header, rows = colors + 4 * size_t(used), line = (size_t(w) * bpp + 31) / 32 * 4, masks = rows + line * h, mask_line = (size_t(w) + 31) / 32 * 4;
    if (masks + mask_line * h > b.n) return false;
    out.w = w, out.h = h;
    out.bgra.assign(size_t(w) * h, 0);
    out.mask.assign(size_t(w) * h, 0);
    const u32 first = b.rd<u32>(colors) & 0xFFFFFF, second = b.rd<u32>(colors + 4) & 0xFFFFFF;
    out.color = bpp != 1 || first != 0 || second != 0xFFFFFF;  // black and white: the two halves say what is turned around, too
    out.alpha = false;
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            const size_t from = rows + line * (h - 1 - y), to = size_t(y) * w + x;
            u32 v;
            if (bpp == 32) v = b.rd<u32>(from + 4 * size_t(x));
            else if (bpp == 24) v = b.rd<u16>(from + 3 * size_t(x)) | u32(b.rd<u8>(from + 3 * size_t(x) + 2)) << 16;
            else {
                const u32 at = x * bpp, index = b.rd<u8>(from + at / 8) >> (8 - bpp - at % 8) & ((1u << bpp) - 1);
                v = index < used ? b.rd<u32>(colors + 4 * size_t(index)) & 0xFFFFFF : 0;
            }
            if (bpp == 32 && v >> 24) out.alpha = true;
            const bool clear = b.rd<u8>(masks + mask_line * (h - 1 - y) + x / 8) >> (7 - x % 8) & 1;
            out.mask[to] = clear ? 1 : 0;
            if (out.color) out.bgra[to] = v;
            else if (v) out.mask[to] |= 2;
        }
    return true;
}

// As wide and high as Windows' cursors are: the nearest pixel each, and with transparency in parts a mixture of the four around the place,
// where the outermost pixels stay the outermost. That is what user32 was seen to do as it loads a cursor in another size.
void scale(CursorPicture& c, i32 size) {
    if (c.w == size && c.h == size) return;
    CursorPicture to = c;
    to.w = to.h = size;
    to.bgra.assign(size_t(size) * size, 0);
    to.mask.assign(size_t(size) * size, 0);
    for (i32 y = 0; y < size; ++y)
        for (i32 x = 0; x < size; ++x) {
            const size_t from = size_t(y * c.h / size) * c.w + x * c.w / size, at = size_t(y) * size + x;
            to.bgra[at] = c.bgra[from];
            to.mask[at] = c.mask[from];
            if (!c.alpha || size < 2) continue;
            const i32 m = size - 1, sx = x * (c.w - 1), sy = y * (c.h - 1), left = sx / m, top = sy / m, fx = sx % m, fy = sy % m;
            const i32 right = std::min(left + 1, c.w - 1), below = std::min(top + 1, c.h - 1);
            const auto pixel = [&](i32 px, i32 py) { return c.bgra[size_t(py) * c.w + px]; };
            const u32 a = pixel(left, top), b = pixel(right, top), d = pixel(left, below), e = pixel(right, below);
            u32 v = 0;
            for (u32 bit = 0; bit < 32; bit += 8) {
                const auto part = [&](u32 p) { return static_cast<i32>(p >> bit & 0xFF); };
                const i32 up = (part(a) * (m - fx) + part(b) * fx) / m, down = (part(d) * (m - fx) + part(e) * fx) / m;
                v |= static_cast<u32>((up * (m - fy) + down * fy) / m) << bit;
            }
            to.bgra[at] = v;
        }
    to.x = (c.x * size + c.w / 2) / c.w;
    to.y = (c.y * size + c.h / 2) / c.h;
    c = std::move(to);
}

// Of several pictures the one that is nearest in size, and of those the one with the most colours.
struct Best {
    i32 size, off = 0x7fffffff;
    u32 bits = 0;
    bool better(i32 w, u32 of) {
        const i32 d = std::abs(w - size);
        if (d > off || (d == off && of <= bits)) return false;
        off = d, bits = of;
        return true;
    }
};

bool read_cur(Bytes b, i32 size, CursorPicture& out) {
    if (b.rd<u16>(0) != 0 || (b.rd<u16>(2) != 2 && b.rd<u16>(2) != 1)) return false;
    Best best{size};
    bool found = false;
    for (u32 i = 0; i < b.rd<u16>(4); ++i) {
        const size_t e = 6 + 16 * size_t(i);
        const Bytes picture = b.part(b.rd<u32>(e + 12), b.rd<u32>(e + 8));
        const i32 w = picture.rd<i32>(4);
        CursorPicture one;  // one that is compressed (PNG) has no such header, and is passed over
        if (picture.rd<u32>(0) < 40 || picture.rd<u32>(0) > 124 || !best.better(w, picture.rd<u16>(14)) || !read_bitmap(picture, one)) continue;
        if (b.rd<u16>(2) == 2) one.x = b.rd<u16>(e + 4), one.y = b.rd<u16>(e + 6);
        else one.x = one.w / 2, one.y = one.h / 2;  // an icon as a cursor
        out = std::move(one);
        found = true;
    }
    return found;
}

// RIFF of the form ACON: `seq ` says which picture comes when, and the list `fram` has them, each a .cur file. The first one is taken.
bool read_ani(Bytes b, i32 size, CursorPicture& out) {
    u32 first = 0;
    std::vector<Bytes> pictures;
    for (size_t at = 12; at + 8 <= b.n;) {
        const u32 tag = b.rd<u32>(at), n = b.rd<u32>(at + 4);
        const Bytes chunk = b.part(at + 8, n);
        if (tag == 0x20716573 /*seq */) first = chunk.rd<u32>(0);
        if (tag == 0x5453494C /*LIST*/ && chunk.rd<u32>(0) == 0x6D617266 /*fram*/)
            for (size_t in = 4; in + 8 <= chunk.n; in += 8 + (size_t(chunk.rd<u32>(in + 4)) + 1) / 2 * 2)
                if (chunk.rd<u32>(in) == 0x6E6F6369 /*icon*/) pictures.push_back(chunk.part(in + 8, chunk.rd<u32>(in + 4)));
        at += 8 + (size_t(n) + 1) / 2 * 2;
    }
    return first < pictures.size() && read_cur(pictures[first], size, out);
}

bool read_file(const std::u16string& path, i32 size, CursorPicture& out) {
    ResolvedPath rp;
    if (!nt_success(resolve_nt_path(dos_to_nt(path), rp)) || !rp.exists) return false;
    FILE* f = std::fopen(rp.host.c_str(), "rb");
    if (!f) return false;
    std::vector<u8> bytes;
    std::fseek(f, 0, SEEK_END);
    if (const long n = std::ftell(f); n > 0 && n <= 32 << 20) bytes.resize(static_cast<size_t>(n));
    std::rewind(f);
    const bool all = !bytes.empty() && std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    std::fclose(f);
    if (!all) return false;
    const Bytes b{bytes.data(), bytes.size()};
    return b.rd<u32>(0) == 0x46464952 /*RIFF*/ && b.rd<u32>(8) == 0x4E4F4341 /*ACON*/ ? read_ani(b, size, out) : read_cur(b, size, out);
}

bool read_user32(u32 group, i32 size, CursorPicture& out) {
    Best best{size};
    u32 id = 0;
    const std::vector<u8> all = user32_data(12 /*RT_GROUP_CURSOR*/, group);
    const Bytes b{all.data(), all.size()};
    for (u32 i = 0; i < b.rd<u16>(4); ++i)
        if (const size_t e = 6 + 14 * size_t(i); best.better(b.rd<u16>(e), b.rd<u16>(e + 6))) id = b.rd<u16>(e + 12);
    const std::vector<u8> one = id ? user32_data(1 /*RT_CURSOR*/, id) : std::vector<u8>{};
    const Bytes c{one.data(), one.size()};
    if (!read_bitmap(c.part(4, c.n), out)) return false;
    out.x = c.rd<u16>(0), out.y = c.rd<u16>(2);
    return true;
}

// What is set for a cursor, as the path of a file; false if nothing is.
bool setting(const char16_t* whose, const char16_t* name, std::u16string& path) {
    std::shared_ptr<RegNode> key;
    const RegValue* v = nt_success(reg_open(std::u16string(u"\\REGISTRY\\USER\\") + whose + u"\\Control Panel\\Cursors", false, key)) && key ? reg_value(*key, name) : nullptr;
    path.clear();
    if (!v) return false;
    for (size_t i = 0; i + 1 < v->data.size() && (v->data[i] || v->data[i + 1]); i += 2) path += static_cast<char16_t>(v->data[i] | v->data[i + 1] << 8);
    for (const auto& [variable, is] : {std::pair{u"%SYSTEMROOT%", u"C:\\Windows"}, {u"%WINDIR%", u"C:\\Windows"}, {u"%SYSTEMDRIVE%", u"C:"}}) {
        const std::u16string from = variable;
        if (upcase(path.substr(0, from.size())) == from) path = is + path.substr(from.size());
    }
    return true;
}

}  // namespace

bool is_system_cursor(u32 id) { return known(id) != nullptr; }

bool load_system_cursor(u32 id, CursorPicture& out) {
    const Known* k = known(id);
    if (!k) return false;
    const i32 size = dp(32);  // SM_CXCURSOR
    std::u16string set, usual;
    RegistryLock lock;
    const bool has = k->name && setting(kUser, k->name, set);
    const bool read = !set.empty() && read_file(set, size, out);
    if (!read && !read_user32(k->group, size, out)) return false;
    // Somebody has chosen another one than a new user has, and it could be read.
    if (k->name) setting(u".DEFAULT", k->name, usual);
    out.chosen = has && (read || set.empty()) && upcase(set) != upcase(usual);
    scale(out, size);
    return true;
}

}  // namespace pn::win32k
