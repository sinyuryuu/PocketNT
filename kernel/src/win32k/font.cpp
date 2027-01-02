// TrueType: tables, character maps, glyph outlines, and a scanline rasterizer.
#include "font.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>

#include "../fs.hpp"
#include "../boot.hpp"
#include "../log.hpp"
#include "../nls.hpp"
#include "fontcode.hpp"

namespace pn::win32k {

FontFile::~FontFile() {
    if (base_) munmap(const_cast<u8*>(base_), size_);
}

std::shared_ptr<FontFile> FontFile::open(const std::string& host_path, u32 face_index) {
    // One in memory by its descriptor: Android lets no app open such a file once more.
    int fd = host_path.starts_with(kFontInMemory) ? fcntl(std::atoi(host_path.c_str() + kFontInMemory.size()), F_DUPFD_CLOEXEC, 0)
                                                  : ::open(host_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    struct stat stt{};
    fstat(fd, &stt);
    void* p = mmap(nullptr, stt.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) return nullptr;
    auto f = std::make_shared<FontFile>();
    f->base_ = static_cast<const u8*>(p);
    f->size_ = stt.st_size;
    f->path = host_path;
    f->written = nt_time(stt.st_mtim);
    f->index = face_index;
    u32 dir = 0;
    if (f->u32_(0) == 0x74746366) {  // 'ttcf'
        u32 n = f->u32_(8);
        if (face_index >= n) face_index = 0;
        dir = f->u32_(12 + 4 * face_index);
    }
    f->directory = dir;
    u16 ntables = f->u16_(dir + 4);
    u32 head = 0, maxp = 0, hhea = 0, os2 = 0, post = 0, name = 0;
    for (u16 i = 0; i < ntables; ++i) {
        u32 r = dir + 12 + 16 * i;
        u32 tag = f->u32_(r), off = f->u32_(r + 8);
        switch (tag) {
        case 0x636d6170: f->cmap_ = off; break;  // cmap
        case 0x676c7966: f->glyf_ = off; break;  // glyf
        case 0x6c6f6361: f->loca_ = off; break;  // loca
        case 0x686d7478: f->hmtx_ = off, f->hmtx_end_ = off + f->u32_(r + 12); break;  // hmtx
        case 0x68656164: head = off; break;      // head
        case 0x6d617870: maxp = off; break;      // maxp
        case 0x68686561: hhea = off; break;      // hhea
        case 0x4f532f32: os2 = off; break;       // OS/2
        case 0x706f7374: post = off; break;      // post
        case 0x6e616d65: name = off; break;      // name
        }
    }
    if (!f->cmap_ || !f->glyf_ || !f->loca_ || !head || !hhea) return nullptr;
    f->head = head;
    f->hhea = hhea;
    f->os2 = os2;
    f->post = post;
    f->italic = (f->u16_(head + 44) & 2) != 0;
    if (name) f->read_names(name);
    f->units_per_em = std::max<u16>(1, f->u16_(head + 18));
    f->max_advance = f->i16_(head + 40) - f->i16_(head + 36);  // Windows says the width of the box around all glyphs
    f->long_loca_ = f->i16_(head + 50) != 0;
    f->num_glyphs = maxp ? f->u16_(maxp + 4) : 0;
    f->win_ascent = f->i16_(hhea + 4);
    f->win_descent = -f->i16_(hhea + 6);
    f->line_gap = f->i16_(hhea + 8);
    f->num_hmetrics_ = f->u16_(hhea + 34);
    if (os2) {
        f->avg_width = f->i16_(os2 + 2);
        f->weight_class = f->u16_(os2 + 4);
        for (u32 i = 0; i < 10; ++i) f->panose[i] = f->b(os2 + 32 + i);
        for (u32 i = 0; i < 4; ++i) f->sig.usb[i] = f->u32_(os2 + 42 + 4 * i);
        if (f->u16_(os2) >= 1) for (u32 i = 0; i < 2; ++i) f->sig.csb[i] = f->u32_(os2 + 78 + 4 * i);
        u16 wa = f->u16_(os2 + 74), wd = f->u16_(os2 + 76);
        if (wa || wd) {
            f->win_ascent = wa;
            f->win_descent = wd;
        }
    }
    if (post) f->fixed = f->u32_(post + 12) != 0;
    // The best character map: Windows full repertoire (3,10), else Windows BMP (3,1).
    u16 n = f->u16_(f->cmap_ + 2);
    u32 best = 0, best_rank = 0;
    for (u16 i = 0; i < n; ++i) {
        u32 r = f->cmap_ + 4 + 8 * i;
        u16 plat = f->u16_(r), enc = f->u16_(r + 2);
        u32 sub = f->cmap_ + f->u32_(r + 4);
        u16 fmt = f->u16_(sub);
        u32 rank = 0;
        if (plat == 3 && enc == 10 && fmt == 12) rank = 4;
        else if (plat == 3 && enc == 1 && fmt == 4) rank = 3;
        else if (plat == 0 && fmt == 12) rank = 2;
        else if (plat == 0 && fmt == 4) rank = 1;
        else if (plat == 3 && enc == 0 && fmt == 4) rank = 1;  // symbol fonts
        if (rank > best_rank) {
            best_rank = rank;
            best = sub;
            f->symbol = plat == 3 && enc == 0;
        }
    }
    if (!best) return nullptr;
    f->cmap_ = best;
    f->cmap_format_ = f->u16_(best);
    if (!f->avg_width) f->avg_width = f->units_per_em / 2;
    return f;
}

void FontFile::read_names(u32 name) {
    u16 count = u16_(name + 2);
    u32 strings = name + u16_(name + 4);
    int best[5] = {};
    for (u16 i = 0; i < count; ++i) {
        u32 r = name + 6 + 12 * i;
        u16 plat = u16_(r), lang = u16_(r + 4), id = u16_(r + 6), len = u16_(r + 8);
        if (plat != 3 || (id != 1 && id != 2 && id != 4)) continue;
        std::u16string s;
        for (u16 k = 0; k + 1 < len; k += 2) s.push_back(u16_(strings + u16_(r + 10) + k));
        if (id == 1 && std::find(families.begin(), families.end(), s) == families.end()) families.push_back(s);
        int rank = lang == g_config.lcid ? 3 : lang == 0x409 ? 2 : 1;
        if (rank <= best[id]) continue;
        best[id] = rank;
        (id == 1 ? family : id == 2 ? style : full) = s;
    }
}

bool FontFile::table(u32 tag, u32& offset, u32& length) const {
    // The whole file: with 0, or with 'ttcf' if it is a collection (GetFontData's documentation), which DirectWrite asks for first.
    if (!tag || (tag == 0x74746366 && u32_(0) == tag)) {
        offset = 0;
        length = static_cast<u32>(size_);
        return true;
    }
    for (u16 i = 0, n = u16_(directory + 4); i < n; ++i) {
        u32 r = directory + 12 + 16 * i;
        if (u32_(r) != tag) continue;
        offset = u32_(r + 8);
        length = u32_(r + 12);
        return offset <= size_ && length <= size_ - offset;
    }
    return false;
}

std::vector<std::pair<u32, u32>> FontFile::coverage() const {
    std::vector<std::pair<u32, u32>> out;
    auto add = [&](u32 cp) {
        if (!out.empty() && out.back().first + out.back().second == cp) ++out.back().second;
        else out.emplace_back(cp, 1);
    };
    if (cmap_format_ == 4) {
        u16 segs = u16_(cmap_ + 6) / 2;
        for (u16 i = 0; i < segs; ++i) {
            u32 end = u16_(cmap_ + 14 + 2 * i), start = u16_(cmap_ + 16 + 2 * segs + 2 * i);
            for (u32 cp = start; cp <= end && cp < 0xFFFF; ++cp)
                if (glyph_index(cp)) add(cp);
        }
    } else if (cmap_format_ == 12) {
        u32 n = u32_(cmap_ + 12);
        for (u32 i = 0; i < n && i < 100000; ++i) {
            u32 g = cmap_ + 16 + i * 12, start = u32_(g), end = u32_(g + 4);
            if (end < start || end - start > 0x20000) break;
            for (u32 cp = start; cp <= end; ++cp) add(cp);
        }
    }
    return out;
}

u16 FontFile::glyph_index(u32 cp) const {
    if (symbol && cp < 0x100) cp += 0xF000;
    if (cmap_format_ == 4) {
        if (cp > 0xFFFF) return 0;
        u16 segx2 = u16_(cmap_ + 6);
        u32 ends = cmap_ + 14, starts = ends + segx2 + 2, deltas = starts + segx2, ranges = deltas + segx2;
        u32 lo = 0, hi = segx2 / 2;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2;
            if (u16_(ends + mid * 2) < cp) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= segx2 / 2u) return 0;
        u16 start = u16_(starts + lo * 2);
        if (cp < start) return 0;
        u16 delta = u16_(deltas + lo * 2);
        u16 ro = u16_(ranges + lo * 2);
        if (!ro) return static_cast<u16>(cp + delta);
        u32 gp_ = ranges + lo * 2 + ro + (cp - start) * 2;
        u16 g = u16_(gp_);
        return g ? static_cast<u16>(g + delta) : 0;
    }
    if (cmap_format_ == 12) {
        u32 n = u32_(cmap_ + 12);
        u32 lo = 0, hi = n;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2;
            u32 g = cmap_ + 16 + mid * 12;
            if (u32_(g + 4) < cp) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= n) return 0;
        u32 g = cmap_ + 16 + lo * 12;
        u32 start = u32_(g);
        if (cp < start) return 0;
        return static_cast<u16>(u32_(g + 8) + (cp - start));
    }
    return 0;
}

u32 FontFile::glyph_offset(u16 g, u32& len) const {
    if (g >= num_glyphs && num_glyphs) {
        len = 0;
        return 0;
    }
    u32 a, z;
    if (long_loca_) {
        a = u32_(loca_ + 4 * g);
        z = u32_(loca_ + 4 * g + 4);
    } else {
        a = u32(u16_(loca_ + 2 * g)) * 2;
        z = u32(u16_(loca_ + 2 * g + 2)) * 2;
    }
    len = z > a ? z - a : 0;
    return glyf_ + a;
}

i32 FontFile::advance_at(u16 g, i32 em) const {
    u32 at, len;
    if (em > 255 || g >= num_glyphs || !table(0x68646d78, at, len)) return -1;  // hdmx
    const u32 n = u16_(at + 2), size = u32_(at + 4);
    if (size < 2u + num_glyphs || u64(n) * size + 8 > len) return -1;
    for (u32 i = 0, r = at + 8; i < n; ++i, r += size)
        if (b(r) == em) return b(r + 2 + g);
    return -1;
}

// Pixels per font unit as Windows counts them, in 65536ths: where a half falls shows that it rounds here and then again.
static i64 scale_of(i64 pixels, i64 units) { return (pixels * 0x10000 + units / 2) / units; }
static i32 scaled(i32 units, i64 scale) { return static_cast<i32>((units * scale + 0x8000) >> 16); }

FontFile::Size FontFile::size_for(i32 height) const {
    const i64 of = height < 0 ? units_per_em : std::max(1, win_ascent + win_descent), h = height < 0 ? -i64(height) : height;
    Size s;
    s.scale = scale_of(h, of);
    s.em = height < 0 ? -height : std::max(2, scaled(units_per_em, s.scale));
    s.ascent = scaled(win_ascent, s.scale);
    s.descent = scaled(win_descent, s.scale);
    u32 v, len;
    if (!table(0x56444d58, v, len)) return s;  // VDMX: how far up and down glyphs go at each size
    // With such a table the size in proportion is the largest whose line, rounded, is not higher.
    if (height > 0) s.em = static_cast<i32>((h * units_per_em + (units_per_em + 1) / 2 - 1) / of);
    const u32 ratios = u16_(v + 4);
    for (u32 i = 0; i < ratios; ++i) {
        // For the characters of Windows, and for pixels as wide as they are high: 0, 0, 0 is for all.
        const u32 r = v + 6 + 4 * i;
        const u8 x = b(r + 1), from = b(r + 2), to = b(r + 3);
        if (b(r) != 1 || !((!x && !from && !to) || (x && from <= x && x <= to))) continue;
        const u32 group = v + u16_(v + 6 + 4 * ratios + 2 * i), n = u16_(group);
        // The size that is as high as asked for. Else the last one that is lower, unless the table leaves out the next: between the
        // two it is the one in proportion.
        i32 low = 0, high = 0x10000;
        u32 found = 0, lower = 0;
        for (u32 e = group + 4; e < group + 4 + 6 * n && e + 6 <= v + len && !found; e += 6) {
            const i32 em = u16_(e), h = i16_(e + 2) - i16_(e + 4);
            if (height < 0 ? em == -height : h == height) found = e;
            else if (height > 0 && h < height && high == 0x10000) low = em, lower = e;
            else if (height > 0) high = std::min(high, em);
        }
        if (height > 0 && !found) {
            if (lower && (high == low + 1 || (high == 0x10000 && s.em <= low))) found = lower;
            else s.em = std::max(low + 1, std::min(s.em, high - 1));
        }
        if (found) s = {u16_(found), i16_(found + 2), -i16_(found + 4), 0};
        break;
    }
    s.em = std::max(1, s.em);
    s.scale = scale_of(s.em, units_per_em);
    return s;
}

i32 FontFile::advance_units(u16 g) const {
    if (!num_hmetrics_) return units_per_em / 2;
    u16 i = g < num_hmetrics_ ? g : num_hmetrics_ - 1;
    return u16_(hmtx_ + 4 * i);
}

i32 FontFile::pen_units(u16 g, int depth) const {
    u32 len = 0, o = glyph_offset(g, len);
    if (!len) return 0;
    if (i16_(o) < 0 && depth < 8) {  // one made of others may have the metrics of one of them
        u32 p = o + 10, from = 0x10000;
        for (int i = 0; i < 256; ++i) {
            Part k = part(p);
            if (k.flags & 0x200) from = k.glyph;
            if (!(k.flags & 0x20)) break;
        }
        if (from < 0x10000) return pen_units(static_cast<u16>(from), depth + 1);
    }
    u32 at = g < num_hmetrics_ ? hmtx_ + 4 * g + 2 : hmtx_ + 4 * num_hmetrics_ + 2 * (g - num_hmetrics_);
    return at + 2 <= hmtx_end_ ? i16_(o + 2) - i16_(at) : 0;
}

u32 FontFile::points(u32 o, std::vector<Point>& pts, std::vector<u16>& last) const {
    i16 ncont = i16_(o);
    u32 ends = o + 10;
    u16 npts = ncont ? u16_(ends + 2 * (ncont - 1)) + 1 : 0;
    u32 code = ends + 2 * ncont + 2;
    u32 p = code + u16_(code - 2);
    std::vector<u8> flags(npts);
    for (u16 i = 0; i < npts;) {
        u8 fl = b(p++);
        flags[i++] = fl;
        if (fl & 8) {
            u8 rep = b(p++);
            while (rep-- && i < npts) flags[i++] = fl;
        }
    }
    pts.resize(npts);
    i32 v = 0;
    for (u16 i = 0; i < npts; ++i) {
        u8 fl = flags[i];
        if (fl & 2) { u8 d = b(p++); v += (fl & 0x10) ? d : -i32(d); }
        else if (!(fl & 0x10)) { v += i16_(p); p += 2; }
        pts[i].x = static_cast<float>(v);
        pts[i].on = fl & 1;
    }
    v = 0;
    for (u16 i = 0; i < npts; ++i) {
        u8 fl = flags[i];
        if (fl & 4) { u8 d = b(p++); v += (fl & 0x20) ? d : -i32(d); }
        else if (!(fl & 0x20)) { v += i16_(p); p += 2; }
        pts[i].y = static_cast<float>(v);
    }
    u16 first = 0;
    for (i16 k = 0; k < ncont; ++k) {
        u16 end = u16_(ends + 2 * k);
        if (end < first || end >= npts) break;
        last.push_back(end);
        first = end + 1;
    }
    return code;
}

FontFile::Part FontFile::part(u32& p) const {
    Part r{.flags = u16_(p), .glyph = u16_(p + 2), .dx = 0, .dy = 0};
    p += 4;
    if (r.flags & 1) { r.dx = i16_(p); r.dy = i16_(p + 2); p += 4; }
    else { r.dx = static_cast<int8_t>(b(p)); r.dy = static_cast<int8_t>(b(p + 1)); p += 2; }
    auto f2dot14 = [&](u32 q) { return i16_(q) / 16384.0f; };
    if (r.flags & 8) { r.xx = r.yy = f2dot14(p); p += 2; }
    else if (r.flags & 0x40) { r.xx = f2dot14(p); r.yy = f2dot14(p + 2); p += 4; }
    else if (r.flags & 0x80) { r.xx = f2dot14(p); r.xy = f2dot14(p + 2); r.yx = f2dot14(p + 4); r.yy = f2dot14(p + 6); p += 8; }
    return r;
}

void FontFile::outline(u16 g, std::vector<std::vector<Point>>& out) const {
    u32 len = 0, o = glyph_offset(g, len);
    if (!len) return;  // an empty glyph (space)
    if (i16_(o) < 0) {
        u32 p = o + 10;
        Part k = part(p);
        for (int i = 1; (k.flags & 0x20) && i < 256; ++i) k = part(p);
        // Where its parts really go is for its instructions to say, if it has some.
        if (k.flags & 0x100) {
            std::call_once(code_read_, [&] { code_ = std::make_unique<FontCode>(*this); });
            if (code_->outline(g, out)) return;
        }
    }
    raw_outline(g, out, 0);
    if (const i32 pen = pen_units(g))
        for (auto& ct : out)
            for (Point& p : ct) p.x -= pen;
}

void FontFile::raw_outline(u16 g, std::vector<std::vector<Point>>& out, int depth) const {
    u32 len = 0;
    u32 o = glyph_offset(g, len);
    if (!len) return;
    if (i16_(o) >= 0) {
        std::vector<Point> pts;
        std::vector<u16> ends;
        points(o, pts, ends);
        u16 first = 0;
        for (u16 last : ends) {
            out.emplace_back(pts.begin() + first, pts.begin() + last + 1);
            first = last + 1;
        }
        return;
    }
    if (depth > 8) return;
    // A composite: other glyphs, each placed by an offset and an optional 2x2 transform.
    u32 p = o + 10;
    std::vector<Part> parts;
    do parts.push_back(part(p)); while ((parts.back().flags & 0x20) && parts.size() < 256);
    for (const Part& k : parts) {
        std::vector<std::vector<Point>> part;
        raw_outline(k.glyph, part, depth + 1);
        bool offset = k.flags & 2;  // otherwise point matching: not supported, placed at the origin
        for (auto& ct : part) {
            for (auto& pt : ct) {
                float x = pt.x, y = pt.y;
                pt.x = k.xx * x + k.yx * y + (offset ? k.dx : 0);
                pt.y = k.xy * x + k.yy * y + (offset ? k.dy : 0);
            }
            out.push_back(std::move(ct));
        }
    }
}

namespace {

struct Edge {
    float x0, y0, x1, y1;  // y0 < y1
    int dir;
};

void add_line(std::vector<Edge>& e, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    if (y0 < y1) e.push_back(Edge{x0, y0, x1, y1, 1});
    else e.push_back(Edge{x1, y1, x0, y0, -1});
}

void add_quad(std::vector<Edge>& e, float x0, float y0, float cx, float cy, float x1, float y1, float detail) {
    float dd = std::fabs(x0 - 2 * cx + x1) + std::fabs(y0 - 2 * cy + y1);
    int n = std::clamp(static_cast<int>(std::sqrt(dd) * detail), 1, static_cast<int>(16 * detail));
    float px = x0, py = y0;
    for (int i = 1; i <= n; ++i) {
        float t = static_cast<float>(i) / n, u = 1 - t;
        float x = u * u * x0 + 2 * u * t * cx + t * t * x1;
        float y = u * u * y0 + 2 * u * t * cy + t * t * y1;
        add_line(e, px, py, x, y);
        px = x;
        py = y;
    }
}

// Coverage of the polygon (non-zero winding) over a w x h grid; 4 samples down each pixel,
// exact coverage across.
void rasterize(const std::vector<Edge>& edges, i32 w, i32 h, std::vector<u8>& out) {
    constexpr int kSub = 4;
    std::vector<float> acc(size_t(w) * h + 2, 0.0f);
    std::vector<std::pair<float, int>> xs;
    for (i32 y = 0; y < h; ++y) {
        float* row = acc.data() + size_t(y) * w;
        for (int s = 0; s < kSub; ++s) {
            float sy = y + (s + 0.5f) / kSub;
            xs.clear();
            for (const Edge& e : edges) {
                if (sy < e.y0 || sy >= e.y1) continue;
                float x = e.x0 + (sy - e.y0) * (e.x1 - e.x0) / (e.y1 - e.y0);
                xs.emplace_back(x, e.dir);
            }
            if (xs.size() < 2) continue;
            std::sort(xs.begin(), xs.end());
            int wind = 0;
            for (size_t i = 0; i + 1 < xs.size(); ++i) {
                wind += xs[i].second;
                if (!wind) continue;
                float a = std::clamp(xs[i].first, 0.0f, static_cast<float>(w));
                float z = std::clamp(xs[i + 1].first, 0.0f, static_cast<float>(w));
                if (z <= a) continue;
                i32 ia = static_cast<i32>(a), iz = static_cast<i32>(z);
                constexpr float k = 1.0f / kSub;
                if (ia == iz) {
                    row[ia] += (z - a) * k;
                    continue;
                }
                row[ia] += (ia + 1 - a) * k;
                for (i32 xx = ia + 1; xx < iz; ++xx) row[xx] += k;
                if (iz < w) row[iz] += (z - iz) * k;
            }
        }
    }
    out.resize(size_t(w) * h);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<u8>(std::min(1.0f, acc[i]) * 255.0f + 0.5f);
}

// Calls `is_in` for each sample of w x h that has its middle in the polygon or on its side edges, and for the nearest where it is too thin to have any.
template <class F>
void sample(const std::vector<Edge>& edges, i32 w, i32 h, F&& is_in) {
    std::vector<std::pair<float, int>> xs;
    for (i32 y = 0; y < h; ++y) {
        const float sy = static_cast<float>(y) + 0.5f;
        xs.clear();
        for (const Edge& e : edges)
            if (sy >= e.y0 && sy < e.y1) xs.emplace_back(e.x0 + (sy - e.y0) * (e.x1 - e.x0) / (e.y1 - e.y0), e.dir);
        std::sort(xs.begin(), xs.end());
        int wind = 0;
        float from = 0;
        for (const auto& [x, dir] : xs) {
            if (!wind) from = x;
            if (wind += dir) continue;
            i32 a = static_cast<i32>(std::ceil(from - 0.5f)), z = static_cast<i32>(std::floor(x - 0.5f));
            if (z < a) a = z = static_cast<i32>(std::floor((from + x) / 2));
            for (a = std::max(a, 0); a <= z && a < w; ++a) is_in(a, y);
        }
    }
}

// The contours in bitmap space: x right from `left`, y down from `top`.
std::vector<Edge> edges_of(const Contours& contours, float scale, i32 left, i32 top, float detail = 1.5f) {
    auto tx = [&](float x) { return x * scale - left; };
    auto ty = [&](float y) { return top - y * scale; };
    std::vector<Edge> edges;
    for (auto& ct : contours) {
        size_t n = ct.size();
        if (n < 2) continue;
        // Start at an on-curve point, or between the last and the first of those that are all off it.
        size_t s = 0;
        while (s < n && !ct[s].on) ++s;
        const bool none = s == n;
        const FontFile::Point start = none ? FontFile::Point{(ct[n - 1].x + ct[0].x) / 2, (ct[n - 1].y + ct[0].y) / 2, true} : ct[s];
        float px = start.x, py = start.y;
        bool have_ctrl = false;
        float cx = 0, cy = 0;
        auto next = [&](const FontFile::Point& p) {
            if (p.on) {
                if (have_ctrl) add_quad(edges, tx(px), ty(py), tx(cx), ty(cy), tx(p.x), ty(p.y), detail);
                else add_line(edges, tx(px), ty(py), tx(p.x), ty(p.y));
                px = p.x; py = p.y;
                have_ctrl = false;
            } else {
                if (have_ctrl) {
                    float mx = (cx + p.x) / 2, my = (cy + p.y) / 2;
                    add_quad(edges, tx(px), ty(py), tx(cx), ty(cy), tx(mx), ty(my), detail);
                    px = mx; py = my;
                }
                cx = p.x; cy = p.y;
                have_ctrl = true;
            }
        };
        for (size_t k = none ? 0 : 1; k < n; ++k) next(ct[none ? k : (s + k) % n]);
        next(start);
    }
    return edges;
}

Glyph render(const FontFile& f, u16 g, float scale, i32 advance, bool bold, bool italic, const float* turn) {
    Glyph gl;
    gl.advance = advance + (bold ? 1 : 0);
    Contours contours;
    f.outline(g, contours);
    if (contours.empty()) return gl;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (auto& ct : contours)
        for (auto& p : ct) {
            if (italic) p.x += p.y * kFontSlant;
            p = {p.x * turn[0] - p.y * turn[2], p.y * turn[3] - p.x * turn[1], p.on};
            minx = std::min(minx, p.x); maxx = std::max(maxx, p.x);
            miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
        }
    i32 left = static_cast<i32>(std::floor(minx * scale)) - 1;
    i32 right = static_cast<i32>(std::ceil(maxx * scale)) + 1 + (bold ? 1 : 0);
    i32 top = static_cast<i32>(std::ceil(maxy * scale)) + 1;
    i32 bottom = static_cast<i32>(std::floor(miny * scale)) - 1;
    gl.left = left;
    gl.top = top;
    gl.width = right - left;
    gl.height = top - bottom;
    if (gl.width <= 0 || gl.height <= 0 || gl.width > 1024 || gl.height > 1024) return Glyph{0, 0, 0, 0, gl.advance, {}};
    rasterize(edges_of(contours, scale, left, top), gl.width, gl.height, gl.alpha);
    if (bold) {  // smear one pixel right
        for (i32 y = 0; y < gl.height; ++y)
            for (i32 x = gl.width - 1; x > 0; --x) {
                u8& d = gl.alpha[size_t(y) * gl.width + x];
                d = std::max(d, gl.alpha[size_t(y) * gl.width + x - 1]);
            }
    }
    return gl;
}

struct FaceFile {
    const char* file;
    u32 index;
};

// Face names to the files the image has.
FaceFile face_file(const std::u16string& name_in, i32 weight) {
    std::string n = narrow(name_in);
    for (auto& ch : n) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    bool bold = weight >= 600;
    if (n.find("consolas") != std::string::npos || n.find("courier") != std::string::npos ||
        n.find("fixedsys") != std::string::npos || n.find("terminal") != std::string::npos ||
        n.find("lucida console") != std::string::npos || n == "system fixed")
        return {"consola.ttf", 0};
    if (n.find("simsun") != std::string::npos || n == "\xe5\xae\x8b\xe4\xbd\x93" || n.find("nsimsun") != std::string::npos)
        return {"simsun.ttc", 0};
    if (n.find("yahei") != std::string::npos || n == "\xe5\xbe\xae\xe8\xbd\xaf\xe9\x9b\x85\xe9\xbb\x91")
        return {bold ? "msyhbd.ttc" : "msyh.ttc", n.find("ui") != std::string::npos ? 1u : 0u};
    if (n.find("tahoma") != std::string::npos || n.find("ms shell dlg") != std::string::npos ||
        n.find("ms sans serif") != std::string::npos)
        return {"tahoma.ttf", 0};
    if (n.find("arial") != std::string::npos || n.find("helvetica") != std::string::npos) return {"arial.ttf", 0};
    if (n.find("marlett") != std::string::npos) return {"marlett.ttf", 0};
    return {"segoeui.ttf", 0};
}

std::mutex g_mu;
std::map<std::string, std::shared_ptr<FontFile>> g_files;
std::map<std::string, std::shared_ptr<FontInstance>> g_instances;

std::shared_ptr<FontFile> load(const char* file, u32 index) {
    std::string name = file;
    for (auto& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    std::string key = name + "#" + std::to_string(index);
    static std::mutex mu;
    std::lock_guard lk(mu);
    auto it = g_files.find(key);
    if (it != g_files.end()) return it->second;
    std::shared_ptr<FontFile> f;
    for (auto& have : all_fonts()) {
        std::string base = have->path.substr(have->path.rfind('/') + 1);
        for (auto& ch : base) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (base == name && have->index == index && have->there()) f = have;
    }
    if (!f) PN_INFO("[font] cannot load %s", file);
    g_files[key] = f;
    return f;
}

}  // namespace

static std::mutex g_linked_mu;
static std::vector<LinkedGlyph>& linked_glyphs() {
    static auto& v = *new std::vector<LinkedGlyph>;
    return v;
}

LinkedGlyph linked_glyph(u16 id) {
    std::lock_guard lk(g_linked_mu);
    auto& all = linked_glyphs();
    const size_t i = id - kLinkedGlyph;
    return id >= kLinkedGlyph && i < all.size() ? all[i] : LinkedGlyph{nullptr, 0};
}

// The fonts of the scripts that Segoe UI has no letters of.
static const std::vector<std::shared_ptr<FontFile>>& script_fonts() {
    static const auto& fonts = *new std::vector<std::shared_ptr<FontFile>>([] {
        std::vector<std::shared_ptr<FontFile>> v;
        for (const char* n : {"leelawui.ttf", "nirmala.ttc", "msyh.ttc", "malgun.ttf", "yugothm.ttc", "msjh.ttc", "seguisym.ttf",
                              "ebrima.ttf", "gadugi.ttf", "mmrtext.ttf", "himalaya.ttf", "monbaiti.ttf", "msyi.ttf", "taile.ttf",
                              "ntailu.ttf", "phagspa.ttf", "javatext.ttf", "mvboli.ttf"})
            if (auto f = load(n, 0)) v.push_back(f);
        return v;
    }());
    return fonts;
}

u16 FontInstance::glyph_id(u32 cp, bool any) const {
    u16 g = file->glyph_index(cp);
    // No letters: controls, private use, and halves of surrogate pairs.
    if (g || cp < 0xA0 || (cp >= 0xD800 && cp < 0xF900) || file->num_glyphs > kLinkedGlyph) return g;
    static auto& known = *new std::map<std::pair<const FontFile*, u32>, u16>;  // {the first font asked, character} -> number
    const std::pair<const FontFile*, u32> key{fallback.get(), any ? cp : cp | 0x80000000};
    {
        std::lock_guard lk(g_linked_mu);
        if (auto it = known.find(key); it != known.end()) return it->second;
    }
    const FontFile* from = fallback.get();
    if (from) g = from->glyph_index(cp);
    if (!g && any)
        for (auto& f : script_fonts())
            if ((g = f->glyph_index(cp))) {
                from = f.get();
                break;
            }
    std::lock_guard lk(g_linked_mu);
    u16 id = 0;
    if (g) {
        static auto& numbers = *new std::map<std::pair<const FontFile*, u16>, u16>;
        auto& all = linked_glyphs();
        if (auto it = numbers.find({from, g}); it != numbers.end()) id = it->second;
        else if (all.size() < 0x7FFF) {  // 0xFFFF is no glyph
            id = static_cast<u16>(kLinkedGlyph + all.size());
            all.push_back({from, g});
            numbers[{from, g}] = id;
        }
    }
    return known[key] = id;
}

const Glyph& FontInstance::glyph_by_id(u16 id) {
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    const LinkedGlyph own = glyph_source(id);
    const bool other = own.file != file.get();
    Glyph gl = render(*own.file, own.glyph, other ? static_cast<float>(em) / own.file->units_per_em : scale, advance_for(id, em), bold_synth,
                      italic && (other || !own.file->italic), turn);
    return cache.emplace(id, std::move(gl)).first->second;
}

LinkedGlyph FontInstance::glyph_source(u16 id) const { return is_linked(id) ? linked_glyph(id) : LinkedGlyph{file.get(), id}; }

i32 FontInstance::advance_for(u16 id, i32 size) const {
    const auto [f, g] = glyph_source(id);
    const i32 own = own_widths ? f->advance_at(g, size) : -1;
    return own >= 0 ? own : static_cast<i32>((i64(2) * f->advance_units(g) * size + f->units_per_em) / (2 * f->units_per_em));
}

Contours FontInstance::outline(u16 id, const float m[4], bool bold) const {
    const auto [f, g] = glyph_source(id);
    const bool other = f != file.get();
    const float k = other ? static_cast<float>(em) / f->units_per_em : scale, slant = italic && (other || !f->italic) ? kFontSlant : 0;
    Contours contours;
    f->outline(g, contours);
    // First to its size, then turned and slanted: Windows rounds after each.
    auto round64 = [](float v) { return std::floor(v * 64 + 0.5f) / 64; };
    float wide = std::hypot(m[0], m[1]), high = wide > 0 ? std::fabs(m[0] * m[3] - m[1] * m[2]) / wide : 0;
    if (!(high > 0)) wide = high = 1;
    for (auto& ct : contours) {
        for (auto& p : ct) p = {round64((p.x + p.y * slant) * k * wide), round64(p.y * k * high), p.on};
        if (bold) {  // the right side of every stroke goes a pixel on: there the contour goes down
            const Contours::value_type thin = ct;
            const size_t n = thin.size();
            auto moved = [](float dy, float other) { return (dy ? dy : other) < 0 ? 0.5f : 0.0f; };
            for (size_t i = 0; i < n; ++i) {
                const float in = thin[i].y - thin[(i + n - 1) % n].y, out = thin[(i + 1) % n].y - thin[i].y;
                ct[i].x += moved(in, out) + moved(out, in);
            }
        }
        for (auto& p : ct) {
            const float x = p.x / wide, y = p.y / high;
            p = {round64(x * m[0] + y * m[2]), round64(x * m[1] + y * m[3]), p.on};
        }
    }
    return contours;
}

Glyph outline_picture(const Contours& contours, i32 fine, i32 bold_x, i32 bold_y, bool draw) {
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (auto& ct : contours)
        if (ct.size() > 1)
            for (auto& p : ct) {
                minx = std::min(minx, p.x); maxx = std::max(maxx, p.x);
                miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
            }
    if (!(maxx >= minx) || std::max({-minx, -miny, maxx, maxy}) > 1e8f) return {};
    // What has the middle of a sample in it counts, and something always does.
    const float n = static_cast<float>(fine);
    auto from = [&](float v) { return static_cast<i32>(std::floor(std::ceil(v * n - 0.5f) / n)); };
    auto to = [&](float v) { return static_cast<i32>(std::ceil(std::floor(v * n + 0.5f) / n)); };
    Glyph g;
    const i32 left = from(minx), bottom = from(miny);
    g.width = std::max(to(maxx) - left, 1) + std::abs(bold_x);
    g.height = std::max(to(maxy) - bottom, 1) + std::abs(bold_y);
    g.left = left + std::min(bold_x, 0);
    g.top = bottom + std::min(bold_y, 0) + g.height;
    const size_t pixels = size_t(g.width) * g.height;
    if (!draw || pixels > 1 << 24) return g;
    // Along the rows and along the columns, for lines that are thin either way.
    std::vector<u64> in(pixels);
    auto mark = [&](i32 x, i32 y) { in[size_t(y / fine) * g.width + x / fine] |= u64(1) << (y % fine * fine + x % fine); };
    sample(edges_of(contours, n, g.left * fine, g.top * fine, 6), g.width * fine, g.height * fine, mark);
    Contours across = contours;
    for (auto& ct : across)
        for (auto& p : ct) p = {-p.y, -p.x, p.on};
    sample(edges_of(across, n, -g.top * fine, -g.left * fine, 6), g.height * fine, g.width * fine, [&](i32 x, i32 y) { mark(y, x); });
    g.alpha.resize(pixels);
    for (size_t i = 0; i < pixels; ++i) g.alpha[i] = static_cast<u8>(std::popcount(in[i]));
    if (!bold_x && !bold_y) return g;
    const std::vector<u8> thin = g.alpha;
    for (i32 y = 0; y < g.height; ++y)
        for (i32 x = 0; x < g.width; ++x) {
            const i32 fx = x - bold_x, fy = y + bold_y;
            if (fx < 0 || fy < 0 || fx >= g.width || fy >= g.height) continue;
            u8& a = g.alpha[size_t(y) * g.width + x];
            a = static_cast<u8>(std::min(a + thin[size_t(fy) * g.width + fx], fine * fine));
        }
    return g;
}

constexpr size_t kOwnFonts = 1024;  // that a program may add: the list has room for them, and never moves
static std::vector<std::shared_ptr<FontFile>>& font_list() {
    static auto& fonts = *new std::vector<std::shared_ptr<FontFile>>;
    static std::once_flag once;
    std::call_once(once, [] {
        struct Room {
            ~Room() { fonts.reserve(fonts.size() + kOwnFonts); }
        } room;
        ResolvedPath rp;
        if (!nt_success(resolve_nt_path(u"\\??\\C:\\Windows\\Fonts", rp)) || !rp.exists) return;
        std::vector<std::string> names;
        if (DIR* dir = opendir(rp.host.c_str())) {
            while (dirent* e = readdir(dir)) {
                std::string n = e->d_name, ext = n.size() > 4 ? n.substr(n.size() - 4) : "";
                for (auto& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".ttf" || ext == ".ttc") names.push_back(n);
            }
            closedir(dir);
        }
        std::sort(names.begin(), names.end());
        for (auto& n : names) {
            auto first = FontFile::open(rp.host + "/" + n, 0);
            if (!first) continue;
            // A variable font is drawn here in its default weight. For some (Noto Sans SC) that is a hairline: programs that
            // draw with GDI are better off with another font. DirectWrite reads the files itself and has every weight.
            u32 off, len;
            if (first->weight_class < 300 && first->table(0x66766172, off, len)) continue;  // fvar
            fonts.push_back(first);
            u32 count = first->u32_(0) == 0x74746366 ? first->u32_(8) : 1;
            for (u32 i = 1; i < count && i < 16; ++i)
                if (auto f = FontFile::open(rp.host + "/" + n, i)) fonts.push_back(f);
        }
        for (auto& f : fonts) f->windows = true;
    });
    return fonts;
}
const std::vector<std::shared_ptr<FontFile>>& all_fonts() { return font_list(); }

static std::mutex g_added_mu;

int add_fonts(const std::string& host_path, u32 flags) {
    std::lock_guard lk(g_added_mu);
    auto& list = font_list();
    const u32 way = flags >> 4 & 3;
    int n = 0;
    for (auto& f : list)
        if (f->path == host_path) ++f->added[way], ++n;
    if (n) return n;
    auto first = FontFile::open(host_path, 0);
    if (!first || !first->num_glyphs || first->families.empty()) return 0;
    const u32 count = first->u32_(0) == 0x74746366 ? std::min(first->u32_(8), 16u) : 1;
    for (u32 i = 0; i < count && list.size() < list.capacity(); ++i)
        if (auto f = i ? FontFile::open(host_path, i) : first) ++f->added[way], list.push_back(f), ++n;
    return n;
}

// A font goes when it was taken back as often as it was added, in the same way. Those of Windows stay: the folder of the fonts
// adds and takes back each of them for its picture.
bool remove_fonts(const std::string& host_path, u32 flags) {
    std::lock_guard lk(g_added_mu);
    const u32 way = flags >> 4 & 3;
    bool any = false;
    for (auto& f : font_list()) {
        if (f->path != host_path) continue;
        if (f->added[way] > 0) --f->added[way], any = true;
        else if (way & 2 && f->added[way & 1] > 0) any = true;  // FR_NOT_ENUM, but it was added without: nothing happens, and it is no error
    }
    return any;
}

std::vector<u8> font_charsets(const FontFile& f) {
    static const struct { u32 bit; u8 charset; } kPages[] = {
        {0, 0}, {1, 238}, {2, 204}, {3, 161}, {4, 162}, {5, 177}, {6, 178}, {7, 186}, {8, 163},
        {16, 222}, {17, 128}, {18, 134}, {19, 129}, {20, 136}, {31, 2}};
    std::vector<u8> out;
    for (auto& p : kPages)
        if (f.sig.csb[0] >> p.bit & 1) out.push_back(p.charset);
    if (out.empty()) out.push_back(f.symbol ? 2 : 0);
    return out;
}

// The installed face that best fits a name, weight and slant.
static std::shared_ptr<FontFile> find_family(const std::u16string& name, i32 weight, bool italic) {
    std::shared_ptr<FontFile> best;
    int best_score = 0;
    std::u16string want = upcase(name[0] == u'@' ? name.substr(1) : name);
    for (auto& f : all_fonts()) {
        if (!f->there()) continue;
        bool match = upcase(f->full) == want;
        for (auto& n : f->families) match = match || upcase(n) == want;
        if (!match) continue;
        int score = 10000 - std::abs(weight - i32(f->weight_class)) - (italic != f->italic ? 2000 : 0);
        if (score > best_score) {
            best_score = score;
            best = f;
        }
    }
    return best;
}

std::shared_ptr<FontInstance> font_instance(const std::u16string& face, i32 height, i32 weight, bool italic,
                                            bool underline, bool strikeout, u8 charset, bool own_widths) {
    if (weight == 0) weight = 400;
    std::shared_ptr<FontFile> f = face.empty() ? nullptr : find_family(face, weight, italic);
    if (!f) {
        FaceFile ff = face_file(face, weight);
        f = load(ff.file, ff.index);
    }
    if (!f) f = load("segoeui.ttf", 0);
    if (!f) f = load("arial.ttf", 0);
    if (!f) return nullptr;
    std::string key = f->path + "#" + std::to_string(f->index) + "/" + std::to_string(height) + "/" +
                      std::to_string(weight) + (italic ? "i" : "") + (underline ? "u" : "") + (strikeout ? "s" : "") +
                      "/" + std::to_string(charset) + (own_widths ? "" : "p");  // the character set is the instance's, not the face's
    std::lock_guard lk(g_mu);
    auto it = g_instances.find(key);
    if (it != g_instances.end()) return it->second;
    auto in = std::make_shared<FontInstance>();
    in->file = f;
    in->face = face;
    const FontFile::Size size = f->size_for(height ? height : -12);
    in->em = size.em;
    in->scale = static_cast<float>(size.em) / f->units_per_em;
    in->ascent = size.ascent;
    in->descent = size.descent;
    in->own_widths = own_widths;
    in->internal_leading = std::max(0, in->ascent + in->descent - in->em);
    in->external_leading = std::max(0, scaled(f->line_gap, size.scale));
    in->ave_width = std::max(1, scaled(f->avg_width, size.scale));
    in->max_width = std::max(in->ave_width, scaled(f->max_advance, size.scale));
    in->weight = weight;
    in->bold_synth = weight >= 600 && f->weight_class < 600;
    in->italic = italic;
    in->underline = underline;
    in->strikeout = strikeout;
    in->fixed_pitch = f->fixed;
    in->charset = charset;
    // Other scripts, East Asian above all, fall back to the font of the language, as Windows' font linking does.
    const int page = g_config.acp == 932 ? 17 : g_config.acp == 949 ? 19 : g_config.acp == 950 ? 20 : 18;
    if (!(f->sig.csb[0] >> page & 1)) {
        in->fallback = load(installed_language().fallback, 0);
    }
    in->id = static_cast<u32>(g_instances.size()) + 1;
    g_instances[key] = in;
    return in;
}

std::shared_ptr<FontInstance> turned_font(const std::shared_ptr<FontInstance>& f, const float turn[4]) {
    // Only the last few: what a program turns bit by bit comes with ever new angles.
    static std::vector<std::shared_ptr<FontInstance>> recent;
    std::lock_guard lk(g_mu);
    for (size_t i = 0; i < recent.size(); ++i) {
        if (recent[i]->id != f->id || std::memcmp(recent[i]->turn, turn, sizeof recent[i]->turn)) continue;
        std::rotate(recent.begin(), recent.begin() + static_cast<long>(i), recent.begin() + static_cast<long>(i) + 1);
        return recent[0];
    }
    auto t = std::make_shared<FontInstance>(*f);
    t->cache.clear();
    std::memcpy(t->turn, turn, sizeof t->turn);
    if (recent.size() == 16) recent.pop_back();
    recent.insert(recent.begin(), t);
    return t;
}

}  // namespace pn::win32k
