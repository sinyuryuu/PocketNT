#include "filter.hpp"

#include <bit>
#include <cmath>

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
Image colours(Image&& in, const float* m, bool as_they_are, bool clamp) {
    Px by[5];
    for (int i = 0; i < 5; ++i) by[i] = {m[i * 4 + 2], m[i * 4 + 1], m[i * 4], m[i * 4 + 3]};
    return each(std::move(in), [&](Px p) {
        if (!as_they_are) p = straight(p);
        p = by[0] * p[2] + by[1] * p[1] + by[2] * p[0] + by[3] * p[3] + by[4];
        if (clamp) p = clamped(p);
        return as_they_are ? p : multiplied(p);
    });
}

float reach_of(float deviation) { return std::ceil(std::clamp(deviation, 0.f, 250.f) * 3); }

// Gaussian: across and down by themselves. Wide ones are made of a smaller picture.
Image blur(const Image& in, float deviation, bool hard, const Rect& at) {
    if (!(deviation > 0) || in.px.empty()) return in;
    deviation = std::min(deviation, 250.f);
    const i32 reach = i32(reach_of(deviation));
    i32 by = 1;
    while (deviation / float(by) > 8) by *= 2;
    const i32 edge = (reach + by) / by * by;  // so much around the picture, and the small one's pixels begin with it
    const Rect big{in.at.left - edge, in.at.top - edge, in.at.right + edge, in.at.bottom + edge};
    const i32 w = (big.width() + by - 1) / by, h = (big.height() + by - 1) / by;
    std::vector<u32> px(size_t(w) * size_t(h)), other(px.size());
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            u32 sum[4]{};
            for (i32 j = 0; j < by; ++j)
                for (i32 i = 0; i < by; ++i) {
                    i32 u = big.left + x * by + i, v = big.top + y * by + j;
                    if (hard) u = std::clamp(u, in.at.left, in.at.right - 1), v = std::clamp(v, in.at.top, in.at.bottom - 1);
                    else if (u < in.at.left || u >= in.at.right || v < in.at.top || v >= in.at.bottom) continue;
                    const u32 p = in.row(v)[u - in.at.left];
                    for (int c = 0; c < 4; ++c) sum[c] += p >> c * 8 & 0xFF;
                }
            const u32 n = u32(by * by);
            for (int c = 0; c < 4; ++c) px[size_t(y) * size_t(w) + size_t(x)] |= (sum[c] + n / 2) / n << c * 8;
        }
    // To make it small, and large again, spreads it a little, too.
    const float d = by == 1 ? deviation : std::sqrt(deviation * deviation / float(by * by) - .25f);
    const i32 r = i32(std::ceil(d * 3));
    std::vector<float> share(size_t(r) + 1);
    float all = 0;
    for (i32 i = 0; i <= r; ++i) all += (share[size_t(i)] = std::exp(-float(i * i) / (2 * d * d))) * (i ? 2.f : 1.f);
    std::vector<u32> k;
    for (const float s : share) k.push_back(u32(std::lround(s / all * 65536)));
    std::vector<u32> sum(size_t(std::max(w, h)) * 4);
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
    pass(px, other, w, h), turned(other, px, w, h), pass(px, other, h, w), turned(other, px, h, w);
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
    case 25: return d <= 0 ? 0 : s <= 0 ? 1 : std::min(d / s, 1.f);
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
Px blend(u32 mode, Px d, Px s) {
    const Px a = straight(d), b = straight(s);
    Px f{};
    switch (mode) {
    case 7: f = light(a) <= light(b) ? a : b; break;
    case 8: f = light(a) >= light(b) ? a : b; break;
    case 20: f = as_light(as_vivid(b, vivid(a)), light(a)); break;
    case 21: f = as_light(as_vivid(a, vivid(b)), light(a)); break;
    case 22: f = as_light(b, light(a)); break;
    case 23: f = as_light(a, light(b)); break;
    default:
        for (int i = 0; i < 3; ++i) f[i] = blended(mode, a[i], b[i]);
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
    case kBlur: return blur(in[0], n[0], n[1] != 0, at);
    case kShadow: {
        const Px colour{n[3], n[2], n[1], 1};
        return each(blur(in[0], n[0], false, at), [&](Px p) { return colour * (p[3] * n[4]); });
    }
    case kColours: return colours(std::move(in[0]), n.data(), n[20] == 2, n[21] != 0);
    case kSaturation: case kHue: {
        const float r = n[0] * 3.14159265f / 180, c = type == kHue ? std::cos(r) : n[0], s = type == kHue ? std::sin(r) : 0;
        const float m[20]{.213f + c * .787f - s * .213f, .213f - c * .213f + s * .143f, .213f - c * .213f - s * .787f, 0,
                          .715f - c * .715f - s * .715f, .715f + c * .285f + s * .140f, .715f - c * .715f + s * .715f, 0,
                          .072f - c * .072f + s * .928f, .072f - c * .072f - s * .283f, .072f + c * .928f + s * .072f, 0, 0, 0, 0, 1};
        return colours(std::move(in[0]), m, false, false);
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

}  // namespace pn::win32k
