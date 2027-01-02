#include "filter.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

namespace pn::win32k {
namespace {

using Px = float __attribute__((vector_size(16)));  // blue, green, red, alpha
using Bytes = u8 __attribute__((vector_size(4)));

Px load(u32 p) { return __builtin_convertvector(std::bit_cast<Bytes>(p), Px) * (1.f / 255); }
u32 store(Px p) {
    p = p * 255 + .5f;
    for (int i = 0; i < 4; ++i) p[i] = p[i] > 0 ? std::min(p[i], 255.f) : 0;
    return std::bit_cast<u32>(__builtin_convertvector(p, Bytes));
}
Px straight(Px p) {
    const float a = p[3];
    if (a <= 0) return {};
    p /= a, p[3] = a;
    return p;
}
Px multiplied(Px p) {
    const float a = p[3];
    p *= a, p[3] = a;
    return p;
}
Px clamped(Px p) {
    for (int i = 0; i < 4; ++i) p[i] = std::clamp(p[i], 0.f, 1.f);
    return p;
}

template <typename F>
Image each(Image&& in, F&& f) {
    u32 last = 0, is = store(f(load(0)));  // neighbours are often the same
    for (u32& p : in.px) {
        if (p != last) last = p, is = store(f(load(p)));
        p = is;
    }
    return std::move(in);
}
template <typename F>
Image both(const Image& a, const Image& b, F&& f) {
    Image out = Image::of(unite(a.at, b.at));
    auto of = [](const Image& i, i32 x, i32 y) {
        return x >= i.at.left && x < i.at.right && y >= i.at.top && y < i.at.bottom ? i.row(y)[x - i.at.left] : 0;
    };
    u32 last[2]{}, is = store(f(load(0), load(0)));
    for (i32 y = out.at.top; y < out.at.bottom; ++y)
        for (i32 x = out.at.left; x < out.at.right; ++x) {
            const u32 p = of(a, x, y), q = of(b, x, y);
            if (p != last[0] || q != last[1]) last[0] = p, last[1] = q, is = store(f(load(p), load(q)));
            out.row(y)[x - out.at.left] = is;
        }
    return out;
}

// A row before a 5x4 matrix for red, green, blue, alpha and 1, as Direct2D has them.
struct Matrix5x4 {
    Px by[5];
    bool as_they_are;
    Matrix5x4(const float* m, bool as_they_are) : as_they_are(as_they_are) {
        for (int i = 0; i < 5; ++i) by[i] = {m[i * 4 + 2], m[i * 4 + 1], m[i * 4], m[i * 4 + 3]};
    }
    Px operator()(Px p, bool clamp = false) const {
        if (!as_they_are) p = straight(p);
        p = by[0] * p[2] + by[1] * p[1] + by[2] * p[0] + by[3] * p[3] + by[4];
        if (clamp) p = clamped(p);
        return as_they_are ? p : multiplied(p);
    }
};
Image colours(Image&& in, const float* m, bool as_they_are, bool clamp) {
    return each(std::move(in), [f = Matrix5x4(m, as_they_are), clamp](Px p) { return f(p, clamp); });
}
// Those of a hue (c and s: of its angle) and of a saturation (c).
std::array<float, 20> turned_colours(float c, float s) {
    return {.213f + c * .787f - s * .213f, .213f - c * .213f + s * .143f, .213f - c * .213f - s * .787f, 0,
            .715f - c * .715f - s * .715f, .715f + c * .285f + s * .140f, .715f - c * .715f + s * .715f, 0,
            .072f - c * .072f + s * .928f, .072f - c * .072f - s * .283f, .072f + c * .928f + s * .072f, 0, 0, 0, 0, 1};
}

float reach_of(float deviation) { return std::ceil(std::clamp(deviation, 0.f, 250.f) * 3); }

// Gaussian: across and down by themselves. Wide ones are made of a smaller picture.
// Behind the edges there is nothing, what is at them, or the picture once more, turned round: not quite from the edge on, as the
// effect brushes of Windows do that with the smaller picture.
enum class Edges { kNothing, kSame, kMirrored };
Image blur(const Image& in, float across, float down, Edges edges, const Rect& at) {
    if (!(across > 0 || down > 0) || in.px.empty()) return in;
    across = std::clamp(across, 0.f, 250.f), down = std::clamp(down, 0.f, 250.f);
    const i32 reach = i32(reach_of(std::max(across, down)));
    i32 by = 1;
    while (std::min(across, down) / float(by) > 4) by *= 2;
    const i32 edge = (reach + by) / by * by;  // so much around the picture, and the small one's pixels begin with it
    const Rect big{in.at.left - edge, in.at.top - edge, in.at.right + edge, in.at.bottom + edge};
    const i32 w = (big.width() + by - 1) / by, h = (big.height() + by - 1) / by;
    std::vector<u32> px(size_t(w) * size_t(h)), other(px.size());
    auto mirrored = [](i32 v, i32 from, i32 to, float deviation) {
        if (v >= from && v < to) return v;
        const float off = std::clamp(deviation / 7.5f, 1.f, 10.f) / 2, l = float(from) + off, size = float(to) - off - l;
        if (size <= 0) return std::clamp(v, from, to - 1);
        const float k = std::fabs(std::remainder(float(v) + .5f - l, 2 * size));
        return std::clamp(i32(std::floor(l + k)), from, to - 1);
    };
    std::vector<i32> column(edges == Edges::kMirrored ? size_t(w * by) : 0);
    for (size_t i = 0; i < column.size(); ++i) column[i] = mirrored(big.left + i32(i), in.at.left, in.at.right, across);
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            if (const i32 u = big.left + x * by, v = big.top + y * by; by == 1 && u >= in.at.left && u < in.at.right && v >= in.at.top && v < in.at.bottom) {
                const i32 n = std::min(in.at.right, big.left + w) - u;  // all of this row that there is
                std::copy_n(in.row(v) + (u - in.at.left), n, px.data() + size_t(y) * size_t(w) + size_t(x));
                x += n - 1;
                continue;
            }
            u32 sum[4]{};
            for (i32 j = 0; j < by; ++j)
                for (i32 i = 0; i < by; ++i) {
                    i32 u = big.left + x * by + i, v = big.top + y * by + j;
                    if (edges == Edges::kMirrored) u = column[size_t(x * by + i)], v = mirrored(v, in.at.top, in.at.bottom, down);
                    else if (edges == Edges::kSame) u = std::clamp(u, in.at.left, in.at.right - 1), v = std::clamp(v, in.at.top, in.at.bottom - 1);
                    else if (u < in.at.left || u >= in.at.right || v < in.at.top || v >= in.at.bottom) continue;
                    const u32 p = in.row(v)[u - in.at.left];
                    for (int c = 0; c < 4; ++c) sum[c] += p >> c * 8 & 0xFF;
                }
            const u32 n = u32(by * by);
            for (int c = 0; c < 4; ++c) px[size_t(y) * size_t(w) + size_t(x)] |= (sum[c] + n / 2) / n << c * 8;
        }
    std::vector<u32> sum(size_t(std::max(w, h)) * 4);
    std::vector<u32> k;
    i32 r = 0;
    auto spread = [&](float deviation) {
        // To make it small, and large again, spreads it a little, too.
        const float d = by == 1 ? deviation : std::sqrt(deviation * deviation / float(by * by) - .25f);
        r = i32(std::ceil(d * 3));
        std::vector<float> share(size_t(r) + 1, 1);
        float all = 1;
        for (i32 i = 1; i <= r; ++i) all += 2 * (share[size_t(i)] = std::exp(-float(i * i) / (2 * d * d)));
        k.clear();
        for (const float s : share) k.push_back(u32(std::lround(s / all * 65536)));
    };
    auto pass = [&](const std::vector<u32>& from, std::vector<u32>& to, i32 w, i32 h) {  // down
        const size_t n = size_t(w) * 4;
        for (i32 y = 0; y < h; ++y) {
            std::fill_n(sum.data(), n, 0x8000u);
            for (i32 i = -r; i <= r; ++i) {
                if (y + i < 0 || y + i >= h) continue;
                const u8* s = reinterpret_cast<const u8*>(from.data() + size_t(y + i) * size_t(w));
                const u32 f = k[size_t(std::abs(i))];
                for (size_t x = 0; x < n; ++x) sum[x] += s[x] * f;
            }
            u8* d = reinterpret_cast<u8*>(to.data() + size_t(y) * size_t(w));
            for (size_t x = 0; x < n; ++x) d[x] = u8(std::min(sum[x] >> 16, 255u));
        }
    };
    auto turned = [](const std::vector<u32>& from, std::vector<u32>& to, i32 w, i32 h) {
        for (i32 top = 0; top < h; top += 16)
            for (i32 x = 0; x < w; ++x)
                for (i32 y = top; y < std::min(top + 16, h); ++y) to[size_t(x) * size_t(h) + size_t(y)] = from[size_t(y) * size_t(w) + size_t(x)];
    };
    spread(down), pass(px, other, w, h), turned(other, px, w, h), spread(across), pass(px, other, h, w), turned(other, px, h, w);
    Image out = Image::of(at);
    const Rect there = intersect(at, big);
    for (i32 y = there.top; y < there.bottom; ++y)
        for (i32 x = there.left; x < there.right; ++x) {
            u32& p = out.row(y)[x - out.at.left];
            if (by == 1) {
                p = px[size_t(y - big.top) * size_t(w) + size_t(x - big.left)];
                continue;
            }
            const i32 u = (x - big.left) * 2 + 1 - by, v = (y - big.top) * 2 + 1 - by;  // in halves of the large pixels
            const i32 x0 = std::max(u, 0) / (2 * by), y0 = std::max(v, 0) / (2 * by), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
            const u32 a = u32(std::max(u, 0) % (2 * by)), b = u32(std::max(v, 0) % (2 * by)), n = u32(2 * by);
            const u32 *one = px.data() + size_t(y0) * size_t(w), *two = px.data() + size_t(y1) * size_t(w);
            for (int c = 0; c < 32; c += 8) {
                auto of = [&](u32 p) { return p >> c & 0xFF; };
                const u32 s = (of(one[x0]) * (n - a) + of(one[x1]) * a) * (n - b) + (of(two[x0]) * (n - a) + of(two[x1]) * a) * b;
                p |= (s + n * n / 2) / (n * n) << c;
            }
        }
    return out;
}

Px composite(u32 mode, Px d, Px s) {
    const float da = d[3], sa = s[3];
    switch (mode) {
    default: return s + d * (1 - sa);
    case 1: return s * (1 - da) + d;
    case 2: return s * da;
    case 3: return d * sa;
    case 4: return s * (1 - da);
    case 5: return d * (1 - sa);
    case 6: return s * da + d * (1 - sa);
    case 7: return s * (1 - da) + d * sa;
    case 8: return s * (1 - da) + d * (1 - sa);
    case 9: return s + d;
    case 10: case 11: return s;
    case 12: {
        Px o = (1 - d) * s + d * (1 - sa);
        return o[3] = da, o;
    }
    }
}

// The modes of Direct2D, for one colour of what is behind and of what is in front; neither is multiplied by alpha.
float blended(u32 mode, float d, float s) {
    auto burn = [](float d, float s) { return d >= 1 ? 1 : s <= 0 ? 0 : std::max(1 - (1 - d) / s, 0.f); };
    auto dodge = [](float d, float s) { return d <= 0 ? 0 : s >= 1 ? 1 : std::min(d / (1 - s), 1.f); };
    auto hard = [](float d, float s) { return s <= .5f ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d); };
    switch (mode) {
    case 0: return s * d;
    case 1: return s + d - s * d;
    case 2: return std::min(s, d);
    case 3: return std::max(s, d);
    case 5: return burn(d, s);
    case 6: return std::max(s + d - 1, 0.f);
    case 9: return dodge(d, s);
    case 10: return std::min(s + d, 1.f);
    case 11: return hard(s, d);
    case 12: {
        const float g = d <= .25f ? ((16 * d - 12) * d + 4) * d : std::sqrt(d);
        return s <= .5f ? d - (1 - 2 * s) * d * (1 - d) : d + (2 * s - 1) * (g - d);
    }
    case 13: return hard(d, s);
    case 14: return s <= 0 ? 0 : s >= 1 ? 1 : s <= .5f ? burn(d, 2 * s) : dodge(d, 2 * s - 1);
    case 15: return std::clamp(d + 2 * s - 1, 0.f, 1.f);
    case 16: return s <= .5f ? std::min(d, 2 * s) : std::max(d, 2 * s - 1);
    case 17: return (s <= .5f ? burn(d, 2 * s) : dodge(d, 2 * s - 1)) >= .5f ? 1 : 0;
    case 18: return std::fabs(d - s);
    case 19: return d + s - 2 * d * s;
    case 24: return std::max(d - s, 0.f);
    case 25: return d <= 0 ? 0 : s <= 0 ? 1 : d / s;
    default: return s;
    }
}
float light(Px p) { return .3f * p[2] + .59f * p[1] + .11f * p[0]; }
Px as_light(Px p, float l) {
    p += l - light(p);
    const float is = light(p), low = std::min({p[0], p[1], p[2]}), high = std::max({p[0], p[1], p[2]});
    if (low < 0) p = is + (p - is) * (is / (is - low));
    if (high > 1) p = is + (p - is) * ((1 - is) / (high - is));
    return p;
}
float vivid(Px p) { return std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}); }
Px as_vivid(Px p, float s) {
    const float low = std::min({p[0], p[1], p[2]}), is = vivid(p);
    return is > 0 ? (p - low) * (s / is) : Px{};
}
// Effect brushes have two of them in their own way.
Px blend(u32 mode, Px d, Px s, bool brush = false) {
    const Px a = straight(d), b = straight(s);
    Px f{};
    switch (mode) {
    case 3: {  // there, that they are transparent counts twice
        if (!brush) {
            for (int i = 0; i < 3; ++i) f[i] = std::max(a[i], b[i]);
            break;
        }
        const Px x = s + d * (1 - s[3]), y = d + s * (1 - d[3]);
        for (int i = 0; i < 3; ++i) f[i] = std::max(x[i], y[i]);
        break;
    }
    case 7: f = light(a) <= light(b) ? a : b; break;
    case 8: f = light(a) >= light(b) ? a : b; break;
    case 20: f = as_light(as_vivid(b, vivid(a)), light(a)); break;
    case 21: f = as_light(as_vivid(a, vivid(b)), light(a)); break;
    case 22: f = as_light(b, light(a)); break;
    case 23: f = as_light(a, light(b)); break;
    default:
        for (int i = 0; i < 3; ++i) f[i] = blended(mode, a[i], b[i]);
        if (!brush) f = clamped(f);  // there, brighter than white
    }
    f[3] = 1;
    return s * (1 - d[3]) + d * (1 - s[3]) + f * (s[3] * d[3]);
}

// The noise of feTurbulence, as the reference code of SVG 1.1 has it.
struct Noise {
    i32 order[514];
    float way[4][514][2];
    explicit Noise(i32 seed) {
        i64 s = seed <= 0 ? -i64(seed % 2147483646) + 1 : seed;
        auto next = [&] {
            s = 16807 * (s % 127773) - 2836 * (s / 127773);
            return s = s <= 0 ? s + 2147483647 : s;
        };
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 256; ++i) {
                order[i] = i;
                float* v = way[c][i];
                for (int j = 0; j < 2; ++j) v[j] = float(next() % 512 - 256) / 256;
                const float n = std::hypot(v[0], v[1]);
                if (n > 0) v[0] /= n, v[1] /= n;
            }
        for (int i = 255; i; --i) std::swap(order[i], order[next() % 256]);
        for (int i = 0; i < 258; ++i) {
            order[256 + i] = order[i];
            for (auto& c : way) c[256 + i][0] = c[i][0], c[256 + i][1] = c[i][1];
        }
    }
    float at(int c, float x, float y) const {
        x += 4096, y += 4096;
        const i32 x0 = i32(x) & 255, y0 = i32(y) & 255, x1 = (x0 + 1) & 255, y1 = (y0 + 1) & 255;
        const float u = x - std::floor(x), v = y - std::floor(y), sx = u * u * (3 - 2 * u), sy = v * v * (3 - 2 * v);
        auto one = [&](i32 i, i32 j, float a, float b) {
            const float* g = way[c][order[order[i] + j]];
            return a * g[0] + b * g[1];
        };
        const float top = std::lerp(one(x0, y0, u, v), one(x1, y0, u - 1, v), sx);
        const float below = std::lerp(one(x0, y1, u, v - 1), one(x1, y1, u - 1, v - 1), sx);
        return std::lerp(top, below, sy);
    }
};

}  // namespace

bool Filter::is(u32 type) {
    switch (type) {
    case kAffine: case kArithmetic: case kBlend: case kBrightness: case kColours: case kComposite: case kBlur: case kHue: case kLinear:
    case kSaturation: case kShadow: case kTable: case kTurbulence: return true;
    default: return false;
    }
}

Rect Filter::bounds(std::span<const Rect> in, float x, float y) const {
    auto edge = [](float v) { return i32(std::floor(std::clamp(v, -1e6f, 1e6f) + .5f)); };
    Rect all;
    for (const Rect& r : in) {
        if (r.empty()) return {};  // without one of them there is nothing
        all = unite(all, r);
    }
    if (type == kAffine && !all.empty()) {
        float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
        for (int i = 0; i < 4; ++i) {
            const float u = float(i & 1 ? all.right : all.left) - x, v = float(i & 2 ? all.bottom : all.top) - y;
            const float X = u * n[0] + v * n[2] + n[4] + x, Y = u * n[1] + v * n[3] + n[5] + y;
            l = std::min(l, X), t = std::min(t, Y), r = std::max(r, X), b = std::max(b, Y);
        }
        return {edge(l), edge(t), edge(r), edge(b)};
    }
    if (type == kTurbulence) return intersect(all, {edge(x + n[0]), edge(y + n[1]), edge(x + n[0] + n[4]), edge(y + n[1] + n[5])});
    if ((type == kShadow || type == kBlur) && n[0] < 0) return {};
    if (type == kShadow || (type == kBlur && n[1] == 0)) {
        const float d = reach_of(n[0]), u = d * across, v = d * down;
        all = {edge(float(all.left) - u), edge(float(all.top) - v), i32(std::ceil(float(all.right) + u)), i32(std::ceil(float(all.bottom) + v))};
    }
    return all;
}

Image Filter::run(std::vector<Image>&& in, float x, float y, const Rect& within) const {
    std::vector<Rect> places;
    for (const Image& i : in) places.push_back(i.at);
    const Rect at = intersect(bounds(places, x, y), within);
    if (at.empty()) return {};
    switch (type) {
    case kBlur: return blur(in[0], n[0], n[0], n[1] != 0 ? Edges::kSame : Edges::kNothing, at);
    case kShadow: {
        const Px colour{n[3], n[2], n[1], 1};
        return each(blur(in[0], n[0], n[0], Edges::kNothing, at), [&](Px p) { return colour * (p[3] * n[4]); });
    }
    case kColours: return colours(std::move(in[0]), n.data(), n[20] == 2, n[21] != 0);
    case kSaturation: case kHue: {
        const float r = n[0] * 3.14159265f / 180, c = type == kHue ? std::cos(r) : n[0], s = type == kHue ? std::sin(r) : 0;
        return colours(std::move(in[0]), turned_colours(c, s).data(), false, false);
    }
    case kLinear: {
        float m[20]{};
        for (int i = 0; i < 4; ++i) m[i * 5] = n[i * 3 + 2] != 0 ? 1 : n[i * 3 + 1], m[16 + i] = n[i * 3 + 2] != 0 ? 0 : n[i * 3];
        return colours(std::move(in[0]), m, false, n[12] != 0);
    }
    case kBrightness:
        return each(std::move(in[0]), [&](Px p) {
            p = straight(p);
            for (int i = 0; i < 3; ++i) {
                const float far = n[0] - n[2];  // the line through the two points goes on behind them
                p[i] = std::clamp(far != 0 ? n[3] + (p[i] - n[2]) / far * (n[1] - n[3]) : p[i] < n[0] ? 0 : 1, 0.f, 1.f);
            }
            return multiplied(p);
        });
    case kTable:
        for (const auto& t : tables)
            if (t.size() < 2) return {};
        return each(std::move(in[0]), [&](Px p) {
            p = straight(p);
            for (int i = 0; i < 4; ++i) {
                const int c = i == 3 ? 3 : 2 - i;  // red is the third one
                const auto& t = tables[size_t(i)];
                if (n[size_t(i)] != 0) continue;
                const float v = std::clamp(p[c], 0.f, 1.f) * float(t.size() - 1);
                const size_t k = std::min(size_t(v), t.size() - 2);
                p[c] = std::lerp(t[k], t[k + 1], v - float(k));
            }
            return multiplied(n[4] != 0 ? clamped(p) : p);
        });
    case kComposite: case kBlend: {
        const u32 mode = u32(n[0]);
        if (type == kBlend && mode > 25) return {};
        Image out = std::move(in[0]);
        for (size_t i = 1; i < in.size(); ++i)
            out = both(out, in[i], [&](Px d, Px s) { return type == kBlend ? blend(mode, d, s) : composite(mode, d, s); });
        return out;
    }
    case kArithmetic:
        return both(in[0], in[1], [&](Px a, Px b) {
            const Px p = n[0] * a * b + n[1] * a + n[2] * b + n[3];
            return n[4] != 0 ? clamped(p) : p;
        });
    case kAffine: {
        Image out = Image::of(at);
        const Image& s = in[0];
        const float det = n[0] * n[3] - n[1] * n[2];
        if (!(std::fabs(det) > 1e-9f)) return {};
        for (i32 j = at.top; j < at.bottom; ++j)
            for (i32 i = at.left; i < at.right; ++i) {
                const float u = float(i) + .5f - x - n[4], v = float(j) + .5f - y - n[5];
                const float X = (u * n[3] - v * n[2]) / det + x, Y = (v * n[0] - u * n[1]) / det + y;
                if (X < float(s.at.left) || X >= float(s.at.right) || Y < float(s.at.top) || Y >= float(s.at.bottom)) continue;
                auto of = [&](i32 x, i32 y) {
                    return load(s.row(std::clamp(y, s.at.top, s.at.bottom - 1))[std::clamp(x, s.at.left, s.at.right - 1) - s.at.left]);
                };
                if (n[6] == 0) {
                    out.row(j)[i - at.left] = store(of(i32(std::floor(X)), i32(std::floor(Y))));
                    continue;
                }
                const float a = X - .5f, b = Y - .5f, fa = a - std::floor(a), fb = b - std::floor(b);
                const i32 k = i32(std::floor(a)), l = i32(std::floor(b));
                const Px one = of(k, l) * (1 - fa) + of(k + 1, l) * fa, two = of(k, l + 1) * (1 - fa) + of(k + 1, l + 1) * fa;
                out.row(j)[i - at.left] = store(one * (1 - fb) + two * fb);
            }
        return out;
    }
    case kTurbulence: {
        Image out = Image::of(at);
        const Noise noise{static_cast<i32>(n[7])};
        for (i32 j = at.top; j < at.bottom; ++j)
            for (i32 i = at.left; i < at.right; ++i) {
                Px p;
                for (int c = 0; c < 4; ++c) {
                    float u = (float(i) - x) * n[2], v = (float(j) - y) * n[3], sum = 0, by = 1;
                    for (i32 o = 0; o < std::min(i32(n[6]), 16); ++o, u *= 2, v *= 2, by *= 2) {
                        const float one = noise.at(c, u, v);
                        sum += (n[8] != 0 ? std::fabs(one) : one) / by;
                    }
                    p[c == 3 ? 3 : 2 - c] = n[8] != 0 ? sum : (sum + 1) / 2;
                }
                out.row(j)[i - at.left] = store(multiplied(clamped(p)));
            }
        return out;
    }
    }
    return {};
}

// ---- effect brushes -----------------------------------------------------------------------

namespace {

// The effects by how their identifiers of Direct2D begin, what they take, and their properties: a number, a whole one (also a truth),
// so many numbers; `b` is a truth of a byte, `-` no property.
struct Kind {
    u32 id;
    Effect::Type type;
    u32 takes;
    const char* properties;
};
constexpr Kind kKinds[] = {
    {0x61C23C20, Effect::kFlood, 0, "4"}, {0x811D79A4, Effect::kOpacity, 1, "1-"}, {0x5CB2D9CF, Effect::kSaturation, 1, "1"},
    {0x0F4458EC, Effect::kHue, 1, "1"}, {0x36DDE0EB, Effect::kGrayscale, 1, ""}, {0xE0C3784D, Effect::kInvert, 1, ""},
    {0xB56C8CFA, Effect::kExposure, 1, "1"}, {0xB648A78A, Effect::kContrast, 1, "1w"}, {0x3A1AF410, Effect::kSepia, 1, "1w"},
    {0x89176087, Effect::kTemperature, 1, "11"}, {0x36312B17, Effect::kTint, 1, "4w"}, {0x41251AB7, Effect::kLuminance, 1, ""},
    {0x409444C4, Effect::kGamma, 1, "111111111111bbbbw"}, {0xAD47C8FD, Effect::kLinear, 1, "11111111bbbbw"},
    {0x921F03D6, Effect::kColours, 1, "5ww"}, {0x12F575E8, Effect::kCrossFade, 2, "1"}, {0xC80ECFF0, Effect::kMask, 2, ""},
    {0xFC151437, Effect::kArithmetic, 2, "4w"}, {0x48FC9F51, Effect::kComposite, 1, "w"}, {0x81C5B77B, Effect::kBlend, 2, "w"},
    {0x1FEB6D69, Effect::kBlur, 1, "1ww"}, {0x6AA97485, Effect::kAffine, 1, "ww61"}, {0x2A2D49C0, Effect::kBorder, 1, "ww"},
};
u32 numbers_of(char property) { return property == '4' ? 4 : property == '5' ? 20 : property == '6' ? 6 : 1; }

// What red and blue are multiplied by, for temperatures from -1 to 1 by 1/4 (across) and tints from -1 to 1 by 1/2: as measured on
// Windows 11. In between, it is a straight line for their logarithms.
constexpr float kWarm[2][5][9] = {{{.684f, .792f, .920f, 1.071f, 1.253f, 1.335f, 1.429f, 1.533f, 1.650f},
                                   {.592f, .692f, .808f, .952f, 1.118f, 1.206f, 1.306f, 1.412f, 1.525f},
                                   {.504f, .596f, .708f, .840f, 1, 1.088f, 1.188f, 1.294f, 1.412f},
                                   {.428f, .512f, .616f, .740f, .888f, .980f, 1.082f, 1.194f, 1.312f},
                                   {.356f, .432f, .528f, .648f, .788f, .884f, .988f, 1.100f, 1.218f}},
                                  {{3.517f, 2.675f, 2.050f, 1.575f, 1.224f, 1.094f, .984f, .884f, .796f},
                                   {3.283f, 2.475f, 1.883f, 1.441f, 1.106f, .976f, .864f, .764f, .676f},
                                   {3.062f, 2.300f, 1.733f, 1.318f, 1, .872f, .756f, .656f, .564f},
                                   {2.862f, 2.138f, 1.600f, 1.200f, .904f, .772f, .660f, .556f, .460f},
                                   {2.688f, 1.992f, 1.476f, 1.100f, .816f, .684f, .568f, .464f, .368f}}};
Px warmth(float temperature, float tint) {
    const float x = (std::clamp(temperature, -1.f, 1.f) + 1) * 4, y = (std::clamp(tint, -1.f, 1.f) + 1) * 2;
    const int i = std::min(int(x), 7), j = std::min(int(y), 3);
    auto of = [&](const float (&t)[5][9]) {
        auto row = [&](int j) { return std::lerp(std::log(t[j][i]), std::log(t[j][i + 1]), x - float(i)); };
        return std::exp(std::lerp(row(j), row(j + 1), y - float(j)));
    };
    return {of(kWarm[1]), 1, of(kWarm[0]), 1};
}

// One effect for one pixel after the other.
struct Step {
    const Effect::Node& node;
    u32 in[2]{};  // which values it takes, and it has one itself
    std::vector<u32> more;
    u32 out = 0;
    std::optional<Matrix5x4> matrix;
    Px by{};

    explicit Step(const Effect::Node& of) : node(of) {
        const auto& n = of.n;
        switch (of.type) {
        case Effect::kSaturation: matrix.emplace(turned_colours(n[0], 0).data(), false); break;
        case Effect::kHue: {
            const float angle = n[0] * 3.14159265f / 180;
            matrix.emplace(turned_colours(std::cos(angle), std::sin(angle)).data(), false);
            break;
        }
        case Effect::kColours: matrix.emplace(n.data(), n[20] == 2); break;
        case Effect::kGrayscale: case Effect::kLuminance: {
            const bool alpha = of.type == Effect::kLuminance;
            const float r = .2126f, g = .7152f, b = .0722f;
            float m[20]{};
            for (int i = 0; i < 3; ++i) m[i] = r, m[4 + i] = g, m[8 + i] = b;
            m[15] = 1;
            if (alpha) {
                for (float& v : m) v = 0;
                m[3] = r, m[7] = g, m[11] = b;
            }
            matrix.emplace(m, false);
            break;
        }
        case Effect::kSepia: {
            const float k = n[0], is = 1 - k;
            const float m[20]{.393f * k + is, .349f * k, .272f * k, 0, .769f * k, .686f * k + is, .534f * k, 0,
                              .189f * k, .168f * k, .131f * k + is, 0, 0, 0, 0, 1};
            matrix.emplace(m, false);
            break;
        }
        case Effect::kLinear: {
            float m[20]{};
            for (size_t i = 0; i < 4; ++i) {
                const bool off = n[8 + i] != 0;
                m[i * 5] = off ? 1 : n[i * 2 + 1], m[16 + i] = off ? 0 : n[i * 2];
            }
            matrix.emplace(m, false);
            break;
        }
        case Effect::kTemperature: by = warmth(n[0], n[1]); break;
        case Effect::kTint: by = {n[2] * n[3], n[1] * n[3], n[0] * n[3], n[3]}; break;
        case Effect::kExposure: by = Px{1, 1, 1, 0} * std::exp2(n[0]) + Px{0, 0, 0, 1}; break;
        case Effect::kOpacity: by = Px{1, 1, 1, 1} * n[0]; break;
        case Effect::kFlood: by = multiplied(Px{n[2], n[1], n[0], n[3]}); break;
        default: break;
        }
    }
    Px of(const Px* values) const {
        const auto& n = node.n;
        const Px a = values[in[0]], b = values[in[1]];
        switch (node.type) {
        case Effect::kFlood: return by;
        case Effect::kOpacity: case Effect::kExposure: case Effect::kTemperature: return a * by;
        case Effect::kTint: return n[4] != 0 ? clamped(a * by) : a * by;
        case Effect::kInvert: {
            Px p = a[3] - a;
            return p[3] = a[3], p;
        }
        case Effect::kContrast: {
            Px p = straight(a);
            for (int i = 0; i < 3; ++i) {
                const float x = n[1] != 0 ? std::clamp(p[i], 0.f, 1.f) : p[i], in = std::clamp(x, 0.f, 1.f);
                p[i] = x + 1.5f * n[0] * (in < .5f ? in * (in - .5f) : (1 - in) * (in - .5f));
            }
            return multiplied(p);
        }
        case Effect::kGamma: {
            Px p = straight(a);
            for (int i = 0; i < 4; ++i) {
                const int c = i == 3 ? 3 : 2 - i;
                if (n[size_t(12 + i)] == 0) p[c] = n[size_t(i * 3)] * std::pow(std::max(p[c], 0.f), n[size_t(i * 3 + 1)]) + n[size_t(i * 3 + 2)];
            }
            p = multiplied(p);
            return n[16] != 0 ? clamped(p) : p;
        }
        case Effect::kCrossFade: return a * (1 - n[0]) + b * n[0];
        case Effect::kMask: return a * b[3];
        case Effect::kArithmetic: {
            const Px p = n[0] * a * b + n[1] * a + n[2] * b + n[3];
            return n[4] != 0 ? clamped(p) : p;
        }
        case Effect::kBlend: return blend(u32(n[0]), b, a, true);  // the other way round than DirectComposition's
        case Effect::kComposite: {
            Px d = a;
            for (const u32 s : more) d = composite(n[0] == 12 ? 8 : u32(n[0]), d, values[s]);  // here the last one is the one before
            return d;
        }
        default: {
            const Px p = (*matrix)(a);
            return (node.type == Effect::kColours && n[21] != 0) || (node.type == Effect::kLinear && n[12] != 0) ? clamped(p) : p;
        }
        }
    }
};

// A picture that goes on behind its edges or is moved: what is at a place between the pixels is a mixture of them.
Image sampled(const Effect::Node& node, const Image& s, const Rect& at, float across, float down) {
    Image out = Image::of(at);
    if (s.at.empty()) return out;
    const auto& n = node.n;
    const bool affine = node.type == Effect::kAffine;
    const float det = affine ? n[2] * n[5] - n[3] * n[4] : 1;
    if (!(std::fabs(det) > 1e-9f)) return out;
    auto go_on = [](i32 v, i32 from, i32 to, float mode) {
        const i32 size = to - from;
        if (mode == 0 || size <= 0) return std::clamp(v, from, to - 1);
        const i32 all = mode == 2 ? size * 2 : size, k = ((v - from) % all + all) % all;
        return from + (k < size ? k : all - 1 - k);
    };
    auto of = [&](i32 x, i32 y) {
        x = go_on(x, s.at.left, s.at.right, affine ? 0 : n[0]), y = go_on(y, s.at.top, s.at.bottom, affine ? 0 : n[1]);
        return s.row(y)[x - s.at.left];
    };
    for (i32 j = at.top; j < at.bottom; ++j)
        for (i32 i = at.left; i < at.right; ++i) {
            float x = (float(i) + .5f) / across, y = (float(j) + .5f) / down;
            if (affine) {
                const float u = x - n[6], v = y - n[7];
                x = (u * n[5] - v * n[4]) / det, y = (v * n[2] - u * n[3]) / det;
                if (!(x >= float(s.at.left) && x < float(s.at.right) && y >= float(s.at.top) && y < float(s.at.bottom))) continue;
            }
            x = std::clamp(x, -1e6f, 1e6f) - .5f, y = std::clamp(y, -1e6f, 1e6f) - .5f;
            const i32 k = i32(std::floor(x)), l = i32(std::floor(y));
            const float a = x - float(k), b = y - float(l);
            u32& p = out.row(j)[i - at.left];
            if (a == 0 && b == 0) {
                p = of(k, l);
                continue;
            }
            const Px one = load(of(k, l)) * (1 - a) + load(of(k + 1, l)) * a, two = load(of(k, l + 1)) * (1 - a) + load(of(k + 1, l + 1)) * a;
            p = store(one * (1 - b) + two * b);
        }
    return out;
}

}  // namespace

// The list: what is known of each source (5 bytes), the parts {nodes, where their pictures come from, 1: as one that is mixed}, the nodes
// {identifier, part, where their pictures come from, 2 bytes for each property, the properties}, and the named properties.
bool Effect::read(std::span<const u8> list) {
    size_t at = 0;
    bool good = true;
    auto bytes = [&](size_t n) {
        good = good && n <= list.size() - at;
        return good ? list.data() + std::exchange(at, at + n) : nullptr;
    };
    auto word = [&] {
        u32 v = 0;
        if (const u8* p = bytes(4)) std::memcpy(&v, p, 4);
        return v;
    };
    auto count = [&](size_t each) {  // of things that have so many bytes at least
        const u32 n = word();
        good = good && n <= (list.size() - at) / each;
        return good ? n : 0;
    };
    *this = {};
    sources = count(5), bytes(sources * 5);
    std::vector<u32> part_of;
    for (u32 i = 0, n = count(13); i < n && good; ++i) {
        auto& part = parts.emplace_back();
        for (u32 k = 0, m = count(4); k < m; ++k) part.push_back(word());
        bytes(size_t(count(8)) * 8), bytes(1);
        good = good && !part.empty();
    }
    for (u32 i = 0, n = count(24); i < n && good; ++i) {
        Node& node = nodes.emplace_back();
        const u32 id = word();
        bytes(12), part_of.push_back(word());
        const Kind* kind = std::find_if(std::begin(kKinds), std::end(kKinds), [&](auto& k) { return k.id == id; });
        if (!(good = good && kind != std::end(kKinds) && part_of[i] < parts.size())) return false;
        node.type = kind->type;
        for (u32 k = 0, m = count(8); k < m; ++k) {
            Ref& r = node.in.emplace_back();
            r.what = word(), r.which = word();
            // It is made of what was there before, and only one of its own part is a pixel of the same moment.
            good = good && (r.what == Ref::kNode ? r.which < i && part_of[r.which] == part_of[i] : r.what == Ref::kSource ? r.which < sources
                            : r.what == Ref::kPart && r.which < part_of[i]);
            good = good && !(r.what == Ref::kNode && kind->type >= kBlur);
        }
        good = good && (kind->type == kComposite ? !node.in.empty() : node.in.size() == kind->takes);
        for (const char* p = kind->properties; *p; ++p)
            if (*p != '-') bytes(2);
        for (const char* p = kind->properties; *p && good; ++p) {
            if (*p != '-') node.places.push_back(u32(node.n.size()));
            if (*p == 'b') {
                const u8* v = bytes(1);
                node.n.push_back(v && *v);
            } else if (*p == 'w' || *p == '-') {
                const u32 v = word();
                if (*p == 'w') node.n.push_back(float(static_cast<i32>(v)));
            } else {
                for (u32 k = numbers_of(*p); k--;) node.n.push_back(std::bit_cast<float>(word()));
            }
        }
    }
    for (u32 i = 0, n = count(16); i < n && good; ++i) {
        Named& name = names.emplace_back();
        name.node = word(), name.property = word(), name.type = word(), name.how = word();
        good = good && name.node < nodes.size() && name.property < nodes[name.node].places.size();
    }
    for (u32 i = 0; i < parts.size() && good; ++i)
        for (size_t j = 0; j < parts[i].size() && good; ++j) {
            const u32 k = parts[i][j];
            good = k < nodes.size() && part_of[k] == i && (nodes[k].type != kBlur || parts[i].size() == 1) && (!j || parts[i][j - 1] < k);
        }
    for (u32 i = 0; i < nodes.size() && good; ++i) good = std::binary_search(parts[part_of[i]].begin(), parts[part_of[i]].end(), i);
    for (auto& p : parts) good = good && !p.empty();
    for (auto& node : nodes)
        for (float& v : node.n)
            if (!std::isfinite(v)) v = 0;
    return good && !parts.empty();
}

void Effect::set(u32 name, std::span<const float> value) {
    if (name >= names.size() || value.empty()) return;
    const Named& to = names[name];
    Node& node = nodes[to.node];
    const size_t first = node.places[to.property];
    const size_t room = (to.property + 1 < node.places.size() ? node.places[to.property + 1] : node.n.size()) - first;
    auto put = [&](size_t i, float v) {
        if (i < room) node.n[first + i] = std::isfinite(v) ? v : 0;
    };
    switch (to.how) {  // GRAPHICS_EFFECT_PROPERTY_MAPPING
    case 2: case 3: case 4: case 5: put(to.how - 2, value[0]); break;
    case 6:
        for (size_t i = 0; i < 4 && value.size() >= 4; ++i) put(i, i < 2 ? value[i] : value[i - 2] + value[i]);
        break;
    case 7: put(0, value[0] * 180 / 3.14159265f); break;
    case 9:
        for (size_t i = 0; i < std::min(value.size(), size_t(3)); ++i) put(i, value[i]);
        break;
    default:
        for (size_t i = 0; i < value.size(); ++i) put(i, value[i]);
    }
}

float Effect::reach() const {
    float all = 0;
    for (const Node& n : nodes)
        if (n.type == kBlur) all += reach_of(n.n[0]) + 1;
    return all;
}
bool Effect::whole(u32 source) const {
    return std::any_of(nodes.begin(), nodes.end(), [&](const Node& n) {
        return (n.type == kAffine || n.type == kBorder) && n.in[0] == Ref{Ref::kSource, source};
    });
}

Image blurred(const Image& in, float deviation, const Rect& at) { return blur(in, deviation, deviation, Edges::kMirrored, at); }

Image Effect::run(const std::vector<Image>& from, const Rect& at, float across, float down) const {
    std::vector<Image> made;
    if (from.size() != sources) return {};
    made.reserve(parts.size());
    for (const auto& part : parts) {
        auto picture = [&](const Ref& r) -> const Image& { return r.what == Ref::kSource ? from[r.which] : made[r.which]; };
        if (const Node& one = nodes[part[0]]; one.type == kBlur) {
            const Image& of = picture(one.in[0]);
            // Windows takes a smaller picture already for small ones, which comes to be a little wider.
            auto wide = [](float d) { return d > 1.75f && d < 3.75f ? d * 1.05f : d; };
            Image now = blur(of, wide(one.n[0] * across), wide(one.n[0] * down), Edges::kMirrored, intersect(at, of.at));
            made.push_back(std::move(now));
            continue;
        }
        // First what stays the same for all pixels and the pictures there are, each with the place of its value.
        std::vector<Px> values(1);  // the first one is for those that take none
        std::vector<Step> steps;
        std::vector<std::pair<Ref, u32>> known;
        std::vector<std::pair<const Image*, u32>> pictures;
        std::vector<Image> own;
        std::vector<bool> fixed(1, true);
        own.reserve(part.size());
        auto place = [&](const Ref& r) {
            for (auto& [k, i] : known)
                if (k == r) return i;
            pictures.emplace_back(&picture(r), u32(values.size()));
            values.push_back({}), fixed.push_back(false);
            return known.emplace_back(r, u32(values.size() - 1)).second;
        };
        for (const u32 i : part) {
            const Node& node = nodes[i];
            if (node.type == kAffine || node.type == kBorder) {
                const bool source = node.in[0].what == Ref::kSource;  // as large as the brush has it
                own.push_back(sampled(node, picture(node.in[0]), at, source ? across : 1, source ? down : 1));
                pictures.emplace_back(&own.back(), u32(values.size()));
                values.push_back({}), fixed.push_back(false);
            } else {
                Step s(node);
                bool still = true;
                for (size_t k = 0; k < node.in.size(); ++k) {
                    const u32 v = place(node.in[k]);
                    still = still && fixed[v];
                    if (k < 2) s.in[k] = v;
                    if (k) s.more.push_back(v);
                }
                s.out = u32(values.size());
                values.push_back(still ? s.of(values.data()) : Px{}), fixed.push_back(still);
                if (!still) steps.push_back(std::move(s));
            }
            known.emplace_back(Ref{Ref::kNode, i}, u32(values.size() - 1));
        }
        const u32 result = u32(values.size() - 1);
        Rect there = at;
        for (auto& [image, _] : pictures) there = intersect(there, image->at);
        Image& out = made.emplace_back(Image::of(there));
        // The same pixels come again and again.
        struct Seen {
            u32 px[4], out;
            bool is;
        };
        std::vector<Seen> seen(pictures.size() <= 4 ? 4096 : 0);
        for (i32 y = there.top; y < there.bottom; ++y)
            for (i32 x = there.left; x < there.right; ++x) {
                Seen now{};
                u32 mixed = 0;
                for (size_t i = 0; i < pictures.size(); ++i) {
                    const auto& [image, to] = pictures[i];
                    const u32 p = image->row(y)[x - image->at.left];
                    if (i < 4) now.px[i] = p;
                    if (seen.empty()) values[to] = load(p);
                    mixed = (mixed ^ p) * 0x9E3779B1;
                }
                Seen* const before = seen.empty() ? nullptr : &seen[mixed >> 20];
                u32& to = out.row(y)[x - there.left];
                if (before && before->is && std::equal(now.px, now.px + 4, before->px)) {
                    to = before->out;
                    continue;
                }
                for (size_t i = 0; before && i < pictures.size(); ++i) values[pictures[i].second] = load(now.px[i]);
                for (const Step& s : steps) values[s.out] = s.of(values.data());
                to = store(values[result]);
                if (before) now.out = to, now.is = true, *before = now;
            }
    }
    return made.empty() ? Image{} : std::move(made.back());
}

}  // namespace pn::win32k
