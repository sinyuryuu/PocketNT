// Paths: what a program draws between BeginPath and EndPath is kept, and then filled, drawn with the pen, or made a region or the clip.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>

#include "../syscall.hpp"
#include "draw.hpp"
#include "window.hpp"

namespace pn::win32k {

static double fine(double x) { return std::floor(x * 16 + 0.5) / 16; }

using Point4 = Dc::Path::At;  // where, and PT_MOVETO 6, PT_LINETO 2 or PT_BEZIERTO 4, with PT_CLOSEFIGURE 1
constexpr u8 kClose = 1, kLine = 2, kCurve = 4, kMove = 6;

bool in_path(const Dc& d) { return d.path && d.path->open; }

static i32* position(Dc& d) { return gp<i32>(d.user + dca::ptlCurrent); }

// From the program's coordinates to the device's, where the path stays when the program moves its origin, and back.
static Point4 to_device(const Dc& d, Point4 p) {
    p.x = d.mirrored() ? d.axis() - 1 - p.x - d.base_x : d.org_x + p.x - d.base_x;
    p.y += d.org_y - d.base_y;
    return p;
}
static Spot from_device(const Dc& d, const Point4& p) {
    return {d.mirrored() ? d.axis() - 1 - p.x - d.base_x : p.x + d.base_x - d.org_x, p.y + d.base_y - d.org_y};
}

void path_shape(Dc& d, const std::vector<Point4>& v) {
    for (const Point4& p : v) d.path->v.push_back(to_device(d, p));
    d.path->apart = true;
}

void path_on(Dc& d, const std::vector<Point4>& v, i32 x, i32 y) {
    i32* at = position(d);
    Dc::Path& path = *d.path;
    if (path.apart || path.v.empty() || at[0] != path.x || at[1] != path.y) path.v.push_back(to_device(d, {double(at[0]), double(at[1]), kMove}));
    for (const Point4& p : v) path.v.push_back(to_device(d, p));
    path.apart = path.v.back().kind & kClose;
    path.x = at[0] = x;
    path.y = at[1] = y;
}

std::vector<Point4> path_arc(Spot c, double rx, double ry, double from, double sweep, u8 first) {
    // A curve for what lies in each quarter.
    std::vector<double> cuts{from};
    const double way = sweep < 0 ? -1 : 1, quarter = M_PI / 2;
    for (double k = std::floor(way * from / quarter + 1e-6) + 1; k * quarter - way * from < way * sweep - 1e-6; ++k) cuts.push_back(way * k * quarter);
    cuts.push_back(from + sweep);
    auto at = [&](double x, double y, u8 kind) { return Point4{fine(c.x + rx * x), fine(c.y - ry * y), kind}; };
    std::vector<Point4> v{at(std::cos(from), std::sin(from), first)};
    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double a = cuts[i], b = cuts[i + 1], h = 4.0 / 3 * std::tan((b - a) / 4);
        v.push_back(at(std::cos(a) - h * std::sin(a), std::sin(a) + h * std::cos(a), kCurve));
        v.push_back(at(std::cos(b) + h * std::sin(b), std::sin(b) - h * std::cos(b), kCurve));
        v.push_back(at(std::cos(b), std::sin(b), kCurve));
    }
    return v;
}

// The path's figures as straight lines. Windows halves its steps along a curve where they bend by more than two thirds of a pixel, and doubles
// them again where it can: that gives every point of the 400 curves it was asked about. It counts in sixteenths of a pixel.
static std::vector<Figure> flat(const Dc::Path& path) {
    std::vector<Figure> out;
    for (size_t i = 0; i < path.v.size(); ++i) {
        const Point4& p = path.v[i];
        const u8 kind = p.kind & ~kClose;
        if (kind == kMove || out.empty()) {
            out.push_back({{{p.x, p.y}}, false});
            continue;
        }
        auto& v = out.back().v;
        if (kind == kCurve && i + 2 < path.v.size()) {
            const Spot a = v.back(), b{p.x, p.y}, c{path.v[i + 1].x, path.v[i + 1].y}, e{path.v[i + 2].x, path.v[i + 2].y};
            const double ax = a.x - 2 * b.x + c.x, ay = a.y - 2 * b.y + c.y, bx = b.x - 2 * c.x + e.x, by = b.y - 2 * c.y + e.y;
            auto bends = [&](u32 k, u32 n) {  // in the step from k / n on
                double most = 0;
                for (const double t : {double(k) / n, double(k + 1) / n}) most = std::max({most, std::fabs(ax + (bx - ax) * t), std::fabs(ay + (by - ay) * t)});
                return most * 3 > 2.0 * n * n;
            };
            u32 k = 0, n = 1;
            while (n < 1024 && bends(0, n)) n *= 2;
            while (++k < n) {
                const double t = double(k) / n, u = 1 - t;
                v.push_back({fine(u * u * u * a.x + 3 * u * u * t * b.x + 3 * u * t * t * c.x + t * t * t * e.x),
                             fine(u * u * u * a.y + 3 * u * u * t * b.y + 3 * u * t * t * c.y + t * t * t * e.y)});
                if (k % 2 == 0 && !bends(k / 2, n / 2)) k /= 2, n /= 2;
                else while (n < 1024 && bends(k, n)) k *= 2, n *= 2;
            }
            v.push_back(e);
            i += 2;
        } else {
            v.push_back({p.x, p.y});
        }
        out.back().closed = path.v[i].kind & kClose;
    }
    return out;
}

static std::vector<Figure> on_surface(const Dc& d, std::vector<Figure> f) {
    for (Figure& g : f)
        for (Spot& p : g.v) p.x += d.base_x, p.y += d.base_y;
    return f;
}

static void keep(Dc& d, const std::vector<Figure>& f) {
    d.path->v.clear();
    for (const Figure& g : f)
        for (size_t i = 0; i < g.v.size(); ++i)
            d.path->v.push_back({g.v[i].x, g.v[i].y, static_cast<u8>(i ? g.closed && i + 1 == g.v.size() ? kLine | kClose : kLine : kMove)});
}

static bool winding(const Dc& d) { return *gp<u8>(d.user + dca::jFillMode) == 2; }

// The DC with a path that is ready, or null and why in the last error.
static std::shared_ptr<Dc> ready(Call& c) {
    auto d = dc_get(c.arg(0));
    if (d && d->path && !d->path->open) return d;
    set_last_error(c, d ? 1003 : 6);  // ERROR_CAN_NOT_COMPLETE, ERROR_INVALID_HANDLE
    return nullptr;
}

void path_text(Dc& d, FontInstance& f, Spot o, const float m[4], i32 pen, i32 base, i32 width, bool opaque, const char16_t* s, u32 n, const i32* dx,
               const i32* dy, bool glyphs) {
    o.x -= d.base_x, o.y -= d.base_y;
    auto at = [&](double u, double v, u8 kind) { d.path->v.push_back({o.x + u * m[0] + v * m[2], o.y + u * m[1] + v * m[3], kind}); };
    auto bar = [&](i32 l, i32 t, i32 r, i32 b) { at(l, t, kMove), at(r, t, kLine), at(r, b, kLine), at(l, b, kLine | kClose); };
    if (opaque) bar(pen, base - f.ascent, pen + width, base + f.descent);
    const i32 from = pen;
    static constexpr float as_it_is[4] = {1, 0, 0, 1};
    for (u32 i = 0; i < n; ++i) {
        u32 cp = s[i];
        const u32 first = i;
        if (!glyphs && cp >= 0xD800 && cp < 0xDC00 && i + 1 < n) cp = 0x10000 + ((cp - 0xD800) << 10) + (s[++i] - 0xDC00);
        const u16 id = glyphs ? static_cast<u16>(cp) : f.glyph_id(cp);
        // As GetGlyphOutline gives it: of each contour its size, its kind and where it starts; then pieces of a kind, a count and points.
        const std::string data = native_outline(f.outline(id, as_it_is, f.bold_synth), true);
        auto number = [&](size_t i) { i32 v; std::memcpy(&v, data.data() + i, 4); return v; };
        auto point = [&](size_t i, u8 kind) { at(pen + number(i) / 65536.0, base - number(i + 4) / 65536.0, kind); };
        for (size_t c = 0; c + 16 <= data.size();) {
            const size_t end = c + static_cast<u32>(number(c));
            point(c + 8, kMove);
            for (size_t k = c + 16; k + 4 <= end;) {
                const u32 head = static_cast<u32>(number(k)), count = head >> 16;
                k += 4;
                for (u32 j = 0; j < count; ++j, k += 8) point(k, (head & 0xFFFF) == 1 ? kLine : kCurve);
            }
            d.path->v.back().kind |= kClose;
            c = end;
        }
        pen += dx ? dx[first] : glyphs ? f.glyph_by_id(id).advance : f.glyph(cp).advance;
        if (dy) base -= dy[first];
    }
    if (f.underline) bar(from, base + 1, pen, base + 2);
    if (f.strikeout) bar(from, base - f.ascent / 3, pen, base - f.ascent / 3 + 1);
    d.path->apart = true;
}

// The edge of what a pen `2 * h` wide covers, for the winding mode: one side of a line and back on the other, or both of a closed one.
std::vector<Figure> widened(const std::vector<Figure>& figures, double h, u32 style, double miter) {
    const u32 cap = style & 0xF00, join = style & 0xF000;  // PS_ENDCAP_SQUARE 0x100, _FLAT 0x200; PS_JOIN_BEVEL 0x1000, _MITER 0x2000
    std::vector<Figure> out;
    for (const Figure& f : figures) {
        std::vector<Spot> v;
        for (const Spot& p : f.v)
            if (v.empty() || p.x != v.back().x || p.y != v.back().y) v.push_back(p);
        if (f.closed && v.size() > 1 && v[0].x == v.back().x && v[0].y == v.back().y) v.pop_back();
        if (v.size() < 2) {
            if (!v.empty() && !cap) out.push_back({arc(v[0], h, h, 0, 2 * M_PI), true});
            continue;
        }
        const bool closed = f.closed && v.size() > 2;
        Figure edge{{}, true};
        auto& e = edge.v;
        auto round = [&](Spot c, Spot from, Spot to) {  // the way the line turns
            const double a = std::atan2(from.y, from.x);
            double sweep = std::atan2(to.y, to.x) - a;
            while (sweep < 0) sweep += 2 * M_PI;
            for (const Spot& p : arc(c, h, h, -a, -sweep)) e.push_back(p);
        };
        auto side = [&] {
            const size_t n = v.size(), lines = closed ? n : n - 1;
            auto along = [&](size_t i) {
                const Spot a = v[i % n], b = v[(i + 1) % n];
                const double len = std::hypot(b.x - a.x, b.y - a.y);
                return Spot{(b.x - a.x) / len * h, (b.y - a.y) / len * h};
            };
            for (size_t i = 0; i < lines; ++i) {
                const Spot to = along(i), a = v[i], b = v[(i + 1) % n], s{to.y, -to.x};
                e.push_back({a.x + s.x, a.y + s.y});
                e.push_back({b.x + s.x, b.y + s.y});
                if (!closed && i + 1 == lines) {
                    if (cap == 0x100) {
                        e.push_back({b.x + s.x + to.x, b.y + s.y + to.y});
                        e.push_back({b.x - s.x + to.x, b.y - s.y + to.y});
                    } else if (!cap) {
                        round(b, s, {-s.x, -s.y});
                    }
                    break;
                }
                const Spot next = along(i + 1), t{next.y, -next.x};
                const double turn = to.x * next.y - to.y * next.x, same = (to.x * next.x + to.y * next.y) / (h * h);
                if (turn < 0) {
                    e.push_back(b);  // on the inner side
                } else if (!join) {
                    round(b, s, t);
                } else if (join == 0x2000 && 2 <= miter * miter * (1 + same)) {
                    e.push_back({b.x + (s.x + t.x) / (1 + same), b.y + (s.y + t.y) / (1 + same)});
                }
            }
        };
        side();
        if (closed) {
            out.push_back(edge);
            e.clear();
        }
        std::reverse(v.begin(), v.end());
        side();
        out.push_back(std::move(edge));
    }
    return out;
}

// NtGdiBeginPath(hdc)
NTSYS(NtGdiBeginPath) {
    auto d = dc_get(c.arg(0));
    if (!d) return 0;
    d->path.emplace();
    return 1;
}

// NtGdiEndPath(hdc), NtGdiCloseFigure(hdc), NtGdiAbortPath(hdc)
NTSYS(NtGdiEndPath) {
    auto d = dc_get(c.arg(0));
    if (!d || !in_path(*d)) return set_last_error(c, 1003), 0;
    d->path->open = false;
    return 1;
}
NTSYS(NtGdiCloseFigure) {
    auto d = dc_get(c.arg(0));
    if (!d || !in_path(*d)) return set_last_error(c, 1003), 0;
    auto& v = d->path->v;
    if (!v.empty() && v.back().kind != kMove) v.back().kind |= kClose;
    d->path->apart = true;
    return 1;
}
NTSYS(NtGdiAbortPath) {
    auto d = dc_get(c.arg(0));
    if (!d) return 0;
    d->path.reset();
    return 1;
}

// NtGdiFillPath(hdc), NtGdiStrokePath(hdc), NtGdiStrokeAndFillPath(hdc): the path is gone then
static u64 draw_path(Call& c, bool inside, bool lines) {
    auto d = ready(c);
    if (!d) return 0;
    auto f = on_surface(*d, flat(*d->path));
    d->path.reset();
    if (inside)
        for (const Rect& r : figure_rects(*d, f, winding(*d))) fill_brush(*d, r, *gp<u64>(d->user + dca::hbrush));
    if (inside && lines)
        for (Figure& g : f) g.closed = true;
    if (lines) stroke(*d, f);
    return 1;
}
NTSYS(NtGdiFillPath) { return draw_path(c, true, false); }
NTSYS(NtGdiStrokePath) { return draw_path(c, false, true); }
NTSYS(NtGdiStrokeAndFillPath) { return draw_path(c, true, true); }

// NtGdiFlattenPath(hdc), NtGdiWidenPath(hdc)
NTSYS(NtGdiFlattenPath) {
    auto d = ready(c);
    if (!d) return 0;
    keep(*d, flat(*d->path));
    return 1;
}
NTSYS(NtGdiWidenPath) {
    auto d = ready(c);
    if (!d) return 0;
    auto pen = gdi_get_as<Pen>(*gp<u64>(d->user + dca::hpen), GDI_PEN);
    keep(*d, widened(flat(*d->path), pen ? std::clamp(pen->width, 1, 32768) / 2.0 : 0.5, pen ? pen->ends : 0, std::bit_cast<float>(d->miter)));
    return 1;
}

// The pixels inside, in the device's coordinates.
static Rects path_rects(Dc& d) { return polygon_rects(flat(*d.path), winding(d), INT32_MIN, INT32_MAX, 0.5); }

// NtGdiPathToRegion(hdc) -> region
NTSYS(NtGdiPathToRegion) {
    auto d = ready(c);
    if (!d) return 0;
    const bool empty = d->path->v.empty();
    const u64 r = empty ? 0 : new_region(path_rects(*d));
    d->path.reset();
    return r;
}

// NtGdiSelectClipPath(hdc, mode): RGN_AND 1 to RGN_COPY 5
NTSYS(NtGdiSelectClipPath) {
    const u32 mode = c.arg32(1);
    if (mode < 1 || mode > 5) return set_last_error(c, 87), 0;  // ERROR_INVALID_PARAMETER
    auto d = ready(c);
    if (!d) return 0;
    const bool empty = d->path->v.empty();
    if (!empty) select_clip(*d, path_rects(*d), mode);
    d->path.reset();
    return !empty;
}

// NtGdiGetPath(hdc, POINT*, types*, room) -> points, or -1; without room how many there are
NTSYS(NtGdiGetPath) {
    auto d = ready(c);
    if (!d) return ~0ull;
    const auto& v = d->path->v;
    const i32 room = static_cast<i32>(c.arg32(3));
    if (!room) return v.size();
    if (room < 0 || size_t(room) < v.size()) return set_last_error(c, 87), ~0ull;
    for (size_t i = 0; i < v.size(); ++i) {
        const Spot p = from_device(*d, v[i]);
        gp<Point>(c.arg(1))[i] = {static_cast<i32>(std::floor(p.x + 0.5)), static_cast<i32>(std::floor(p.y + 0.5))};
        gp<u8>(c.arg(2))[i] = v[i].kind;
    }
    return v.size();
}

// NtGdiPolyDraw(hdc, POINT*, types*, n): lines and curves, into the path or at once
NTSYS(NtGdiPolyDraw) {
    auto d = dc_get(c.arg(0));
    const u32 n = c.arg32(3);
    if (!d) return 0;
    const Point* p = gp<Point>(c.arg(1));
    const u8* kind = gp<u8>(c.arg(2));
    for (u32 i = 0; i < n; ++i) {
        const u32 k = kind[i] & ~kClose;
        if (k == kCurve && i + 2 < n && kind[i] == kCurve && kind[i + 1] == kCurve && (kind[i + 2] & ~kClose) == kCurve) i += 2;
        else if (kind[i] != kMove && k != kLine) return set_last_error(c, 87), 0;
    }
    const bool keeps = in_path(*d);
    auto before = std::move(d->path);
    if (keeps) d->path = std::move(before);
    else d->path.emplace();
    for (u32 i = 0; i < n; ++i) {
        if (kind[i] == kMove) {
            position(*d)[0] = p[i].x, position(*d)[1] = p[i].y;
            d->path->apart = true;
            continue;
        }
        std::vector<Point4> v;
        const u32 last = i + ((kind[i] & ~kClose) == kCurve ? 2 : 0);
        for (; i <= last; ++i) v.push_back({double(p[i].x), double(p[i].y), kind[i]});
        i = last;
        path_on(*d, v, p[i].x, p[i].y);
    }
    if (keeps) return 1;
    const auto f = on_surface(*d, flat(*d->path));
    d->path = std::move(before);
    stroke(*d, f);
    return 1;
}

}  // namespace pn::win32k
