// What DWM draws behind a window itself (DWMWA_SYSTEMBACKDROP_TYPE), as measured on Windows 11. The brushes that programs have for the
// same are in dcomp.cpp. All of this is done under the lock of the windows, so the pictures are small: a blur needs no more.
#include <algorithm>

#include "backdrop.hpp"
#include "gdi.hpp"
#include "window.hpp"

namespace pn::win32k {

bool Wallpaper::look() {
    const Display& d = display();
    const i32 w = d.w, h = d.h;
    if (!d.background || u64(w) * u64(h) * 4 > d.background_size) return false;
    Image now = Image::of({0, 0, (w + kCoarse - 1) / kCoarse, (h + kCoarse - 1) / kCoarse});
    const u32* const from = gp<u32>(d.background);
    // A few pixels tell enough of it.
    for (i32 y = 0; y < now.at.bottom; ++y)
        for (i32 x = 0; x < now.at.right; ++x) {
            u32 n = 0, sum[3]{};
            for (i32 j = y * kCoarse + 2; j < std::min((y + 1) * kCoarse, h); j += 4)
                for (i32 i = x * kCoarse + 2; i < std::min((x + 1) * kCoarse, w); i += 4, ++n)
                    for (i32 c = 0; c < 3; ++c) sum[c] += from[size_t(j) * size_t(w) + size_t(i)] >> c * 8 & 0xFF;
            u32& p = now.row(y)[x] = 0xFF000000;
            for (i32 c = 0; n && c < 3; ++c) p |= (sum[c] + n / 2) / n << c * 8;
        }
    if (std::memcmp(&now.at, &raw.at, sizeof now.at) == 0 && now.px == raw.px) return false;
    raw = std::move(now), soft = std::make_shared<const Image>(blurred(raw, 120.f / kCoarse, raw.at));
    return true;
}
u32 Wallpaper::at(const Image& soft, i32 x, i32 y) {
    const i32 u = std::max(x * 2 + 1 - kCoarse, 0), v = std::max(y * 2 + 1 - kCoarse, 0);  // in halves of its pixels
    const i32 x0 = std::min(u / (2 * kCoarse), soft.at.right - 1), y0 = std::min(v / (2 * kCoarse), soft.at.bottom - 1);
    const i32 x1 = std::min(x0 + 1, soft.at.right - 1), y1 = std::min(y0 + 1, soft.at.bottom - 1);
    const u32 a = u32(u % (2 * kCoarse)), b = u32(v % (2 * kCoarse)), n = 2 * kCoarse;
    const u32 *one = soft.row(y0), *two = soft.row(y1);
    u32 p = 0xFF000000;
    for (u32 c = 0; c < 24; c += 8) {
        auto of = [&](u32 q) { return q >> c & 0xFF; };
        p |= ((of(one[x0]) * (n - a) + of(one[x1]) * a) * (n - b) + (of(two[x0]) * (n - a) + of(two[x1]) * a) * b + n * n / 2) / (n * n) << c;
    }
    return p;
}

namespace {

enum : i32 { kMica = 2, kAcrylic = 3, kMicaAlt = 4 };

// What is behind it keeps its hue and gets this lightness, as far as `light` says; then the same grey is mixed in, as far as `tint` says.
struct Look {
    u32 alone;  // the colour instead of it
    float grey, light, tint;
};
Look look_of(i32 type, bool dark) {
    if (type == kAcrylic) return dark ? Look{0x545454, 0x54, .64f, 0} : Look{0xD3D3D3, 0xD3, .64f, 0};
    if (type == kMicaAlt) return dark ? Look{0x202020, 0x0A, 1, 0} : Look{0xE8E8E8, 0xDA, 1, .5f};
    return dark ? Look{0x202020, 0x20, 1, .8f} : Look{0xF3F3F3, 0xF3, 1, .5f};
}
u32 seen_as(u32 px, const Look& k) {
    const float from[3]{float(px >> 16 & 0xFF), float(px >> 8 & 0xFF), float(px & 0xFF)};
    const float move = k.grey - (.3f * from[0] + .59f * from[1] + .11f * from[2]);
    const float least = std::min({from[0], from[1], from[2]}) + move, most = std::max({from[0], from[1], from[2]}) + move;
    // Too dark or too light for a colour: nearer to the grey, and the hue stays.
    float part = 1;
    if (least < 0) part = std::min(part, k.grey / (k.grey - least));
    if (most > 255) part = std::min(part, (255 - k.grey) / (most - k.grey));
    u32 out = 0;
    for (const float c : from) {
        const float lit = c + (k.grey + (c + move - k.grey) * part - c) * k.light;
        out = out << 8 | u32(std::clamp(lit + (k.grey - lit) * k.tint, 0.f, 255.f) + .5f);
    }
    return out;
}

// A small picture as large as it is meant to be: one pixel of it is a square of `step`, and x, y is where its first one would be.
void enlarge(const Image& small, i32 step, i32 x, i32 y, const Rect& r, u32* out, i32 wide) {
    const u32 n = u32(2 * step), half = n * n / 2, shift = u32(__builtin_ctz(n * n));
    auto place = [&](i32 at, i32 from, i32 last, i32& one, i32& two) {  // in halves of its pixels
        const i32 u = std::max(2 * (at - from) + 1 - step, 0);
        one = std::min(u / i32(n), last), two = std::min(one + 1, last);
        return u32(u % i32(n));
    };
    const Rect& in = small.at;
    struct Three { u32 c[3]; };
    std::vector<Three> line(size_t(in.width()));
    struct Across { i32 one, two; u32 a; };
    std::vector<Across> across(size_t(r.width()));
    for (i32 i = 0; i < r.width(); ++i) {
        Across& o = across[size_t(i)];
        o.a = place(r.left + i, x + in.left * step, in.width() - 1, o.one, o.two);
    }
    for (i32 j = r.top; j < r.bottom; ++j) {
        i32 up, down;
        const u32 b = place(j, y + in.top * step, in.height() - 1, up, down);
        const u32 *one = small.row(in.top + up), *two = small.row(in.top + down);
        for (size_t i = across.front().one; i <= size_t(across.back().two); ++i)
            for (u32 c = 0; c < 3; ++c) line[i].c[c] = (one[i] >> c * 8 & 0xFF) * (n - b) + (two[i] >> c * 8 & 0xFF) * b;
        u32* const to = out + size_t(j) * size_t(wide) + r.left;
        for (i32 i = 0; i < r.width(); ++i) {
            const Across& o = across[size_t(i)];
            const Three &p = line[size_t(o.one)], &q = line[size_t(o.two)];
            u32 px = 0;
            for (u32 c = 0; c < 3; ++c) px |= (p.c[c] * (n - o.a) + q.c[c] * o.a + half) >> shift << c * 8;
            to[i] = px;
        }
    }
}

struct Micas {
    Wallpaper wall;
    Image made[2][2];  // the other one, dark
    const Image& of(bool alt, bool dark) {
        Image& m = made[alt][dark];
        if (m.px.empty() && wall.soft) {
            m = *wall.soft;
            const Look k = look_of(alt ? kMicaAlt : kMica, dark);
            for (u32& p : m.px) p = seen_as(p, k);
        }
        return m;
    }
    bool look() {
        if (!wall.look()) return false;
        for (auto& two : made) for (Image& m : two) m = {};
        return true;
    }
};
Micas& micas() {
    static auto& m = *new Micas;
    return m;
}

// What is below the window, blurred: one pixel for a square of 4, counted from the window's corner so that they stay where they are.
constexpr i32 kStep = 4;
constexpr float kDeviation = 30;
Image soft_below(const Window* w, const Rect& r, const Look& k, const Rect& screen, BelowWindow& below, std::vector<Pixels>& spare, size_t depth) {
    const Rect all = w->rect();
    auto down = [](i32 v) { return v >= 0 ? v / kStep : -((-v + kStep - 1) / kStep); };
    const Rect near = intersect(intersect(all, screen), {r.left - kBlurReach, r.top - kBlurReach, r.right + kBlurReach, r.bottom + kBlurReach});
    if (near.empty()) return {};
    const size_t count = size_t(screen.right) * size_t(screen.bottom);
    if (spare.size() <= depth) spare.resize(depth + 1);
    static std::vector<size_t> sizes;
    sizes.resize(std::max(sizes.size(), spare.size()));
    if (sizes[depth] < count) spare[depth] = Pixels(count), sizes[depth] = count;  // most of it is never used
    u32* const pixels = spare[depth].data();
    below.draw(near, pixels);
    auto squares = [&](const Rect& q) {
        return Rect{down(q.left - all.left), down(q.top - all.top), down(q.right - all.left + kStep - 1), down(q.bottom - all.top + kStep - 1)};
    };
    Image coarse = Image::of(squares(near));
    for (i32 y = coarse.at.top; y < coarse.at.bottom; ++y)
        for (i32 x = coarse.at.left; x < coarse.at.right; ++x) {
            const Rect s = intersect(near, {all.left + x * kStep, all.top + y * kStep, all.left + (x + 1) * kStep, all.top + (y + 1) * kStep});
            u32 sum[3]{};
            for (i32 j = s.top; j < s.bottom; ++j)
                for (i32 i = s.left; i < s.right; ++i) {
                    const u32 p = pixels[size_t(j) * size_t(screen.right) + size_t(i)];
                    for (u32 c = 0; c < 3; ++c) sum[c] += p >> c * 8 & 0xFF;
                }
            const u32 n = std::max(u32(s.width() * s.height()), 1u);
            u32& o = coarse.row(y)[x - coarse.at.left] = 0xFF000000;
            for (u32 c = 0; c < 3; ++c) o |= (sum[c] + n / 2) / n << c * 8;
        }
    Rect want = squares(intersect(r, near));
    --want.left, --want.top, ++want.right, ++want.bottom;  // what lies between two of them
    Image soft = blurred(coarse, kDeviation / kStep, intersect(want, coarse.at));
    for (u32& p : soft.px) p = seen_as(p, k);
    return soft;
}

}  // namespace

bool has_backdrop(const Window* w) { return w->backdrop >= kMica && w->backdrop <= kMicaAlt && w->top_level(); }
bool shows_backdrop(const Window* w) {
    // One without a frame of its own never counts as the active one.
    const u32 s = w->style();
    return has_backdrop(w) && !display().flat && w->nc_active && ((s & WS_CAPTION) == WS_CAPTION || (s & WS_THICKFRAME));
}
bool shows_below(const Window* w) { return w->backdrop == kAcrylic && shows_backdrop(w); }
// In a program, under the lock of the windows: who draws the screen has no registry.
void look_at_transparency() {
    if (const bool flat = !transparency_effects(); flat != display().flat) display().flat = flat, damage(Rect{0, 0, screen_w(), screen_h()});
}
bool mica_changed() { return micas().look(); }

void draw_backdrop(const Window* w, const Rect& r0, u32* out, i32 wide, const Rect& screen, BelowWindow& below) {
    const Rect r = intersect(r0, screen);
    if (r.empty()) return;
    const Look k = look_of(w->backdrop, w->dark);
    if (shows_backdrop(w)) {
        if (w->backdrop != kAcrylic) {
            if (micas().wall.raw.px.empty()) micas().look();
            if (const Image& m = micas().of(w->backdrop == kMicaAlt, w->dark); !m.px.empty()) return enlarge(m, Wallpaper::kCoarse, 0, 0, r, out, wide);
        } else {
            static auto& spare = *new std::vector<Pixels>;
            static size_t depth = 0;
            if (depth < 3) {
                ++depth;
                const Image soft = soft_below(w, r, k, screen, below, spare, depth - 1);
                --depth;
                if (!soft.px.empty()) return enlarge(soft, kStep, w->rect().left, w->rect().top, intersect(r, w->rect()), out, wide);
            }
        }
    }
    for (i32 y = r.top; y < r.bottom; ++y) std::fill_n(out + size_t(y) * size_t(wide) + r.left, r.width(), k.alone);
}

}  // namespace pn::win32k
