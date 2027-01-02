// DirectComposition's kernel half: surfaces that swap chains present to, and channels, through which
// dcomp.dll describes a tree of visuals. No DWM draws that tree here. The process that made it
// does, into an overlay of its window that the session host puts on top of the window's surface.
#include "dcomp.hpp"

#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "../boot.hpp"
#include "../image.hpp"
#include "../log.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"
#include "blend.hpp"
#include "draw.hpp"
#include "dxgk.hpp"
#include "filter.hpp"
#include "gpu.hpp"
#include "internal.hpp"
#include "win32k.hpp"
#include "window.hpp"

namespace pn::win32k {

namespace {

// Resource types and property numbers, as dcomp.dll of Windows 11 24H2 (26100.4349) sends them.
enum : u32 {
    kAnimation = 2, kSurfaceRef = 41, kEffectGroup = 57, kRectangleClip = 126, kRotate = 135, kScale = 139,
    kSection = 156, kTranslate = 176, kVisual = 182,
    // Of Windows.UI.Composition, 26H2 only: the number there and 2000.
    kColourBrush = 2022, kBrushTransform = 2029, kTransform = 2030, kFormula = 2058, kTracker = 2088, kBinding = 2089, kMaskBrush = 2105, kNineGrid = 2111, kProperties = 2122,
    kSprite = 2164, kSurfaceBrush = 2167, kBackdropBrush = 2009, kWallpaperBrush = 2015, kHostBrush = 2187, kEffectList = 2028, kEffectBrush = 2055,
    // Transforms and groups of them. Those of three dimensions are effects.
    kMatrix = 2107, kSkew = 2159, kGroup = 2173, kMatrix3 = 2108, kTurn3 = 2135, kScale3 = 2139, kGroup3 = 2172, kMove3 = 2175,
};
// 26H2 has other numbers for some of the types, and the same for properties and commands.
u32 known_type(u32 t) {
    if (g_config.build < 26300 || t == kAnimation || t == kSurfaceRef) return t;
    switch (t) {
    case 56: return kEffectGroup;
    case 125: return kRectangleClip;
    case 134: return kRotate;
    case 138: return kScale;
    case 155: return kSection;
    case 174: return kTranslate;
    case 180: return kVisual;
    default: return t + 2000;
    }
}
// A resource that has a mark (command 19) is told of when it is gone: once it is deleted and nothing uses it any more. These
// types the mark itself gives up, and what is left of them then is the number. As 26H2 numbers them.
bool given_up_by_mark(u32 t) {
    if (g_config.build < 26300) t -= t > 174 ? 2 : t > 56 ? 1 : 0;
    switch (t) {
    case 1: case 6: case 14: case 16: case 24: case 31: case 61: case 62: case 81: case 99: case 116: case 136: case 153: case 169: case 176: return true;
    default: return false;
    }
}
namespace vis { enum : u32 {
    OffsetX = 1, OffsetY = 2, Transform = 4, Effect = 6, Clip = 7, Interpolation = 8, Border = 9, Mode = 10,
    Content = 11, Matrix = 12, ClipRect = 13, OpacityMode = 14, Opacity = 26,
    FromBehind = 20,  // 0: it is seen, 1: it is not, -1: as the parent
    Unhit = 37 /* the mouse goes to what is behind it */, Visible = 38, Root = 52,
    // Vectors of Windows.UI.Composition. The shares are of the parent's size, and the others come on top of them.
    Offset = 28, Size = 29, OffsetShare = 30, SizeShare = 31 }; }
// The anchor is a share of the visual's size; the scale and the angle are around the centre.
namespace turn { enum : u32 { Anchor = 1, Centre = 2, Orientation = 4, Angle = 5, Axis = 7, Scale = 8, Matrix = 9 }; }
// Insets are from the edges of what is clipped: four floats, and each by itself where an edge has its place.
// The two radii of each corner begin at the one of the top left; top right, bottom left and bottom right follow.
namespace clip { enum : u32 { Left = 5, Top = 6, Right = 7, Bottom = 8, Radii = 9, Insets = 17, IsInset = 21 }; }
// A matrix is a buffer, 2x3 or 4x4, and its elements from 1 on are numbers that take the place of what is in there.
namespace matrix { enum : u32 { Buffer = 7, Buffer3 = 17 }; }
namespace effect { enum : u32 { Opacity = 1, Transform = 3 }; }
// What a filter takes: for each one that it is another filter or a texture, how many there are, and the part of the texture. Without
// either it is what the visual shows.
namespace input { enum : u32 { Of = 0x40000000, There = 0x80000000, Part = 0xC0000000 }; }
// The type of a filter as 26H2 numbers it, or 0.
u32 filter_type(u32 type) { return type > 2000 && Filter::is(type - 2000) ? type - 2000 : 0; }
// The buffer of a filter that has one of its numbers in it, which can be set by itself, too: or 0.
u32 element_of(u32 type, u32 k) {
    switch (type) {
    case Filter::kAffine: return k >= 8 && k < 14 ? 6 : 0;
    case Filter::kArithmetic: return k >= 6 && k < 10 ? 4 : 0;
    case Filter::kBrightness: return k >= 6 && k < 10 ? 4 + (k - 6) / 2 : 0;
    case Filter::kColours: return k >= 7 && k < 27 ? 4 : 0;
    case Filter::kShadow: return k >= 6 && k < 10 ? 5 : 0;
    default: return 0;
    }
}
// What a sprite is painted with, and for a brush made of a surface: where in the surface its picture is, in whole numbers (2 is the
// part of it that has changed). It is shown as large as it is, or as the sprite: exactly, inside of it or around it; what is left
// over is shared out by the two alignments.
namespace sprite { enum : u32 { Brush = 52 }; }
namespace brush { enum : u32 { Surface = 0, Part = 1, AlignX = 3, AlignY = 4, Stretch = 5, Transform = 7 }; }
enum : i64 { kNone, kFill, kUniform, kUniformToFill };
constexpr i64 kInvert = 1;  // a visual's mode
namespace colour { enum : u32 { Rgba = 0 }; }
// An effect brush has a list of effects (filter.hpp) in a section, the values of the properties that have a name, and its pictures.
namespace list { enum : u32 { Section = 0, Offset = 1, Size = 2 }; }
namespace effects { enum : u32 { List = 0, Values = 1, Source = 0x80000000 }; }
namespace nine { enum : u32 { Bottom = 0, BottomScale = 1, Hollow = 2, Left = 3, LeftScale = 4, Right = 5, RightScale = 6, Source = 7, Top = 8, TopScale = 9 }; }
// A drawn surface (type 116 of 26H2): its textures, and where in a section the geometry is.
namespace drawn { enum : u32 { Textures = 0, Section = 2, Offset = 3, Size = 4 }; }
// A formula gives a property of another resource its value, or a part of it ("Offset.X"), from the time it runs until it stops.
namespace formula { enum : u32 {
    Type = 0, Runs = 1, Target = 2, Property = 3, Part = 5, Stops = 6, Section = 10, Offset = 11, Size = 12, Sources = 13, Inputs = 14 }; }
// A tracker goes to X and Y, or that much further, within its limits if it is not free of them. Or it takes a scale, and a point of
// what it shows stays where it is. The limits are vectors, but come as numbers, at the places after theirs.
namespace tracker { enum : u32 {
    Position = 1, Scale = 2, X = 8, Free = 10, ByX = 14, ByFree = 16, Least = 23, Most = 26, Smallest = 29, Largest = 30, Zoom = 31,
    Zoomed = 32, ZoomX = 35, Rounds = 60 }; }
namespace anim { enum : u32 { Section = 0, Offset = 1, Size = 2 }; }

struct Surface : pn::Object {
    static constexpr char kKind[] = "composition surface";
    Surface() : pn::Object(pn::ObjType::Other) { kind = kKind; }
    std::mutex mu;
    std::shared_ptr<Frame> frame;
    std::shared_ptr<dxgk::Object> coverage;  // alpha-only: not a four-byte color frame
    std::shared_ptr<Semaphore> slot;  // of the swap chain, see frame_slot_of
    const u64 id = [] {
        static std::atomic<u64> last{0};
        return ++last;
    }();
    u64 count = 0;
    static inline std::atomic<int> textured{0};  // those with a texture that the program draws on
    ~Surface() { set(nullptr); }
    void bind_coverage(std::shared_ptr<dxgk::Object> a) {  // mu held
        if (coverage == a) return;
        if (coverage) --coverage->coverage_bindings;
        if (a) ++a->coverage_bindings;
        coverage = std::move(a);
    }
    // changed: where it is not like the one before.
    void set(std::shared_ptr<Frame> f, const Rect& changed = {}, std::shared_ptr<dxgk::Object> a = {}) {
        std::lock_guard lk(mu);
        bind_coverage(std::move(a));
        textured += int(f && f->live) - int(frame && frame->live);
        if (f && !f->live) {
            const bool like = frame && frame->surface == id && frame->width == f->width && frame->height == f->height;
            f->surface = id;
            f->serial = ++count;
            for (size_t i = 0; i < std::size(f->recent); ++i)
                f->recent[i] = !like ? Rect{0, 0, f->width, f->height} : i ? unite(changed, frame->recent[i - 1]) : changed;
        }
        frame = std::move(f);
    }
    std::shared_ptr<Frame> get() {
        std::lock_guard lk(mu);
        return frame;
    }
};
struct Target : pn::Object {
    static constexpr char kKind[] = "composition target";
    Target() : pn::Object(pn::ObjType::Other) { kind = kKind; }
    u64 hwnd = 0;
};

// What a program made in a channel: a visual, a transform, a surface... Its properties are numbered.
// The marks of the resources that are gone, for the program to fetch.
struct Gone {
    std::mutex mu;  // with it held, nothing else is locked
    std::deque<u64> marks;
    void tell(u64 mark) {
        std::lock_guard lk(mu);
        marks.push_back(mark);
    }
    bool any() {
        std::lock_guard lk(mu);
        return !marks.empty();
    }
};

// Takes the input of what the visual that has it shows, with all that is in that.
struct Resource;
struct InputSink : pn::Object {
    static constexpr char kKind[] = "composition input sink";
    explicit InputSink(u64 w) : pn::Object(pn::ObjType::Composition), hwnd(w) { kind = kKind; }
    const u64 hwnd;  // hears of it
    const u64 luid = allocate_luid();  // its own: another handle does not change it, and it stays when the window is gone
    // One visual has it at a time, of all channels.
    bool give(const std::shared_ptr<Resource>& to) {
        std::lock_guard lk(mu);
        const auto now = of.lock();
        if (now && now != to) return false;
        of = to;
        return true;
    }
    void take() {
        std::lock_guard lk(mu);
        of.reset();
    }

private:
    std::mutex mu;
    std::weak_ptr<Resource> of;
};
std::atomic<bool> g_sinks{false};  // there was one

struct Resource {
    using Ref = std::shared_ptr<Resource>;
    ~Resource() { tell(); }
    u64 mark = 0;
    std::shared_ptr<Gone> gone;  // with a mark: where it is told
    void tell() {
        if (mark) gone->tell(std::exchange(mark, 0));
    }
    struct Moving {
        Ref how;
        u64 since;
    };
    u32 type = 0;
    std::shared_ptr<pn::Object> object;  // the kernel object it stands for
    std::shared_ptr<InputSink> sink;
    bool place = false;                  // what is shared is shown where this one is, and not given by it
    bool shared = false;                 // others may open it
    std::shared_ptr<pn::Object> name;    // what they open then, see command 9
    std::map<u32, i64> ints;
    std::map<u32, float> floats;
    std::map<u32, std::vector<u8>> buffers;
    std::map<u32, Ref> refs;
    std::map<u32, std::vector<Ref>> lists;
    std::map<u32, Moving> moving;            // animated floats
    std::vector<Ref> children;               // from the bottom up
    std::weak_ptr<Resource> parent;          // whose child this is: nobody else's then
    std::shared_ptr<const u8> section;       // of the type kSection
    u64 section_size = 0;
    bool by_mark = false;  // is given up by its mark
    bool left = false;     // a copy of what is deleted

    void free_children() {
        for (auto& k : children) k->parent.reset();
    }
    Ref ref(u32 k) const {
        auto it = refs.find(k);
        return it == refs.end() ? nullptr : it->second;
    }
    float number(u32 k, float otherwise, u64 now, bool& moves) const;
    i64 whole(u32 k, i64 otherwise) const {
        auto it = ints.find(k);
        return it == ints.end() ? otherwise : it->second;
    }
    // The numbers in a buffer, as many as `out` holds: false, and out as it was, without them.
    template <typename T>
    bool vector(u32 k, T& out) const {
        auto it = buffers.find(k);
        if (it == buffers.end() || it->second.size() < sizeof out) return false;
        std::memcpy(&out, it->second.data(), sizeof out);
        return true;
    }
    // The same to write to, four at least.
    float* numbers(u32 k, u32 count = 4) {
        auto& b = buffers[k];
        const size_t bytes = std::max(4u, count) * sizeof(float);
        if (b.size() < bytes) b.resize(bytes);
        return reinterpret_cast<float*>(b.data());
    }
    // A property for a formula, however it is kept.
    void tell(u32 k, float* to, u32 n) const {
        if (auto b = buffers.find(k); b != buffers.end()) std::memcpy(to, b->second.data(), std::min(b->second.size(), size_t(n) * 4));
        else if (auto f = floats.find(k); f != floats.end()) *to = f->second;
        else *to = whole(k, 0) != 0;
    }
    // The bytes a resource keeps in a section: {section, offset, size} at three properties.
    const u8* bytes(u32 sec, u32 offset, u32 size, u32& n) const {
        auto s = ref(sec);
        auto o = ints.find(offset), z = ints.find(size);
        if (!s || !s->section || o == ints.end() || z == ints.end()) return nullptr;
        u64 at = static_cast<u64>(o->second), len = static_cast<u64>(z->second);
        if (at > s->section_size || len > s->section_size - at) return nullptr;
        n = static_cast<u32>(len);
        return s->section.get() + at;
    }
};

// An animation is a list of segments {type, 0, start:64 in 100 ns, four floats}.
float Resource::number(u32 k, float otherwise, u64 now, bool& moves) const {
    if (auto it = moving.find(k); it != moving.end()) {
        u32 n = 0;
        const u8* p = it->second.how ? it->second.how->bytes(anim::Section, anim::Offset, anim::Size, n) : nullptr;
        u64 t = (now - it->second.since) / 100;
        const u8* at = nullptr;
        for (u32 i = 0; p && i + 32 <= n; i += 32) {
            u64 start;
            std::memcpy(&start, p + i + 8, 8);
            if (start <= t) at = p + i;
        }
        if (at) {
            u32 type;
            u64 start;
            float v[4];
            std::memcpy(&type, at, 4);
            std::memcpy(&start, at + 8, 8);
            std::memcpy(v, at + 16, 16);
            float s = static_cast<float>(t - start) / 1e7f;
            if (type != 4) moves = true;
            if (type == 1) return ((v[0] * s + v[1]) * s + v[2]) * s + v[3];
            if (type == 2) return v[0] + v[1] * std::sin(v[2] * s + v[3]);
            if (type == 4) return v[0];
        }
    }
    auto it = floats.find(k);
    return it == floats.end() ? otherwise : it->second;
}

struct Matrix {
    float a = 1, b = 0, c = 0, d = 1, x = 0, y = 0;
    float p = 0, q = 0, r = 1;  // what the two come to is divided by p * x + q * y + r: how far away it is
    bool flat() const { return p == 0 && q == 0 && r == 1; }
    // First this, then n.
    Matrix then(const Matrix& n) const {
        if (flat() && n.flat())
            return {a * n.a + b * n.c, a * n.b + b * n.d, c * n.a + d * n.c, c * n.b + d * n.d,
                    x * n.a + y * n.c + n.x, x * n.b + y * n.d + n.y};
        return {a * n.a + b * n.c + p * n.x, a * n.b + b * n.d + p * n.y, c * n.a + d * n.c + q * n.x, c * n.b + d * n.d + q * n.y,
                x * n.a + y * n.c + r * n.x, x * n.b + y * n.d + r * n.y,
                a * n.p + b * n.q + p * n.r, c * n.p + d * n.q + q * n.r, x * n.p + y * n.q + r * n.r};
    }
    float det() const { return a * (d * r - q * y) - b * (c * r - q * x) + p * (c * y - d * x); }
    bool operator==(const Matrix&) const = default;
};
struct Box {
    float l, t, r, b;
    bool empty() const { return !(l < r && t < b); }
    bool operator==(const Box&) const = default;
};

// A clip that is no upright rectangle: a shape without dents, in the window's pixels, and the ones it is in.
struct Cut {
    struct Point {
        float x, y;
        bool operator==(const Point&) const = default;
    };
    std::vector<Point> points;
    std::shared_ptr<const Cut> outer;
    bool soft = false;  // a pixel at its edge is as much inside as it is covered
    // How much of a pixel, whose middle is x and y, is inside: the edges are straight for it.
    float cover(float x, float y) const {
        float all = 1;
        for (const Cut* c = this; c; c = c->outer.get()) {
            float area = 0, least = 1e9f;  // it goes round one way or the other
            for (size_t i = 0, n = c->points.size(); i < n; ++i) 
                area += c->points[i].x * c->points[(i + 1) % n].y - c->points[(i + 1) % n].x * c->points[i].y;
            for (size_t i = 0, n = c->points.size(); i < n; ++i) {
                const Point &a = c->points[i], &b = c->points[(i + 1) % n];
                const float dx = b.x - a.x, dy = b.y - a.y, far = std::copysign(std::hypot(dx, dy), area);
                if (std::fabs(far) > 1e-4f) least = std::min(least, (dx * (y - a.y) - dy * (x - a.x)) / far);
            }
            all = std::min(all, c->soft ? std::clamp(least + .5f, 0.f, 1.f) : least >= 0 ? 1.f : 0.f);
        }
        return all;
    }
    // Some of the pixels of a row that are wholly inside, if there are: most of them.
    void inner(i32 y, i32& l, i32& r) const {
        i32 a = l, b = r;
        for (i32 i = -1; i <= 1; ++i) row(y + i, a, b);
        auto whole = [&](i32 x) { return cover(float(x) + .5f, float(y) + .5f) >= 1; };
        while (a < b && !whole(a)) ++a;
        while (a < b && !whole(b - 1)) --b;
        l = a, r = b;  // a shape without dents is whole between two such pixels
    }
    bool softly() const { return soft || (outer && outer->softly()); }
    // The pixels of a row whose middle is inside: from l up to r.
    void row(i32 y, i32& l, i32& r) const {
        for (const Cut* c = this; c; c = c->outer.get()) {
            float from = 1e9f, to = -1e9f;
            const float at = float(y) + .5f;
            for (size_t i = 0, n = c->points.size(); i < n; ++i) {
                const Point &a = c->points[i], &b = c->points[(i + 1) % n];
                if ((a.y <= at) == (b.y <= at)) continue;
                const float x = a.x + (b.x - a.x) * (at - a.y) / (b.y - a.y);
                from = std::min(from, x), to = std::max(to, x);
            }
            l = std::max(l, i32(std::ceil(std::clamp(from, -1e6f, 1e6f) - .5f))), r = std::min(r, i32(std::ceil(std::clamp(to, -1e6f, 1e6f) - .5f)));
        }
        r = std::max(l, r);
    }
    static bool same(const Cut* a, const Cut* b) {
        for (; a && b && a != b; a = a->outer.get(), b = b->outer.get())
            if (a->points != b->points || a->soft != b->soft) return false;
        return a == b;
    }
};

// One of the pictures that a tree of visuals comes to: `from` of a frame at `to` (local coordinates) through m, or all of one colour.
// Those between a Begin and its End are put together first, and then come to where they belong with the opacity of the End.
struct Filtered;
struct Brushed;
struct Picture {
    enum Kind : u8 { kShown, kBegin, kEnd } kind = kShown;
    std::shared_ptr<const Frame> frame;  // only until it is drawn: what a window shows is not to keep a program's memory
    u32 colour = 0;  // with a frame, the source colour shown through its alpha
    bool inverts = false;  // what is there, by the colour
    Box from{0, 0, 1, 1}, to{};
    Matrix m;
    Box clip{};
    float opacity = 1;
    bool smooth = false;  // between the frame's pixels it is a mixture of them
    bool beyond = false;  // its edges are a part of the cut, and it goes on behind them
    std::shared_ptr<const Cut> cut;
    Stamp stamp{};
    bool opaque = false;
    Rect at;  // the pixels of the window it can cover
    std::shared_ptr<Filtered> filter;  // of a group: what is made of it at its end
    std::shared_ptr<Brushed> brushed;  // instead of a frame: what an effect brush makes
    Rect behind;                       // and what it needs of what is behind it
    static bool same(const Filtered* a, const Filtered* b);
    static bool same(const Brushed* a, const Brushed* b);
    bool same_but_for_pixels(const Picture& o) const {
        return kind == o.kind && colour == o.colour && inverts == o.inverts && from == o.from && to == o.to && m == o.m && clip == o.clip &&
               opacity == o.opacity && smooth == o.smooth && beyond == o.beyond &&
               Cut::same(cut.get(), o.cut.get()) && same(filter.get(), o.filter.get()) && same(brushed.get(), o.brushed.get()) &&
               opaque == o.opaque &&
               stamp.width == o.stamp.width && stamp.height == o.stamp.height;
    }
};

// What a window shows by where the mouse is, from the bottom up: whose the pixels are.
struct Place {
    Rect at;
    std::shared_ptr<const Cut> cut;
    i32 sink;  // the how manieth, or -1
};
struct Sinks {
    std::vector<std::pair<u64, Matrix>> all;  // the window, and from the visual to the canvas
    std::vector<Place> places;
};

template <typename T>
std::shared_ptr<T> as(const std::shared_ptr<pn::Object>& o) {
    return o && o->kind == T::kKind ? std::static_pointer_cast<T>(o) : nullptr;
}

// A place in one channel's tree for a tree of another channel: a visual there, and here a target with a root, as a window's is. What
// it shows stays when the target goes, until another root is committed. A resource of another type has one only as its name, by which
// others open it.
struct Shared : pn::Object {
    static constexpr char kKind[] = "shared composition resource";
    Shared(u64 n, u32 t) : pn::Object(pn::ObjType::Other), id(n), type(t) { kind = kKind; }
    const u64 id;  // the same in each process that has it
    const u32 type;
    Resource::Ref root;                // of the last commit
    std::weak_ptr<Resource> taken[2];  // as the target and as the place: once each at a time
};

std::shared_ptr<Shared> shared_resource(u32 type, u64 id = 0) {  // 0: a new one
    static std::mutex mu;
    static std::map<u64, std::weak_ptr<Shared>> all;
    static u32 last = 0;
    std::lock_guard lk(mu);
    std::erase_if(all, [](auto& p) { return p.second.expired(); });
    if (!id) id = u64{current_pid()} << 32 | ++last;
    auto s = all[id].lock();
    if (!s) all[id] = s = std::make_shared<Shared>(id, type);
    return s;
}

// A filter in the window, and what it is made of: other ones, pictures, and if there are neither, what is in its group.
void let_go(std::vector<Picture>& all);
struct Filtered {
    struct Input {
        std::shared_ptr<Filtered> other;
        std::vector<Picture> pictures;
        Rect at;
    };
    Filter filter;
    std::vector<Input> in;
    float x = 0, y = 0;  // the place of its visual
    Rect at;
    void drawn() {
        for (Input& i : in) {
            if (i.other) i.other->drawn();
            let_go(i.pictures);
        }
    }
};
// A picture of an effect brush, in pixels of its own: as large as those of the window, and the first one where the visual begins.
struct Brushed {
    struct Source {
        // Pictures; or what is behind the visual in the window, or below the window; or the wallpaper.
        enum Of : u8 { kPictures, kWindow, kBelow, kWallpaper } of = kPictures;
        std::vector<Picture> pictures;
        Rect at;
    };
    Effect effect;  // without nodes: the source as it is
    std::vector<Source> from;
    Rect at;
    float across = 1, down = 1;
    Rect visual;  // in the window: there a picture of what is below it ends
    Image below = {};  // that picture, and the wallpaper, until this is drawn
    std::shared_ptr<const Image> wall = {};
    // What came out stays, as it takes long, and is good until something else can be seen outside of the window: `saw` has another value then.
    u64 saw = 0;
    u32 seen = 0;  // after so many changes of the screen
    std::shared_ptr<const Frame> made = {};
    Rect made_at = {};
    bool sees(Source::Of what) const {
        return std::any_of(from.begin(), from.end(), [&](const Source& s) { return s.of == what; });
    }
    bool sees_outside() const { return sees(Source::kBelow) || sees(Source::kWallpaper); }
    void drawn() {
        for (Source& s : from) let_go(s.pictures);
        below = {}, wall = nullptr;
    }
};
void let_go(std::vector<Picture>& all) {
    for (Picture& p : all) {
        p.frame = nullptr;
        if (p.filter && p.kind == Picture::kEnd) p.filter->drawn();
        if (p.brushed) p.brushed->drawn();
    }
}
bool same_place(const Rect& a, const Rect& b) { return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom; }
bool same_pictures(const std::vector<Picture>& a, const std::vector<Picture>& b) {  // to the last pixel
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Picture& was, const Picture& is) {
        return was.same_but_for_pixels(is) && !(is.frame && !is.frame->changed_since(was.stamp).empty());
    });
}
bool Picture::same(const Filtered* a, const Filtered* b) {
    if (!a || !b) return a == b;
    if (!(a->filter == b->filter && a->x == b->x && a->y == b->y && same_place(a->at, b->at) && a->in.size() == b->in.size())) return false;
    for (size_t i = 0; i < a->in.size(); ++i) {
        const auto &p = a->in[i], &q = b->in[i];
        if (!(same_place(p.at, q.at) && same_pictures(p.pictures, q.pictures) && same(p.other.get(), q.other.get()))) return false;
    }
    return true;
}
bool Picture::same(const Brushed* a, const Brushed* b) {
    if (!a || !b) return a == b;
    if (!(a->effect == b->effect && same_place(a->at, b->at) && (!a->sees_outside() || same_place(a->visual, b->visual)) &&
          a->across == b->across && a->down == b->down && a->from.size() == b->from.size()))
        return false;
    for (size_t i = 0; i < a->from.size(); ++i) {
        const auto &p = a->from[i], &q = b->from[i];
        if (!(p.of == q.of && same_place(p.at, q.at) && same_pictures(p.pictures, q.pictures))) return false;
    }
    return true;
}

struct Channel : pn::Object {
    static constexpr char kKind[] = "composition channel";
    Channel() : pn::Object(pn::ObjType::Other) { kind = kKind; }
    inline static std::mutex mu;  // one for all: a tree may go on in another channel
    u64 batch = 0, size = 0;
    u32 commits = 0;
    std::unordered_map<u32, Resource::Ref> resources;
    std::vector<Resource::Ref> leaving;  // targets and places that are deleted: the next commit still sets the roots
    std::map<u64, Resource::Ref> roots;  // of the last commit, by window
    Resource::Ref get(u32 id) {
        auto it = resources.find(id);
        return it == resources.end() ? nullptr : it->second;
    }
    // Everything goes, and what has a mark is told of in the order of the numbers.
    void clear() {
        std::map<u32, Resource*> marked;
        for (auto& [id, r] : resources)
            if (r->mark) marked[id] = r.get();
        for (auto& [id, r] : marked) r->tell();
        roots.clear(), counted.clear(), bindings.clear(), leaving.clear(), given_up.clear(), resources.clear();
    }
    const std::shared_ptr<Gone> gone = std::make_shared<Gone>();
    std::vector<std::weak_ptr<Resource>> given_up;  // by their marks, and not told yet
    std::vector<std::weak_ptr<Shared>> targets;  // whose trees go on in other channels
    void settle();
    std::vector<Resource::Ref> counted;  // trackers and running formulas
    struct Binding {
        Resource::Ref one, other;
        u32 axes;  // 1: X, 2: Y, 4: the scale
    };
    std::vector<Binding> bindings;  // of trackers, by InteractionTracker.SetBindingMode
    std::shared_ptr<Event> done;    // hears of each commit
    std::vector<u32> sheet;  // a window's picture while it is drawn; only the part that is drawn means something
    struct Shown {
        std::vector<Picture> all;  // from the bottom up
        i32 around = 0;            // the window begins so much further right and below
        Image own = {};            // what it shows by itself, if an effect brush sees that
        bool looks = false;        // a brush shows something of what is outside of the window, as it was
        u32 seen = 0;              // after so many changes of the screen
        i32 x = 0, y = 0;          // and with the window there
        // What such brushes are to make anew. That takes a while, which nobody is to wait for: until then, what they made before stays.
        std::vector<Picture> to_make = {}, made = {};
        Sinks sinks = {};
    };
    std::map<u64, Shown> shown;  // what each window has
    bool filters = false;        // there was one
    const u64 id = [] {
        static std::atomic<u32> last{0};
        return u64{current_pid()} << 32 | ++last;
    }();
    u32 run(u64 at, u64 end, NTSTATUS& s);  // how many were done, with the one that failed
    void lead(Resource& r);
    bool draw();  // true: something in it moves
    bool make_anew();  // what Shown::to_make has; true: there was something
};

std::mutex g_mu;  // guards the list, never held with another lock taken inside
std::vector<std::weak_ptr<Channel>> g_channels;
std::condition_variable g_wake;
bool g_ticking = false, g_moving = false;
std::atomic<bool> g_sees_windows{false};  // an effect brush shows something of what a window shows by itself
thread_local bool t_drawing = false;
std::atomic<u64> g_looked{0};  // the changes of the screen that all windows have that look outside, and kLooks; 0: none does
constexpr u64 kLooks = 1ull << 32;
thread_local u64 t_looked = 0;
std::atomic<bool> g_transparency{true};  // the user wants to see what is behind a window
std::vector<std::shared_ptr<Event>> g_done;  // hear of the next frame

template <typename T>
std::shared_ptr<T> object_as(u64 h) {
    HandleEntry e;
    return h && nt_success(handles().entry(h, e)) ? as<T>(e.obj) : nullptr;
}

// ---- formulas and trackers ----------------------------------------------------------------

// The operations of a formula (ExpressionAnimation), by the numbers dcomp.dll gives them.
namespace op { enum : u32 {
    Vector = 4, Input = 9, Abs = 11, Negate, Add, Subtract, Multiply, Divide, Modulo, Min, Max, Clamp, Lerp = 24, Ceil = 41, Floor,
    Round, Root, Power, Square, If = 51, Equal = 53, Unequal, Less, AtMost, More, AtLeast, And, Or, Not, Vector2, Vector3, Vector4, Parts = 101 }; }

// Scalars, vectors, or a row-major 4x4 transform. A truth is 1 or 0.
struct Value {
    float v[16]{};
    u32 n = 1;
};

// One number of a result, from one of each value.
float result(u32 what, float x, float y, float z) {
    switch (what) {
    case op::Abs: return std::fabs(x);
    case op::Negate: return -x;
    case op::Add: return x + y;
    case op::Subtract: return x - y;
    case op::Multiply: return x * y;
    case op::Divide: return x / y;
    case op::Modulo: return std::fmod(x, y);
    case op::Min: return std::min(x, y);
    case op::Max: return std::max(x, y);
    case op::Clamp: return std::max(y, std::min(x, z));
    case op::Lerp: return x + (y - x) * z;
    case op::Ceil: return std::ceil(x);
    case op::Floor: return std::floor(x);
    case op::Round: return std::round(x);
    case op::Root: return std::sqrt(x);
    case op::Power: return std::pow(x, y);
    case op::Square: return x * x;
    case op::Equal: return x == y;
    case op::Unequal: return x != y;
    case op::Less: return x < y;
    case op::AtMost: return x <= y;
    case op::More: return x > y;
    case op::AtLeast: return x >= y;
    case op::And: return x && y;
    case op::Or: return x || y;
    case op::Not: return !x;
    }
    return 0;
}
u32 taken(u32 what) {  // how many values; 0 for an operation that is not known here
    if (what == op::Clamp || what == op::Lerp) return 3;
    if (what == op::Abs || what == op::Negate || (what >= op::Ceil && what <= op::Root) || what == op::Square || what == op::Not) return 1;
    return (what >= op::Add && what <= op::Max) || what == op::Power || (what >= op::Equal && what <= op::Or) ? 2 : 0;
}

// Several numbers of a vector, as in "Offset.XY": {how many:8, 2 bits for each, the last one lowest}.
u32 part(const u32* p, u32 i) { return p[1] >> 2 * ((p[0] & 0xFF) - 1 - i) & 3; }

// A formula as dcomp.dll has compiled it: operations take values from a stack and leave theirs there.
struct Formula {
    const Resource& r;
    const u8* code;
    std::vector<Value> s = {};

    bool run(u32 at, u32 end) {  // false: something in it is not known here
        while (at + 4 <= end) {
            u32 p[4]{};
            std::memcpy(p, code + at, std::min(end - at, 16u));
            const u32 what = p[0], n = taken(what), vector = what >= op::Vector2 && what <= op::Vector4 ? what - op::Vector2 + 2 : 0;
            at += 4;
            if (what <= op::Vector) {  // so many numbers, or a truth
                Value v{{}, std::max(what, 1u)};
                if (at + v.n * 4 > end) return false;
                std::memcpy(v.v, code + at, v.n * 4);
                if (!what) v.v[0] = p[1] & 0xFF ? 1 : 0;
                at += v.n * 4;
                s.push_back(v);
            } else if (what == op::Multiply && s.size() >= 2 && s.back().n == 16 && s[s.size() - 2].n == 16) {
                const Value b = s.back();
                s.pop_back();
                Value m{{}, 16};
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 4; ++j)
                        for (int k = 0; k < 4; ++k)
                            m.v[4 * i + j] += s.back().v[4 * i + k] * b.v[4 * k + j];
                s.back() = m;
            } else if (what == op::Input) {
                if (end - at < 4) return false;
                auto in = r.buffers.find(formula::Inputs);
                auto from = r.lists.find(formula::Sources);
                if (in == r.buffers.end() || from == r.lists.end() || p[1] >= in->second.size() / 20) return false;
                u32 q[5];  // {property, type: how many numbers:28 and what they are, 2, 0, whose}
                std::memcpy(q, in->second.data() + p[1] * 20, 20);
                if (q[4] >= from->second.size() || !from->second[q[4]] || (q[1] >> 4 > 4 && q[1] != 0x109)) return false;
                at += 4;
                s.push_back({{}, q[1] >> 4});
                from->second[q[4]]->tell(q[0], s.back().v, s.back().n);
            } else if (what == op::If) {  // {length of what counts if it is so, and if not}
                if (s.empty() || end - at < 8 || p[1] > end - at - 8 || p[2] > end - at - 8 - p[1]) return false;
                const bool is = s.back().v[0];
                s.pop_back();
                at += 8;
                if (!(is ? run(at, at + p[1]) : run(at + p[1], at + p[1] + p[2]))) return false;
                at += p[1] + p[2];
            } else if (what == op::Parts) {
                if (end - at < 12 || s.empty() || s.back().n > 4 || (p[2] & 0xFF) > 4) return false;
                const Value v = s.back();
                s.back().n = p[2] & 0xFF;
                for (u32 i = 0; i < s.back().n; ++i) s.back().v[i] = v.v[part(p + 2, i)];
                at += 12;
            } else if (vector || n) {
                if (s.size() < vector + n) return false;
                const Value* v = &s[s.size() - vector - n];
                for (u32 i = 0; i < vector + n; ++i)
                    if (v[i].n > 4) return false;
                Value out{{}, std::max(vector, 1u)};
                for (u32 i = 0; i < n; ++i) out.n = std::max(out.n, v[i].n);
                auto of = [&](u32 k, u32 i) { return k < n ? v[k].v[v[k].n == 1 ? 0 : i] : 0; };  // one number goes with each of several
                for (u32 i = 0; i < out.n; ++i) out.v[i] = vector ? v[i].v[0] : result(what, of(0, i), of(1, i), of(2, i));
                s.resize(s.size() - vector - n);
                s.push_back(out);
            } else {
                PN_TRACE("[dcomp] operation %u of a formula is not known", what);
                return false;
            }
        }
        return true;
    }
};

// Counts a formula and puts the result where it belongs. True if that is new.
bool count(const Resource& r) {
    auto to = r.ref(formula::Target);
    u32 size = 0;
    Formula f{r, r.bytes(formula::Section, formula::Offset, formula::Size, size)};
    if (!to || !f.code || !f.run(0, size) || f.s.size() != 1) return false;
    const Value& v = f.s[0];
    const u32 k = u32(r.whole(formula::Property, 0)), type = u32(r.whole(formula::Type, 0));
    u32 parts[3];
    const bool some = r.vector(formula::Part, parts);
    if (type == 0x11 && v.n != 1) return false;
    if (type == 0x11) return std::exchange(to->ints[k], v.v[0] != 0) != (v.v[0] != 0);
    if ((type == 0x109 && (v.n != 16 || some)) || (type != 0x109 && v.n > 4)) return false;
    if (type == 0x12 && !some && v.n != 1) return false;
    float* at = type == 0x12 && !some && to->type != kProperties ? &to->floats[k] : to->numbers(k, v.n);
    bool changed = false;
    for (u32 i = 0; i < v.n; ++i)
        if (!std::isnan(v.v[i])) changed |= std::exchange(at[some ? part(parts + 1, i) : i], v.v[i]) != v.v[i];
    return changed;
}

// Where a tracker (InteractionTracker) is. Nobody moves it here but the program, which hears of the mouse itself.
bool follow(Resource& r) {
    const float *least = r.numbers(tracker::Least), *most = r.numbers(tracker::Most);
    float* at = r.numbers(tracker::Position);
    bool changed = false;
    for (u32 i = 0; i < 2; ++i) {
        float x = r.floats[tracker::X + i];
        if (!r.whole(tracker::Free, 0)) x = std::max(least[i], std::min(x, most[i]));
        changed |= std::exchange(at[i], x) != x;
    }
    return changed;
}
// It is asked to go somewhere, that much further, or to take a scale, if `last` is the number that comes last.
bool ask(Resource& r, u32 last) {
    if (last == tracker::Free) return true;
    if (last != tracker::ByFree && last != tracker::Zoomed) return false;
    follow(r);
    auto& f = r.floats;
    const float *at = r.numbers(tracker::Position), to = std::max(f[tracker::Smallest], std::min(f[tracker::Zoom], f[tracker::Largest]));
    const float by = last == tracker::Zoomed ? to / std::exchange(f[tracker::Scale], to) : 1;
    for (u32 i = 0; i < 2; ++i)
        f[tracker::X + i] = last == tracker::Zoomed ? (at[i] + f[tracker::ZoomX + i]) * by - f[tracker::ZoomX + i] : at[i] + f[tracker::ByX + i];
    r.ints[tracker::Free] = last == tracker::ByFree && r.ints[last];
    return true;
}
// Those that are bound to it go there too, and those bound to them.
void Channel::lead(Resource& r) {
    for (auto& b : bindings) {
        Resource* const to = b.one.get() == &r ? b.other.get() : b.other.get() == &r ? b.one.get() : nullptr;
        bool moved = false;
        for (u32 i = 0; to && i < 3; ++i)
            if (const u32 k = i < 2 ? tracker::X + i : tracker::Scale; b.axes >> i & 1 && std::isfinite(r.floats[k]))
                moved |= std::exchange(to->floats[k], r.floats[k]) != r.floats[k];
        if (moved) lead(*to);
    }
}

// The same picture, of resources that are nobody's: what a window shows until the next commit, when the program has deleted it.
Resource::Ref copy(const Resource::Ref& of, std::unordered_map<const Resource*, Resource::Ref>& done) {
    if (!of) return nullptr;
    if (auto it = done.find(of.get()); it != done.end()) return it->second;
    auto r = done[of.get()] = std::make_shared<Resource>(*of);
    r->mark = 0;
    for (auto& [k, v] : r->refs) v = copy(v, done);
    for (auto& [k, l] : r->lists)
        for (auto& v : l) v = copy(v, done);
    for (auto& [k, m] : r->moving) m.how = copy(m.how, done);
    for (auto& v : r->children) v = copy(v, done);
    return r;
}

// After a batch: what nothing uses any more is told of.
void Channel::settle() {
    std::map<Resource*, std::vector<Resource::Ref*>> kept;  // what is only here for the picture
    auto keep = [&](Resource::Ref& root) {
        if (root && !root->left) kept[root.get()].push_back(&root);
    };
    for (auto& [hwnd, root] : roots) keep(root);
    for (auto& r : leaving)
        if (auto it = r->refs.find(vis::Root); it != r->refs.end() && r.use_count() == 1) keep(it->second);
    std::erase_if(targets, [&](auto& w) {
        auto t = w.lock();
        if (t) keep(t->root);
        return !t;
    });
    for (auto& [root, at] : kept) {
        if (at.front()->use_count() != long(at.size())) continue;
        std::unordered_map<const Resource*, Resource::Ref> done;
        auto picture = copy(*at.front(), done);
        picture->left = true;
        for (auto* r : at) *r = picture;
    }
    std::erase_if(given_up, [](auto& w) {
        auto r = w.lock();
        if (r && r.use_count() == 2) r->tell();  // this one, and the one with its number
        return !r || !r->mark;
    });
}

// Runs a batch of commands and tells how many there were. A command is its number, the resource it
// is about, and arguments; most have one size. The first one that fails is the last one.
u32 Channel::run(u64 at, u64 end, NTSTATUS& s) {
    constexpr u8 kSize[24] = {24, 8, 16, 24, 8, 16, 24, 24, 12, 16, 12, 24, 16, 24, 16, 16, 16, 16, 16, 16, 20, 72, 16, 12};
    u32 n = 0;
    const u32* p = nullptr;
    while (at + 8 <= end && nt_success(s)) {
        p = gp<u32>(at);
        u32 op = p[0], id = p[1], size = op < 24 ? kSize[op] : 0;
        if (g_verbose >= 2) {
            std::string words;
            char b[12];
            for (u64 q = at + 4; q + 4 <= end && q < at + 48; q += 4) words += (std::snprintf(b, sizeof b, " %x", *gp<u32>(q)), b);
            logf("[dcomp] command %u:%s", op, words.c_str());
        }
        if (!size || at + size > end) {
            PN_INFO("[dcomp] command %u is not known", op);
            break;
        }
        u64 more = op == 14 ? u64(p[3]) * 8 : op == 15 ? (u64(p[3]) + 3) & ~3ull : op == 17 ? u64(p[3]) * 4 : 0;
        if (more > end - at - size) break;
        ++n;
        if (!op) {  // one that is too large for the batch: {0, -, where it is:8, size}
            n += run(*gp<u64>(at + 8), *gp<u64>(at + 8) + p[4], s);
        } else if (op == 2 || op == 3) {
            if (!id || get(id)) {
                s = id ? st::ACCESS_DENIED : st::INVALID_PARAMETER;
                break;
            }
            auto r = std::make_shared<Resource>();
            r->type = known_type(p[op == 2 ? 2 : 4]);
            if (op == 2 && p[3] & 1 && (r->type == kSurfaceRef || r->type == kSection)) {  // these are not for others
                s = st::INVALID_PARAMETER;
                break;
            }
            r->by_mark = given_up_by_mark(p[op == 2 ? 2 : 4]);
            r->shared = op == 2 && p[3] & 1;
            if (op == 3) {
                HandleEntry e;
                const bool found = handles().entry(*gp<u64>(at + 8), e);
                const auto of = as<Shared>(e.obj);
                const bool fits = of ? of->type == r->type : r->type != kVisual || as<Target>(e.obj);
                if (!found || !fits) {
                    s = !found ? st::INVALID_HANDLE : of ? st::INVALID_PARAMETER : st::OBJECT_TYPE_MISMATCH;
                    break;
                }
                r->object = e.obj;
                r->place = p[5] & 0xFF;
                if (auto shared = as<Shared>(r->object); shared && shared->type == kVisual) {
                    auto& t = shared->taken[r->place];
                    if (!t.expired()) {
                        s = st::ACCESS_DENIED;
                        break;
                    }
                    t = r;
                    if (!r->place) targets.push_back(shared);
                }
            } else if (r->shared && r->type == kVisual) {  // a place from the beginning
                auto shared = shared_resource(kVisual);
                shared->taken[1] = r;
                r->object = shared, r->place = true;
            }
            resources[id] = r;
            filters |= filter_type(r->type) != 0;
            if (r->type == kTracker) {
                r->floats[tracker::Scale] = r->floats[tracker::Smallest] = r->floats[tracker::Largest] = 1, r->ints[tracker::Rounds] = 1;
                counted.push_back(r);
            }
        } else if (op == 4) {
            std::erase(counted, get(id));
            std::erase_if(bindings, [r = get(id)](auto& b) { return b.one == r || b.other == r; });
            if (auto r = get(id)) {
                auto shared = as<Shared>(r->object);
                if (shared && !r->place) shared->taken[0].reset();  // the place is free after the commit
                if (shared || as<Target>(r->object)) leaving.push_back(r);
            }
            if (auto r = get(id)) r->free_children();
            if (!resources.erase(id)) s = st::ACCESS_DENIED;
        } else if (op == 9) {
            // {9, resource, and a handle for it}: here the program finds that afterwards. The shell hands the blurred wallpaper to DWM so,
            // and ends itself without one.
            auto r = get(id);
            if (!r || !r->shared) {
                s = r ? st::NOT_SUPPORTED : st::ACCESS_DENIED;
                break;
            }
            if (!r->name) r->name = r->place ? r->object : shared_resource(r->type);
            *gp<u64>(at + 8) = handles().insert(r->name, 3);
        } else if (op == 18 && !get(p[3])) {
            s = st::INVALID_PARAMETER;
        } else if (auto r = get(id)) {
            const bool visual = r->type == kVisual || r->type == kSprite;
            // What another channel has the place for has a root, and nothing else of a visual.
            if (const auto of = as<Shared>(r->object); of && of->type == kVisual && !r->place && (op == 11 || op == 12 || op == 15 || op == 17 || op == 20 || op == 23 || (op == 16 && p[2] != vis::Root))) {
                s = st::INVALID_PARAMETER;
                break;
            }
            switch (op) {
            case 11:
                r->ints[p[2]] = *gp<i64>(at + 16);
                if (r->type == kFormula && p[2] == formula::Runs) counted.push_back(r);
                if (r->type == kFormula && p[2] == formula::Stops) std::erase(counted, r);
                if (r->type == kTracker && ask(*r, p[2])) lead(*r);
                break;
            case 12:
                r->floats[p[2]] = *gp<float>(at + 12);
                if (const u32 i = p[2] - tracker::Least; r->type == kTracker && i < 6 && i % 3) r->numbers(p[2] - i % 3)[i % 3 - 1] = r->floats[p[2]];
                r->moving.erase(p[2]);
                break;
            case 13: {  // what it stands for, or nothing any more
                HandleEntry e;
                const u64 h = *gp<u64>(at + 16);
                const bool found = !h || handles().entry(h, e);
                if (!found || (h && r->type == kSurfaceRef && !as<Surface>(e.obj))) {
                    s = found ? st::OBJECT_TYPE_MISMATCH : st::INVALID_HANDLE;
                    break;
                }
                r->object = e.obj;
                break;
            }
            case 15:
                if (r->type == kProperties && p[3] > 12) {  // {number, place, type, value}
                    r->buffers[p[4]].assign(gp<u8>(at + 28), gp<u8>(at + 16) + p[3]);
                    break;
                }
                r->buffers[p[2]].assign(gp<u8>(at + 16), gp<u8>(at + 16) + p[3]);
                if (r->type == kMatrix || r->type == kMatrix3)
                    for (u32 i = 1; i <= 16; ++i) r->floats.erase(i), r->moving.erase(i);
                if (const u32 t = filter_type(r->type)) {
                    auto inside = [&](auto& one) { return element_of(t, one.first) == p[2]; };
                    std::erase_if(r->floats, inside), std::erase_if(r->moving, inside);
                }
                if (u32 b[3]; r->type == kBinding && r->vector(0, b)) {  // {tracker, tracker, axes}: one resource for all of them
                    auto one = get(b[0]), other = get(b[1]);
                    std::erase_if(bindings, [&](auto& q) { return (q.one == one && q.other == other) || (q.one == other && q.other == one); });
                    if (one && other && b[2]) bindings.push_back({one, other, b[2]});
                }
                if (visual && p[2] == vis::Matrix) r->refs.erase(vis::Transform);
                if (visual && p[2] == vis::ClipRect) r->refs.erase(vis::Clip);
                break;
            case 16:
                if (r->place && p[2] == vis::Content) {  // what it shows is the other channel's
                    s = st::UNSUCCESSFUL;
                    break;
                }
                if (r->place && p[2] == vis::Root) {
                    s = st::INVALID_PARAMETER;
                    break;
                }
                if (p[3] && !get(p[3])) {
                    s = st::INVALID_PARAMETER;
                    break;
                }
                r->refs[p[2]] = get(p[3]);
                if (visual && p[2] == vis::Transform) r->buffers.erase(vis::Matrix);
                if (visual && p[2] == vis::Clip) r->buffers.erase(vis::ClipRect);
                break;
            case 17: {
                std::vector<Resource::Ref> l;
                for (u32 i = 0; i < p[3]; ++i) l.push_back(get(p[4 + i]));
                if (std::ranges::find(l, nullptr) != l.end()) s = st::INVALID_PARAMETER;
                else r->lists[p[2]] = std::move(l);
                break;
            }
            case 19:
                if (r->mark || !*gp<u64>(at + 8)) {
                    s = r->mark ? st::ACCESS_DENIED : st::INVALID_PARAMETER;
                    break;
                }
                r->mark = *gp<u64>(at + 8);
                r->gone = gone;
                if (r->by_mark) given_up.push_back(r);
                break;
            case 18: r->moving[p[2]] = {get(p[3]), display_clock()}; break;
            case 20: {  // a child, in front of or behind another; without one, at the back or the front
                if (r->place) {
                    s = st::INVALID_PARAMETER;
                    break;
                }
                auto k = get(p[2]), by = get(p[4]);
                auto& l = r->children;
                auto it = std::find(l.begin(), l.end(), by);
                if (!k || !k->parent.expired() || (p[4] && it == l.end())) {
                    s = st::INVALID_PARAMETER;
                    break;
                }
                k->parent = r;
                if (k == r) break;  // that is no error
                if (!by) l.insert(p[3] ? l.begin() : l.end(), k);
                else l.insert(p[3] ? it + 1 : it, k);
                break;
            }
            case 22: {  // an input sink, or none
                HandleEntry e;
                const u64 h = *gp<u64>(at + 8);
                const bool found = !h || handles().entry(h, e);
                auto sink = as<InputSink>(e.obj);
                if (!found || (h && !sink)) s = found ? st::OBJECT_TYPE_MISMATCH : st::INVALID_HANDLE;
                else if (!visual) s = st::INVALID_PARAMETER;
                else if (sink && !sink->give(r)) s = st::UNSUCCESSFUL;
                if (!nt_success(s)) break;
                if (r->sink && r->sink != sink) r->sink->take();
                r->sink = sink;
                break;
            }
            case 23:  // a child, or all of them
                if (r->place) {
                    s = st::INVALID_PARAMETER;
                } else if (auto k = get(p[2]); k && k->parent.lock() == r) {
                    std::erase(r->children, k);
                    k->parent.reset();
                } else if (p[2]) {
                    s = st::INVALID_PARAMETER;
                } else {
                    r->free_children();
                    r->children.clear();
                }
                break;
            default: PN_TRACE("[dcomp] command %u of %u (type %u) is not used", op, id, r->type);
            }
        } else {
            s = st::ACCESS_DENIED;
        }
        at += size + more;
    }
    if (p && !nt_success(s)) PN_INFO("[dcomp] command %u of %u fails: %08x", p[0], p[1], u32(s));
    return n;
}

// ---- drawing ------------------------------------------------------------------------------

// Where points are in the window. What is behind the eye is cut off.
std::vector<Cut::Point> seen_from(const std::vector<Cut::Point>& of, const Matrix& m) {
    constexpr float kNear = 1e-3f;
    auto far = [&](const Cut::Point& p) { return m.p * p.x + m.q * p.y + m.r; };
    std::vector<Cut::Point> out;
    auto add = [&](const Cut::Point& p) {
        const float w = std::max(far(p), kNear);
        out.push_back({(p.x * m.a + p.y * m.c + m.x) / w, (p.x * m.b + p.y * m.d + m.y) / w});
    };
    for (size_t i = 0; i < of.size(); ++i) {
        const Cut::Point &p = of[i], &n = of[(i + 1) % of.size()];
        const float a = far(p), b = far(n);
        if (a >= kNear) add(p);
        if ((a >= kNear) != (b >= kNear)) {
            const float k = (kNear - a) / (b - a);
            add({p.x + (n.x - p.x) * k, p.y + (n.y - p.y) * k});
        }
    }
    return out;
}

Box moved(const Box& q, const Matrix& m) {
    if (!m.flat()) {
        Box o{1e9f, 1e9f, -1e9f, -1e9f};
        for (auto& p : seen_from({{q.l, q.t}, {q.r, q.t}, {q.r, q.b}, {q.l, q.b}}, m))
            o = {std::min(o.l, p.x), std::min(o.t, p.y), std::max(o.r, p.x), std::max(o.b, p.y)};
        return o;
    }
    float px[4] = {q.l, q.r, q.l, q.r}, py[4] = {q.t, q.t, q.b, q.b};
    Box o{1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < 4; ++i) {
        float X = px[i] * m.a + py[i] * m.c + m.x, Y = px[i] * m.b + py[i] * m.d + m.y;
        o = {std::min(o.l, X), std::min(o.t, Y), std::max(o.r, X), std::max(o.b, Y)};
    }
    return o;
}
Box within(const Box& p, const Box& q) { return {std::max(p.l, q.l), std::max(p.t, q.t), std::min(p.r, q.r), std::min(p.b, q.b)}; }

// What a tree comes to is collected first, and then drawn where the window is not as it was.
struct Canvas {
    u32* px;
    i32 w, h;
    u64 now;
    bool moves = false;
    std::vector<Picture> all;
    struct Under {
        Image was;
        float opacity = 1;
        bool alone = false;  // the group goes through a filter
    };
    std::vector<Under> under;  // what is below each group that is being put together
    std::vector<Rect> parts;              // and the part that is drawn, for those with a filter
    bool smooth = true, soft = false;  // the modes of the visual whose pictures are collected
    bool unhit = false;  // the mouse goes to what is behind it
    bool only_front = false;  // and whether one that is seen from behind is not
    std::shared_ptr<const Cut> cut;  // that the visual is in whose pictures are collected
    Sinks sinks;
    i32 sink = -1;  // the one that the visual is in
    Rect part;  // that is drawn
    Rect window = {0, 0, w, h};  // the canvas can go on around it
    const Image* own = nullptr;  // what the window shows below its visuals
    i32 x = 0, y = 0;  // where it is on the screen
    std::vector<u32> line = std::vector<u32>(size_t(w));  // a row of a picture, stretched
    std::vector<i32> column = std::vector<i32>(size_t(w));  // which of its pixels each one is, or -1
    std::vector<u32> swapped = {};  // pixels of a frame that has red first
    std::vector<u32> share;  // and for a smooth one: how much of the next one there is in it, of 256
    std::vector<u16> mixed[2];  // two of its rows, 256 times as bright
    float of(const Resource& r, u32 k, float otherwise = 0) { return r.number(k, otherwise, now, moves); }
    // n pixels of a frame's row from x on, as B8G8R8A8. They are good until the next call.
    const u32* read(const Frame& f, i32 y, i32 x, i32 n) {
        const u32* s = f.row(y) + x;
        if (!f.rgba) return s;
        if (swapped.size() < size_t(n)) swapped.resize(size_t(n));
        swap_rb_row(swapped.data(), s, n, 0);
        return swapped.data();
    }
};

// The pixels whose middle is in a box.
Rect pixels(const Canvas& cv, const Box& q) {
    const Box at = within(q, {0, 0, float(cv.w), float(cv.h)});
    return {i32(std::ceil(at.l - .5f)), i32(std::ceil(at.t - .5f)), i32(std::ceil(at.r - .5f)), i32(std::ceil(at.b - .5f))};
}

u32 scaled(u32 p, u32 k) {  // k of 256
    return ((p & 0xFF00FF) * k >> 8 & 0xFF00FF) | ((p >> 8 & 0xFF00FF) * k & 0xFF00FF00);
}

bool on_pixels(const Box& b) {
    auto whole = [](float v) { return std::fabs(v - std::round(v)) < 1.f / 256; };
    return whole(b.l) && whole(b.t) && whole(b.r) && whole(b.b);
}

void picture(Canvas& cv, Picture p) {
    if (p.to.r <= p.to.l || p.to.b <= p.to.t || !(std::fabs(p.m.det()) >= 1e-9f) || p.opacity <= 0) return;
    Box all = moved(p.to, p.m);
    p.beyond = cv.soft && !(p.m.flat() && ((p.m.b == 0 && p.m.c == 0) || (p.m.a == 0 && p.m.d == 0)) && on_pixels(all));
    if (p.beyond) all = {all.l - .5f, all.t - .5f, all.r + .5f, all.b + .5f};
    p.at = pixels(cv, within(all, p.clip));
    if (p.at.empty()) return;
    p.cut = cv.cut, p.smooth = cv.smooth && (p.frame || p.brushed);
    if (p.beyond) {
        const auto& [l, t, r, b] = p.to;
        p.cut = std::make_shared<const Cut>(Cut{seen_from({{l, t}, {r, t}, {r, b}, {l, b}}, p.m), cv.cut, true});
    }
    if (p.frame) p.stamp = p.frame->stamp(), p.opaque = p.frame->opaque;
    cv.all.push_back(std::move(p));
}

// All from that one on are as opaque as this together: where they lie on each other, they do not shine through each other.
void fade(Canvas& cv, size_t first, float opacity) {
    const size_t n = cv.all.size() - first;
    if (!n || opacity >= 1) return;
    auto each = [&](auto&& f) {  // those that are in no group inside of this one, and the groups
        for (size_t i = first, in = 0; i < cv.all.size(); ++i) {
            if (cv.all[i].kind == Picture::kEnd) --in;
            if (!in && cv.all[i].kind != Picture::kBegin && !f(cv.all[i], i)) return false;
            if (cv.all[i].kind == Picture::kBegin) ++in;
        }
        return true;
    };
    Rect at;
    std::vector<Rect> before;
    const bool apart = each([&](const Picture& p, size_t) {
        at = unite(at, p.at);
        for (const Rect& b : before)
            if (!intersect(b, p.at).empty()) return false;
        return before.push_back(p.at), before.size() <= 16;
    });
    if (apart) return static_cast<void>(each([&](Picture& p, size_t) { return p.opacity = std::min(p.opacity, 1.f) * opacity, true; }));
    for (size_t i = first; i < cv.all.size(); ++i) at = unite(at, cv.all[i].at);
    cv.all.insert(cv.all.begin() + ptrdiff_t(first), Picture{.kind = Picture::kBegin, .opacity = opacity, .at = at});
    cv.all.push_back({.kind = Picture::kEnd, .opacity = opacity, .at = at});
}

// Where these pixels of a picture's frame are in the window.
Rect place_of(const Picture& p, const Rect& c) {
    const float x = (p.to.r - p.to.l) / (p.from.r - p.from.l), y = (p.to.b - p.to.t) / (p.from.b - p.from.t);
    if (!(std::fabs(x) < 1e5f && std::fabs(y) < 1e5f)) return p.at;  // a colour, or nearly: one pixel is everywhere
    // One of the frame's pixels more on each side, as its first ones are also what is seen up to one before them, and one of
    // the window's, for what is rounded.
    Box q = moved({p.to.l + (float(c.left - 1) - p.from.l) * x, p.to.t + (float(c.top - 1) - p.from.t) * y,
                   p.to.l + (float(c.right + 1) - p.from.l) * x, p.to.t + (float(c.bottom + 1) - p.from.t) * y}, p.m);
    q = within(q, {float(p.at.left) - 2, float(p.at.top) - 2, float(p.at.right) + 2, float(p.at.bottom) + 2});
    if (q.empty()) return {};
    return intersect(p.at, Rect{i32(std::floor(q.l)) - 1, i32(std::floor(q.t)) - 1, i32(std::ceil(q.r)) + 1, i32(std::ceil(q.b)) + 1});
}

// Where the window is not as it was, when it has these pictures instead of those.
Rect difference(const std::vector<Picture>& was, const std::vector<Picture>& now) {
    Rect out;
    // What is different in a group with a filter can make all of it different.
    auto add = [&](const std::vector<Picture>& in, size_t i, Rect at) {
        i32 inside = 0;
        for (size_t j = i + 1; j < in.size() && !at.empty(); ++j) {
            if (in[j].kind == Picture::kBegin) ++inside;
            if (in[j].kind == Picture::kEnd && --inside < 0) inside = 0, at = in[j].filter ? in[j].at : at;
        }
        out = unite(out, at);
    };
    for (size_t i = 0; i < std::max(was.size(), now.size()); ++i) {
        const Picture *a = i < was.size() ? &was[i] : nullptr, *b = i < now.size() ? &now[i] : nullptr;
        if (a && b && a->same_but_for_pixels(*b)) {
            if (const Rect c = b->frame ? b->frame->changed_since(a->stamp) : Rect{}; !c.empty()) add(now, i, place_of(*b, c));
            continue;
        }
        if (a) add(was, i, a->at);
        if (b) add(now, i, b->at);
    }
    return out;
}

// It is shown pixel by pixel: dx and dy lead from the window's to the frame's.
bool plain(const Picture& p, i32& dx, i32& dy) {
    const Matrix& m = p.m;
    if ((p.frame && p.colour) || !m.flat() || m.a != 1 || m.d != 1 || m.b != 0 || m.c != 0) return false;
    const float sx = (p.from.r - p.from.l) / (p.to.r - p.to.l), sy = (p.from.b - p.from.t) / (p.to.b - p.to.t);
    if (!(std::fabs(sx - 1) < 1e-4f && std::fabs(sy - 1) < 1e-4f)) return false;
    const float x = p.from.l - p.to.l - m.x, y = p.from.t - p.to.t - m.y;
    dx = i32(std::lround(x)), dy = i32(std::lround(y));
    return !p.beyond && (!p.smooth || (std::fabs(x - float(dx)) < 1.f / 256 && std::fabs(y - float(dy)) < 1.f / 256));
}

// Two pixels of a frame, and how much of the second one is at a place between them, of 256. Behind the edges is what is at them.
struct Between {
    i32 first, last;
    Between(float a, float b, i32 size)
        : first(std::clamp(i32(std::floor(std::min(a, b) + 1e-3f)), 0, size - 1)),
          last(std::clamp(i32(std::ceil(std::max(a, b) - 1e-3f)) - 1, first, size - 1)) {}
    i32 at(float v, u32& share) const { return at(i64(std::floor((std::clamp(v, -1e6f, 1e6f) - .5f) * 65536)), share); }
    i32 at(i64 v, u32& share) const {  // of 65536, from the middle of the first pixel on
        const i64 q = std::clamp((v + 128) >> 8, i64(first) << 8, i64(last) << 8);
        return share = u32(q) & 255, i32(q >> 8);
    }
    i32 next(i32 i) const { return std::min(i + 1, last); }
};
// The four bytes of a pixel, each with room for 256 times as much.
constexpr u64 wide(u32 p) { return (p & 0xFF) | u64(p & 0xFF00) << 8 | u64(p & 0xFF0000) << 16 | u64(p & 0xFF000000) << 24; }
constexpr u64 mix(u32 a, u32 b, u32 share) { return wide(a) * (256 - share) + wide(b) * share; }
void mix(u32* out, const u16* a, const u16* b, u32 share, size_t n) {
    u8* const to = reinterpret_cast<u8*>(out);
    for (size_t i = 0; i < n * 4; ++i) to[i] = u8((a[i] * (256 - share) + b[i] * share + 0x8000) >> 16);
}

u32 mix(u64 a, u64 b, u32 share) {
    using Wide = u16 __attribute__((vector_size(8)));
    using Wider = u32 __attribute__((vector_size(16)));
    const Wider one = __builtin_convertvector(std::bit_cast<Wide>(a), Wider), two = __builtin_convertvector(std::bit_cast<Wide>(b), Wider);
    const Wider v = (one * (256 - share) + two * share + 0x8000) >> 16;
    return std::bit_cast<u32>(__builtin_convertvector(v, u8 __attribute__((vector_size(4)))));
}

// Draws what of a picture is in the canvas' part.
void put(Canvas& cv, const Picture& p) {
    const Rect r = intersect(p.at, cv.part);
    if (r.empty()) return;
    auto [x0, y0, x1, y1] = r;
    if (p.inverts) {  // as a text cursor does it
        for (i32 y = y0; y < y1; ++y)
            for (i32 x = x0; x < x1; ++x) cv.px[size_t(y) * cv.w + x] ^= scaled(p.colour, u32(p.opacity * 256)) & 0xFFFFFF;
        return;
    }
    const Frame plain_colour{1, 1, {}, nullptr, reinterpret_cast<const u8*>(&p.colour)};
    const Frame& f = p.frame ? *p.frame : plain_colour;
    const auto& [l, t, right, bottom] = p.to;
    const Box &from = p.from, &to = p.to;
    const Matrix& m = p.m;
    float w = right - l, h = bottom - t, det = m.det();
    u32 k = static_cast<u32>(std::lround(std::min(p.opacity, 1.f) * 256)), solid = f.opaque ? 0xFF000000 : 0;
    float sx = (from.r - from.l) / w, sy = (from.b - from.t) / h;
    const bool tinted = p.frame && p.colour;
    auto shown = [&](u32 v) { return tinted ? scaled(p.colour, ((v >> 24) * k + 127) / 255) : k == 256 ? v : scaled(v, k); };
    auto sample = [&](u32 v) { return shown(v | solid); };
    if (i32 dx, dy; plain(p, dx, dy)) {
        x0 = std::max(x0, -dx), x1 = std::min(x1, f.width - dx), y0 = std::max(y0, -dy), y1 = std::min(y1, f.height - dy);
        for (i32 y = y0; y < y1; ++y) {
            if (x0 >= x1) break;
            const u32* s = cv.read(f, y + dy, x0 + dx, x1 - x0);
            u32* d = cv.px + size_t(y) * cv.w + x0;
            if (k == 256) over_row(d, s, x1 - x0, solid);
            else
                for (i32 x = 0; x < x1 - x0; ++x) d[x] = over_one(scaled(s[x] | solid, k), d[x]);
        }
        return;
    }
    const Between across{from.l, from.r, f.width}, down{from.t, from.b, f.height};
    if (p.smooth && m.flat() && m.b == 0 && m.c == 0) {  // upright: a row is stretched once, and each one of the window is two of them
        cv.share.resize(size_t(cv.w));
        for (auto& one : cv.mixed) one.resize(size_t(cv.w) * 4);
        for (i32 x = x0; x < x1; ++x) {
            const float u = (float(x) + .5f - m.x) / m.a - to.l;
            const i32 px = across.at(from.l + u * sx, cv.share[size_t(x)]);
            cv.column[size_t(x)] = !p.beyond && (u < 0 || u >= w) ? -1 : px;
        }
        i32 has[2]{-1, -1};
        auto stretched = [&](i32 py, int other) {  // never in the place of the other one that is needed
            const int at = has[0] == py ? 0 : has[1] == py ? 1 : 1 - other;
            if (has[at] == py) return at;
            const u32* s = f.row(has[at] = py);
            u16* out = cv.mixed[at].data();
            for (i32 x = x0; x < x1; ++x, out += 4) {
                const i32 px = cv.column[size_t(x)];
                const u64 v = px < 0 ? 0 : mix(s[px] | solid, s[across.next(px)] | solid, cv.share[size_t(x)]);
                std::memcpy(out, &v, 8);
            }
            return at;
        };
        for (i32 y = y0; y < y1; ++y) {
            const float v = (float(y) + .5f - m.y) / m.d - to.t;
            if (!p.beyond && (v < 0 || v >= h)) continue;
            u32 share;
            const i32 py = down.at(from.t + v * sy, share), next = down.next(py);
            const int a = stretched(py, has[0] == next ? 0 : 1), b = stretched(next, a);
            u32* const line = cv.line.data() + x0;
            mix(line, cv.mixed[a].data(), cv.mixed[b].data(), share, size_t(x1 - x0));
            if (f.rgba) swap_rb_row(line, line, x1 - x0, 0);
            if (k != 256 || tinted)
                for (i32 x = 0; x < x1 - x0; ++x) line[x] = shown(line[x]);
            over_row(cv.px + size_t(y) * cv.w + x0, line, x1 - x0);
        }
        return;
    }
    if (m.flat() && m.b == 0 && m.c == 0 && !p.beyond) {  // upright: a row is stretched once, for all that show it
        for (i32 x = x0; x < x1; ++x) {
            const float u = (float(x) + .5f - m.x) / m.a - to.l;
            const i32 px = i32(from.l + u * sx);
            cv.column[size_t(x)] = u < 0 || u >= w || px < 0 || px >= f.width ? -1 : px;
        }
        for (i32 y = y0, last = -1; y < y1; ++y) {
            const float v = (float(y) + .5f - m.y) / m.d - to.t;
            const i32 py = i32(from.t + v * sy);
            if (v < 0 || v >= h || py < 0 || py >= f.height) continue;
            if (py != last) {
                const u32* s = cv.read(f, last = py, 0, f.width);
                for (i32 x = x0; x < x1; ++x) {
                    const i32 px = cv.column[size_t(x)];
                    cv.line[size_t(x)] = px < 0 ? 0 : sample(s[px]);
                }
            }
            over_row(cv.px + size_t(y) * cv.w + x0, cv.line.data() + x0, x1 - x0);
        }
        return;
    }
    // From the window back to the picture, and how far away that is.
    const Matrix in{(m.d * m.r - m.q * m.y) / det, (m.p * m.y - m.b * m.r) / det, (m.q * m.x - m.c * m.r) / det, (m.a * m.r - m.p * m.x) / det,
                    (m.c * m.y - m.d * m.x) / det, (m.b * m.x - m.a * m.y) / det, (m.b * m.q - m.p * m.d) / det, (m.p * m.c - m.a * m.q) / det,
                    (m.a * m.d - m.b * m.c) / det};
    const Cut shape{seen_from({{l, t}, {right, t}, {right, bottom}, {l, bottom}}, m), nullptr};
    for (i32 y = y0; y < y1; ++y) {
        i32 a = x0, b = x1;
        if (!p.beyond) shape.row(y, a, b);
        if (p.smooth && m.flat()) {  // along straight lines through the frame
            const double X = double(a) + .5, Y = double(y) + .5;
            i64 u = i64(std::floor((double(from.l) + ((X * in.a + Y * in.c + in.x) / in.r - l) * sx - .5) * 65536));
            i64 v = i64(std::floor((double(from.t) + ((X * in.b + Y * in.d + in.y) / in.r - t) * sy - .5) * 65536));
            const i64 du = std::llround(double(in.a) / in.r * sx * 65536), dv = std::llround(double(in.b) / in.r * sy * 65536);
            for (u32* d = cv.px + size_t(y) * cv.w + a; a < b; ++a, ++d, u += du, v += dv) {
                u32 right_of, below;
                const i32 px = across.at(u, right_of), py = down.at(v, below), nx = across.next(px);
                const u32 *one = f.row(py), *two = f.row(down.next(py));
                u32 s = mix(mix(one[px] | solid, one[nx] | solid, right_of), mix(two[px] | solid, two[nx] | solid, right_of), below);
                if (f.rgba) swap_rb_row(&s, &s, 1, 0);
                *d = over_one(shown(s), *d);
            }
        }
        for (i32 x = a; x < b; ++x) {
            const float X = float(x) + .5f, Y = float(y) + .5f, W = X * in.p + Y * in.q + in.r;
            if (!(std::fabs(W) > 1e-9f)) continue;
            const float u = std::clamp((X * in.a + Y * in.c + in.x) / W - l, 0.f, w), v = std::clamp((X * in.b + Y * in.d + in.y) / W - t, 0.f, h);
            u32 s;
            if (p.smooth) {
                u32 right_of, below;
                const i32 px = across.at(from.l + u * sx, right_of), py = down.at(from.t + v * sy, below), nx = across.next(px);
                const u32 *one = f.row(py), *two = f.row(down.next(py));
                s = mix(mix(one[px] | solid, one[nx] | solid, right_of), mix(two[px] | solid, two[nx] | solid, right_of), below);
                if (f.rgba) swap_rb_row(&s, &s, 1, 0);
            } else {
                const i32 px = std::min(i32(from.l + u * sx), i32(std::ceil(from.r)) - 1);
                const i32 py = std::min(i32(from.t + v * sy), i32(std::ceil(from.b)) - 1);
                if (px < 0 || py < 0 || px >= f.width || py >= f.height) continue;
                s = *cv.read(f, py, px, 1) | solid;
            }
            s = shown(s);
            u32& d = cv.px[size_t(y) * cv.w + x];
            d = over_one(s, d);
        }
    }
}

// The same in a shape: what is outside of it stays as it was.
template <typename F>
void put_within(Canvas& cv, const Picture& p, F&& put) {
    const Rect r = intersect(p.at, cv.part);
    if (r.empty()) return;
    std::vector<u32> before;
    if (p.cut->softly()) {  // at its edges it is a mixture with what was there
        const size_t n = size_t(r.width());
        for (i32 y = r.top; y < r.bottom; ++y) before.insert(before.end(), cv.px + size_t(y) * cv.w + r.left, cv.px + size_t(y) * cv.w + r.right);
        put();
        for (i32 y = r.top; y < r.bottom; ++y) {
            i32 a = r.left, b = r.right;
            p.cut->inner(y, a, b);
            for (i32 x = r.left; x < r.right; ++x) {
                if (x == a) x = b;
                if (x >= r.right) break;
                const u32 was = before[size_t(y - r.top) * n + size_t(x - r.left)];
                const u32 share = u32(std::lround(p.cut->cover(float(x) + .5f, float(y) + .5f) * 256));
                u32& now = cv.px[size_t(y) * cv.w + x];
                const u64 v = mix(was, now, share) + 0x0080008000800080ull;
                now = u32(v >> 8 & 0xFF) | u32(v >> 16 & 0xFF00) | u32(v >> 24 & 0xFF0000) | u32(v >> 32 & 0xFF000000);
            }
        }
        return;
    }
    auto outside = [&](auto&& f) {
        for (i32 y = r.top; y < r.bottom; ++y) {
            i32 a = r.left, b = r.right;
            p.cut->row(y, a, b);
            u32* const row = cv.px + size_t(y) * cv.w;
            a = std::min(a, r.right), b = std::clamp(b, a, r.right);
            f(row + r.left, row + a), f(row + b, row + r.right);
        }
    };
    outside([&](u32* a, u32* b) { before.insert(before.end(), a, b); });
    put();
    outside([&, at = before.data()](u32* a, u32* b) mutable { std::copy_n(at, b - a, a), at += b - a; });
}

void put_all(Canvas& cv, const std::vector<Picture>& all, size_t first = 0);

// A filter can make colours that are brighter than their alpha allows.
u32 over_bright(u32 s, u32 d) {
    const u32 a = s >> 24, all = a + div255_round((d >> 24) * (255 - a));
    u32 out = all << 24;
    for (int c = 0; c < 24; c += 8) out |= std::min((s >> c & 0xFF) + div255_round((d >> c & 0xFF) * (255 - a)), all) << c;
    return out;
}

// What is drawn in a rectangle, by itself.
template <typename F>
Image aside(Canvas& cv, const Rect& r, F&& draw) {
    Image was = Image::of(r), is = Image::of(r);
    if (r.empty()) return is;
    const Rect part = std::exchange(cv.part, r);
    const size_t n = size_t(r.width());
    auto row = [&](i32 y) { return cv.px + size_t(y) * cv.w + r.left; };
    for (i32 y = r.top; y < r.bottom; ++y) std::copy_n(row(y), n, was.row(y)), std::fill_n(row(y), n, 0);
    draw();
    for (i32 y = r.top; y < r.bottom; ++y) std::copy_n(row(y), n, is.row(y)), std::copy_n(was.row(y), n, row(y));
    cv.part = part;
    return is;
}
// Puts a picture that is made by a filter over what is there. k: its opacity, of 256.
void lay(Canvas& cv, const Image& made, const Rect& where, u32 k) {
    const Rect q = intersect(where, made.at);
    for (i32 y = q.top; y < q.bottom && q.right > q.left; ++y) {
        const u32* const s = made.row(y) + (q.left - made.at.left);
        u32* const d = cv.px + size_t(y) * cv.w + q.left;
        for (i32 x = 0; x < q.width(); ++x) d[x] = over_bright(scaled(s[x], k), d[x]);
    }
}
Image filtered(Canvas& cv, const Filtered& f, const Image& group) {
    std::vector<Image> in;
    for (const auto& i : f.in) {
        if (i.other) in.push_back(filtered(cv, *i.other, group));
        else if (!i.pictures.empty()) in.push_back(aside(cv, i.at, [&] { put_all(cv, i.pictures); }));
        else in.push_back(group);
    }
    return f.filter.run(std::move(in), f.x, f.y, {0, 0, cv.w, cv.h});
}

// The pictures of a group are put on nothing, and what they come to on what was there before.
void group(Canvas& cv, const Picture& p) {
    if (p.kind == Picture::kBegin && p.filter) cv.parts.push_back(std::exchange(cv.part, p.at));
    const Rect r = p.filter ? cv.part : intersect(p.at, cv.part);
    const size_t n = r.empty() ? 0 : size_t(r.width());
    if (p.kind == Picture::kBegin) cv.under.push_back({Image::of(r), p.opacity, p.filter != nullptr});
    Image& under = cv.under.back().was;
    const u32 k = static_cast<u32>(std::lround(p.opacity * 256));
    Image made;
    if (p.filter) made = Image::of(r);
    for (i32 y = r.top; n && y < r.bottom; ++y) {
        u32 *const row = cv.px + size_t(y) * cv.w + r.left, *const saved = under.row(y);
        if (p.kind == Picture::kBegin) {
            std::copy_n(row, n, saved), std::fill_n(row, n, 0);
        } else if (p.filter) {
            std::copy_n(row, n, made.row(y)), std::copy_n(saved, n, row);
        } else {
            for (size_t x = 0; x < n; ++x) row[x] = scaled(row[x], k);
            over_row(saved, row, i32(n)), std::copy_n(saved, n, row);
        }
    }
    if (p.kind == Picture::kBegin) return;
    cv.under.pop_back();
    if (!p.filter) return;
    cv.part = cv.parts.back(), cv.parts.pop_back();
    made = filtered(cv, *p.filter, made);
    auto put = [&] { lay(cv, made, intersect(p.at, cv.part), k); };
    p.cut ? put_within(cv, p, put) : put();
}

// What is behind a visual, in the pixels of its brush: what is drawn in the window by now, with what the groups that it is in are in
// front of, and below all of it what the window shows by itself. Outside of the window there is nothing.
Image seen_behind(Canvas& cv, const Rect& at, const Matrix& m) {
    Image out = Image::of(at);
    if (m.a == 1 && !m.b && !m.c && m.d == 1 && cv.under.empty()) {  // as nearly always
        const i32 dx = i32(std::floor(m.x + .5f)), dy = i32(std::floor(m.y + .5f));
        const Rect r = intersect({at.left + dx, at.top + dy, at.right + dx, at.bottom + dy}, cv.window);
        for (i32 y = r.top; y < r.bottom && r.right > r.left; ++y) {
            const u32* const s = cv.px + size_t(y) * size_t(cv.w);
            const u32* const o = cv.own ? cv.own->row(y) - cv.own->at.left : nullptr;
            u32* const d = out.row(y - dy) - at.left - dx;
            for (i32 x = r.left; x < r.right; ++x) d[x] = o && s[x] >> 24 != 255 ? over_one(s[x], o[x]) : s[x];
        }
        return out;
    }
    for (i32 j = at.top; j < at.bottom; ++j)
        for (i32 i = at.left; i < at.right; ++i) {
            const float u = float(i) + .5f, v = float(j) + .5f;
            const i32 x = i32(std::floor(u * m.a + v * m.c + m.x)), y = i32(std::floor(u * m.b + v * m.d + m.y));
            if (x < cv.window.left || x >= cv.window.right || y < cv.window.top || y >= cv.window.bottom) continue;  // nothing
            u32 p = cv.px[size_t(y) * cv.w + x];
            bool alone = false;
            for (size_t k = cv.under.size(); k-- && !(alone = cv.under[k].alone);) {
                const auto& [was, opacity, _] = cv.under[k];
                if (x < was.at.left || x >= was.at.right || y < was.at.top || y >= was.at.bottom) continue;
                p = over_one(scaled(p, u32(std::lround(opacity * 256))), was.row(y)[x - was.at.left]);
            }
            if (cv.own && !alone) p = over_one(p, cv.own->row(y)[x - cv.own->at.left]);
            out.row(j)[i - at.left] = p;
        }
    return out;
}

// The wallpaper, blurred: one pixel for a square of so many, as it is the same nearly everywhere around it.
constexpr i32 kCoarse = 16;
struct Wallpaper {
    Image raw;
    std::shared_ptr<const Image> soft;
    // A few pixels tell enough of it. True: it is not the one that it was.
    bool look() {
        const Display& d = display();
        const i32 w = d.w, h = d.h;
        Image now = Image::of({0, 0, (w + kCoarse - 1) / kCoarse, (h + kCoarse - 1) / kCoarse});
        const u32* const from = gp<u32>(d.background);
        if (!d.background || u64(w) * u64(h) * 4 > d.background_size) return false;
        for (i32 y = 0; y < now.at.bottom; ++y)
            for (i32 x = 0; x < now.at.right; ++x) {
                u32 n = 0, sum[3]{};
                for (i32 j = y * kCoarse + 2; j < std::min((y + 1) * kCoarse, h); j += 4)
                    for (i32 i = x * kCoarse + 2; i < std::min((x + 1) * kCoarse, w); i += 4, ++n)
                        for (i32 c = 0; c < 3; ++c) sum[c] += from[size_t(j) * size_t(w) + size_t(i)] >> c * 8 & 0xFF;
                u32& p = now.row(y)[x] = 0xFF000000;
                for (i32 c = 0; n && c < 3; ++c) p |= (sum[c] + n / 2) / n << c * 8;
            }
        if (same_place(now.at, raw.at) && now.px == raw.px) return false;
        raw = std::move(now), soft = std::make_shared<const Image>(blurred(raw, 120.f / kCoarse, raw.at));
        return true;
    }
    static u32 at(const Image& soft, i32 x, i32 y) {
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
};
Wallpaper& wallpaper() {  // under the lock of the channels
    static auto& w = *new Wallpaper;
    return w;
}

// What is below the window, or the wallpaper, in the pixels of a brush. However the visual is turned, it is as it is on the screen. It
// is never transparent: where nothing may be seen, it is black.
Image seen_outside(const Canvas& cv, const Brushed& b, const Brushed::Source& s, const Matrix& m) {
    constexpr float kBelow = 30;
    Image out = Image::of(s.at), soft;
    const Box q = moved({float(s.at.left), float(s.at.top), float(s.at.right), float(s.at.bottom)}, m);
    if (s.of == Brushed::Source::kBelow && !b.below.px.empty())
        soft = blurred(b.below, kBelow, {i32(std::floor(q.l)) - 1, i32(std::floor(q.t)) - 1, i32(std::ceil(q.r)) + 1, i32(std::ceil(q.b)) + 1});
    if (!soft.px.empty() && m.a == 1 && !m.b && !m.c && m.d == 1) {  // as nearly always
        const Rect r = intersect(soft.at, offset(s.at, i32(std::floor(m.x + .5f)), i32(std::floor(m.y + .5f))));
        if (r.width() == s.at.width() && r.height() == s.at.height()) {
            for (i32 j = 0; j < r.height(); ++j) {
                const u32* const from = soft.row(r.top + j) + (r.left - soft.at.left);
                u32* const to = out.row(s.at.top + j);
                for (i32 i = 0; i < r.width(); ++i) to[i] = from[i] | 0xFF000000;
            }
            return out;
        }
    }
    for (i32 j = s.at.top; j < s.at.bottom; ++j)
        for (i32 i = s.at.left; i < s.at.right; ++i) {
            const float u = float(i) + .5f, v = float(j) + .5f;
            const i32 x = i32(std::floor(u * m.a + v * m.c + m.x)), y = i32(std::floor(u * m.b + v * m.d + m.y));
            u32& p = out.row(j)[i - s.at.left] = 0xFF000000;
            if (s.of == Brushed::Source::kWallpaper) {
                if (b.wall) p = Wallpaper::at(*b.wall, x + cv.x, y + cv.y);
            } else if (x >= soft.at.left && x < soft.at.right && y >= soft.at.top && y < soft.at.bottom) {
                p |= soft.row(y)[x - soft.at.left];
            }
        }
    return out;
}

// What an effect brush makes of its sources, where the visual is.
void make(Canvas& cv, const Picture& p) {
    Brushed& b = *p.brushed;
    std::vector<Image> from;
    for (const auto& s : b.from) {
        if (s.of != Brushed::Source::kPictures) {
            from.push_back(s.of == Brushed::Source::kWindow ? seen_behind(cv, s.at, p.m) : seen_outside(cv, b, s, p.m));
            continue;
        }
        Image now = Image::of(s.at);
        Canvas own{now.px.data(), s.at.width(), s.at.height(), cv.now};
        own.part = {0, 0, own.w, own.h};
        if (!s.at.empty()) put_all(own, s.pictures);
        from.push_back(std::move(now));
    }
    Image made = b.effect.nodes.empty() ? std::move(from[0]) : b.effect.run(from, b.at, b.across, b.down);
    b.made_at = made.at;
    b.made = std::make_shared<const Frame>(Frame{.width = made.at.width(), .height = made.at.height(), .pixels = std::move(made.px)});
}
void brushed(Canvas& cv, const Picture& p) {
    Brushed& b = *p.brushed;
    if (!b.made) make(cv, p);
    if (b.made_at.empty()) return;
    auto over = [](u32 c) { return std::max({c & 0xFF, c >> 8 & 0xFF, c >> 16 & 0xFF}) > c >> 24; };
    const bool bright = std::any_of(b.made->pixels.begin(), b.made->pixels.end(), over);  // colours that there are not with that alpha
    Picture now = p;
    now.brushed = nullptr;
    const auto [l, t, r, d] = b.made_at;
    now.from = {p.to.l - float(l), p.to.t - float(t), p.to.r - float(l), p.to.b - float(t)};
    now.frame = b.made;
    if (!b.sees_outside() || b.sees(Brushed::Source::kWindow)) b.made = nullptr;
    auto put_it = [&] {
        if (!bright) return put(cv, now);
        const Rect at = intersect(p.at, cv.part);
        lay(cv, aside(cv, at, [&] { put(cv, now); }), at, 256);
    };
    p.cut ? put_within(cv, p, put_it) : put_it();
}

void put_all(Canvas& cv, const std::vector<Picture>& all, size_t first) {
    for (size_t i = first; i < all.size(); ++i) {
        const Picture& p = all[i];
        if (p.kind == Picture::kShown && p.brushed) {
            if (!intersect(p.at, cv.part).empty()) brushed(cv, p);
            continue;
        }
        if (p.kind == Picture::kShown) {
            p.cut ? put_within(cv, p, [&] { put(cv, p); }) : put(cv, p);
            continue;
        }
        if (p.kind == Picture::kBegin && p.filter) {  // all of it is needed, or nothing
            size_t end = i;
            while (all[end].kind != Picture::kEnd || all[end].filter != p.filter) ++end;
            if (intersect(all[end].at, cv.part).empty()) {
                i = end;
                continue;
            }
        }
        group(cv, p);
    }
}

// w and h: the size of what is transformed.
Matrix transform_of(const Resource& t, Canvas& cv, float w, float h, int depth = 0) {
    auto n = [&](u32 k, float d = 0) { return cv.of(t, k, d); };
    switch (t.type) {
    case kTranslate: return {1, 0, 0, 1, n(1), n(2)};
    case kScale: {
        float sx = n(1, 1), sy = n(2, 1), cx = n(3), cy = n(4);
        return {sx, 0, 0, sy, cx - cx * sx, cy - cy * sy};
    }
    case kRotate: {
        float r = n(1) * 3.14159265f / 180, cx = n(2), cy = n(3), c = std::cos(r), s = std::sin(r);
        return {c, s, -s, c, cx - cx * c + cy * s, cy - cx * s - cy * c};
    }
    case kSkew: {
        const float x = std::tan(n(1) * 3.14159265f / 180), y = std::tan(n(2) * 3.14159265f / 180);
        return {1, y, x, 1, -n(4) * x, -n(3) * y};
    }
    case kMatrix: {
        float f[6]{1, 0, 0, 1, 0, 0};
        t.vector(matrix::Buffer, f);
        return {n(1, f[0]), n(2, f[1]), n(3, f[2]), n(4, f[3]), n(5, f[4]), n(6, f[5])};
    }
    case kGroup: {
        Matrix all;
        if (auto l = t.lists.find(1); l != t.lists.end() && depth < 16)
            for (auto& one : l->second)
                if (one) all = all.then(transform_of(*one, cv, w, h, depth + 1));
        return all;
    }
    }
    return {};
}

// In three dimensions, by rows, for a point as a row before it.
struct Space {
    float f[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Space() = default;
    Space(const Matrix& m) : f{m.a, m.b, 0, m.p, m.c, m.d, 0, m.q, 0, 0, 1, 0, m.x, m.y, 0, m.r} {}
    static Space move(float x, float y, float z) {
        Space o;
        return o.f[12] = x, o.f[13] = y, o.f[14] = z, o;
    }
    static Space scale(float x, float y, float z) {
        Space o;
        return o.f[0] = x, o.f[5] = y, o.f[10] = z, o;
    }
    static Space nothing() {
        Space o;
        return std::fill(o.f, o.f + 16, 0.f), o;
    }
    // By an angle around an axis.
    static Space turn(float r, float x, float y, float z) {
        const float length = std::sqrt(x * x + y * y + z * z), c = std::cos(r), s = std::sin(r), k = 1 - c;
        if (!(length > 0)) return nothing();
        x /= length, y /= length, z /= length;
        Space o;
        const float rows[3][3]{{x * x * k + c, x * y * k + z * s, x * z * k - y * s},
                               {x * y * k - z * s, y * y * k + c, y * z * k + x * s},
                               {x * z * k + y * s, y * z * k - x * s, z * z * k + c}};
        for (int i = 0; i < 9; ++i) o.f[i / 3 * 4 + i % 3] = rows[i / 3][i % 3];
        return o;
    }
    Space then(const Space& n) const {
        Space o;
        for (int i = 0; i < 16; ++i) {
            const float *a = f + i / 4 * 4, *b = n.f + i % 4;
            o.f[i] = a[0] * b[0] + a[1] * b[4] + a[2] * b[8] + a[3] * b[12];
        }
        return o;
    }
    // Of what is flat before it, and flat again behind it.
    Matrix flat() const {
        Matrix m{f[0], f[1], f[4], f[5], f[12], f[13], f[3], f[7], f[15]};
        if (m.p == 0 && m.q == 0 && m.r > 0) m = {m.a / m.r, m.b / m.r, m.c / m.r, m.d / m.r, m.x / m.r, m.y / m.r};
        return m;
    }
    // Whether one looks at the back of what is flat before it. What is only mirrored is seen from the front.
    bool from_behind() const {
        double all = 0;
        for (int i = 0; i < 4; ++i) {  // along the row of z: the others, without its column i
            double m[3][3];
            for (int r = 0; r < 3; ++r)
                for (int k = 0; k < 3; ++k) m[r][k] = f[(r < 2 ? r : 3) * 4 + k + (k >= i)];
            const double d = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                             m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            all += (i % 2 ? -1 : 1) * double(f[8 + i]) * d;
        }
        const Matrix m{f[0], f[1], f[4], f[5], f[12], f[13], f[3], f[7], f[15]};
        return all * double(m.det()) < 0;
    }
};
Space space_of(const Resource& t, Canvas& cv, float w, float h, int depth = 0) {
    auto n = [&](u32 k, float d = 0) { return cv.of(t, k, d); };
    Space o;
    auto around = [&](u32 k) {  // the centre
        for (u32 i = 0; i < 3; ++i) {
            const float c = n(k + i);
            o.f[12 + i] = c;
            for (u32 j = 0; j < 3; ++j) o.f[12 + i] -= n(k + j) * o.f[j * 4 + i];
        }
    };
    switch (t.type) {
    case kMove3: o.f[12] = n(1), o.f[13] = n(2), o.f[14] = n(3); break;
    case kScale3: o.f[0] = n(1, 1), o.f[5] = n(2, 1), o.f[10] = n(3, 1), around(4); break;
    case kTurn3:
        o = Space::turn(n(1) * 3.14159265f / 180, n(2), n(3), n(4, 1));  // around nothing: nothing is seen
        if (o.f[15]) around(5);
        break;
    case kTransform: {
        float anchor[2]{}, centre[3]{}, scale[3]{1, 1, 1}, axis[3]{0, 0, 1}, q[4]{0, 0, 0, 1};
        t.vector(turn::Anchor, anchor), t.vector(turn::Centre, centre), t.vector(turn::Scale, scale), t.vector(turn::Axis, axis);
        t.vector(turn::Matrix, o.f), t.vector(turn::Orientation, q);
        o = o.then(Space::move(-anchor[0] * w - centre[0], -anchor[1] * h - centre[1], -centre[2])).then(Space::scale(scale[0], scale[1], scale[2]));
        if (const float r = n(turn::Angle)) o = o.then(Space::turn(r, axis[0], axis[1], axis[2]));
        if (const float s = std::hypot(q[0], q[1], q[2])) o = o.then(Space::turn(2 * std::atan2(s, q[3]), q[0], q[1], q[2]));
        o = o.then(Space::move(centre[0], centre[1], centre[2]));
        break;
    }
    case kMatrix3:
        t.vector(matrix::Buffer3, o.f);
        for (u32 i = 0; i < 16; ++i) o.f[i] = n(i + 1, o.f[i]);
        break;
    case kGroup3:
        if (auto l = t.lists.find(1); l != t.lists.end() && depth < 16)
            for (auto& one : l->second)
                if (one) o = o.then(space_of(*one, cv, w, h, depth + 1));
        break;
    default: return transform_of(t, cv, w, h);
    }
    return o;
}

// The outline of a rectangle with round corners, or of its one corner `only`. An arc is a Bézier curve, and that
// is straight pieces, halved until they are about a third of a pixel away from it: Windows draws the same pixels.
std::vector<Cut::Point> outline(const Box& b, const float (&radii)[8], const Matrix& m, int only = -1) {
    std::vector<Cut::Point> out;
    auto corner = [&](int i, float x, float y, float sx, float sy, bool x_first) {
        const float rx = radii[i * 2], ry = radii[i * 2 + 1];
        if (!(rx > 0 && ry > 0) || (only >= 0 && only != i)) return out.push_back({x, y});
        auto along = [](float k) { return (3 * (1 - k) * (1 - .55228475f) + k) * k * k; };
        auto at = [&](float k) { return Cut::Point{x + sx * rx * along(k), y + sy * ry * along(1 - k)}; };  // 0: at the upright side
        auto arc = [&](auto& self, float from, float to, int depth) -> void {
            const Cut::Point a = at(from), c = at(to), mid = at((from + to) / 2);
            auto p = seen_from({a, c, mid, {(a.x + c.x) / 2, (a.y + c.y) / 2}}, m);
            if (depth < 8 && p.size() == 4 && std::hypot(p[2].x - p[3].x, p[2].y - p[3].y) > .35f) {
                self(self, from, (from + to) / 2, depth + 1);
                return self(self, (from + to) / 2, to, depth + 1);
            }
            out.push_back(c);
        };
        out.push_back(at(x_first ? 1.f : 0.f));
        x_first ? arc(arc, 1, 0, 0) : arc(arc, 0, 1, 0);
    };
    corner(0, b.l, b.t, 1, 1, false), corner(1, b.r, b.t, -1, 1, true), corner(3, b.r, b.b, -1, -1, false), corner(2, b.l, b.b, 1, -1, true);
    return out;
}

// What is seen of a visual by its clip.
void cut(Canvas& cv, const Box& b, const float (&radii)[8], const Matrix& m, Box& clip) {
    bool round = false;
    for (int i = 0; i < 4; ++i) round |= radii[i * 2] > 0 && radii[i * 2 + 1] > 0;
    const bool upright = !round && m.flat() && ((m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0));  // its edges are never soft
    Box all = moved(b, m);
    if (cv.soft && !upright) all = {all.l - .5f, all.t - .5f, all.r + .5f, all.b + .5f};
    if (clip = within(clip, all); clip.empty() || upright) return;
    auto add = [&](const Box& b, int only) { cv.cut = std::make_shared<const Cut>(Cut{seen_from(outline(b, radii, m, only), m), cv.cut, cv.soft}); };
    const float w = b.r - b.l, h = b.b - b.t;
    if (!round || (radii[0] + radii[2] <= w && radii[4] + radii[6] <= w && radii[1] + radii[5] <= h && radii[3] + radii[7] <= h)) return add(b, -1);
    // Corners that meet: each by itself, with as much room as it takes.
    for (int i = 0; i < 4; ++i) {
        const float x = std::max(w, radii[i * 2]), y = std::max(h, radii[i * 2 + 1]);
        add({i & 1 ? b.r - x : b.l, i & 2 ? b.b - y : b.t, i & 1 ? b.r : b.l + x, i & 2 ? b.b : b.t + y}, i);
    }
}

// Calls f(frame, rectangle of the surface, matrix from there into the frame) for all there is of a surface.
template <typename F>
void pieces(const Resource& r, F&& f) {
    auto frame = [](const Resource* t) {
        auto s = t ? as<Surface>(t->object) : nullptr;
        return s ? s->get() : nullptr;
    };
    if (r.type == kSurfaceRef) {
        if (auto all = frame(&r)) f(all, Box{0, 0, float(all->width), float(all->height)}, Matrix{});
        return;
    }
    // A drawn one: 60 bytes, then 144 for each texture {.., 16: where its rectangles are, how many, .., 40: which it is}, then 148 for
    // each rectangle {where it is, .., 64: the matrix into the texture, 0 to 1}.
    u32 n = 0;
    const u8* p = r.bytes(drawn::Section, drawn::Offset, drawn::Size, n);
    auto textures = r.lists.find(drawn::Textures);
    if (!p || textures == r.lists.end()) return;
    auto word = [&](u64 at) {
        u32 w = 0;
        if (at + 4 <= n) std::memcpy(&w, p + at, 4);
        return w;
    };
    const u64 rectangles = 60 + u64(word(16));
    for (u64 g = 60; g < rectangles && g < n; g += 144) {
        const u32 which = word(g + 40);
        auto t = which < textures->second.size() ? frame(textures->second[which].get()) : nullptr;
        for (u32 i = 0; t && i < word(g + 20); ++i) {
            const u64 at = rectangles + word(g + 16) + u64(i) * 148;
            if (at + 148 > n) return;
            Box where;
            Matrix into;
            std::memcpy(&where, p + at, sizeof where);
            std::memcpy(&into, p + at + 64, 6 * sizeof(float));
            f(t, where, into.then({float(t->width), 0, 0, float(t->height), 0, 0}));
        }
    }
}

// Draws `part` of a surface at `to`.
void surface(Canvas& cv, const Resource& r, const Box& part, const Box& to, const Matrix& m, const Box& clip, float opacity) {
    const float x = (to.r - to.l) / (part.r - part.l), y = (to.b - to.t) / (part.b - part.t);
    const Matrix place{x, 0, 0, y, to.l - part.l * x, to.t - part.t * y};
    pieces(r, [&](const std::shared_ptr<Frame>& f, const Box& where, const Matrix& into) {
        const Box q = within(where, part);
        if (!q.empty()) picture(cv, {.frame = f, .from = moved(q, into), .to = moved(q, place), .m = m, .clip = clip, .opacity = opacity});
    });
}

void paint(Canvas& cv, const Resource& b, float w, float h, const Matrix& m, const Box& clip, float opacity, bool inverts);

// The same with an effect brush, or one that shows what is outside of the window.
void paint_effect(Canvas& cv, const Resource& b, float w, float h, const Matrix& m, const Box& clip, float opacity) {
    const bool plain = b.type != kEffectBrush;
    auto l = plain ? nullptr : b.ref(effects::List), values = plain ? nullptr : b.ref(effects::Values);
    u32 n = 0;
    const u8* p = l ? l->bytes(list::Section, list::Offset, list::Size, n) : nullptr;
    auto out = std::make_shared<Brushed>();
    Effect& e = out->effect;
    if (!m.flat() || (!plain && (!p || !e.read({p, n})))) return;
    for (u32 i = 0; values && i < e.names.size(); ++i)
        if (auto v = values->buffers.find(i); v != values->buffers.end()) {
            std::vector<float> now(v->second.size() / 4);
            std::memcpy(now.data(), v->second.data(), now.size() * 4);
            const u32 type = e.names[i].type, count = type == 0x12 ? 1 : type == 0x23 ? 2 : type == 0x34 ? 3 : type == 0x68 ? 6 : 4;
            e.set(i, std::span(now).first(std::min(now.size(), size_t(count))));
        }
    // In pixels as large as the window's, whatever turns them.
    const float across = out->across = std::hypot(m.a, m.b), down = out->down = std::hypot(m.c, m.d);
    if (!(across > 1e-4f && down > 1e-4f)) return;
    const Matrix turned{m.a / across, m.b / across, m.c / down, m.d / down, m.x, m.y};
    const float det = turned.a * turned.d - turned.b * turned.c;
    if (!(std::fabs(det) > 1e-4f)) return;
    const Matrix back{turned.d / det, -turned.b / det, -turned.c / det, turned.a / det, (m.y * turned.c - m.x * turned.d) / det,
                      (m.x * turned.b - m.y * turned.a) / det};
    auto around = [](const Box& q) { return Rect{i32(std::floor(q.l)), i32(std::floor(q.t)), i32(std::ceil(q.r)), i32(std::ceil(q.b))}; };
    const float reach = plain ? 0 : e.reach() * std::max(across, down) + 2;
    auto with = [&](Box q) { return Box{q.l - reach, q.t - reach, q.r + reach, q.b + reach}; };
    const Box all{0, 0, w * across, h * down};
    const Box seen = within(all, with(moved(clip, back)));  // no more of it than can be seen
    if (seen.empty() || seen.r - seen.l > 16384 || seen.b - seen.t > 16384) return;
    out->at = around(seen);
    out->visual = intersect(around(moved(all, turned)), cv.window);
    Rect behind;
    for (u32 i = 0; i < (plain ? 1 : e.sources); ++i) {
        Brushed::Source& s = out->from.emplace_back();
        s.at = out->at;
        const auto ref = plain ? nullptr : b.ref(effects::Source | i);
        const Resource* const of = plain ? &b : ref.get();
        if (!of) continue;
        if (of->type == kHostBrush || of->type == kWallpaperBrush) {
            s.of = of->type == kHostBrush ? Brushed::Source::kBelow : Brushed::Source::kWallpaper;
            continue;
        }
        if (of->type == kBackdropBrush) {
            s.of = Brushed::Source::kWindow;
            const Box q = moved({float(s.at.left), float(s.at.top), float(s.at.right), float(s.at.bottom)}, turned);
            behind = intersect(around(q), cv.window);
            continue;
        }
        const bool whole = e.whole(i);
        if (whole) s.at = around({0, 0, w, h});
        if (s.at.empty() || s.at.width() > 8192 || s.at.height() > 8192) return;
        Canvas own{nullptr, s.at.width(), s.at.height(), cv.now};
        own.smooth = cv.smooth;
        Matrix to{whole ? 1 : across, 0, 0, whole ? 1 : down, float(-s.at.left), float(-s.at.top)};
        paint(own, *of, w, h, to, {0, 0, float(own.w), float(own.h)}, 1, false);
        cv.moves |= own.moves;
        if (whole) {  // it goes on from where its picture ends
            Rect there;
            for (const Picture& k : own.all) there = unite(there, k.at);
            s.at = there;
            for (Picture& k : own.all) {
                k.m.x -= float(there.left), k.m.y -= float(there.top);
                k.clip = {0, 0, float(there.width()), float(there.height())};
                k.at = {k.at.left - there.left, k.at.top - there.top, k.at.right - there.left, k.at.bottom - there.top};
            }
        }
        s.pictures = std::move(own.all);
    }
    picture(cv, {.to = all, .m = turned, .clip = clip, .opacity = opacity, .brushed = out, .behind = behind});
}

// Paints a rectangle of that size with a brush. The clip is inside of it.
void paint(Canvas& cv, const Resource& b, float w, float h, const Matrix& m, const Box& clip, float opacity, bool inverts) {
    if (b.type == kEffectBrush || b.type == kHostBrush || b.type == kWallpaperBrush) return paint_effect(cv, b, w, h, m, clip, opacity);
    auto premultiply = [](const float (&q)[4]) {
        auto byte = [](float v) { return u32(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
        return byte(q[3]) << 24 | byte(q[0] * q[3]) << 16 | byte(q[1] * q[3]) << 8 | byte(q[2] * q[3]);
    };
    if (b.type == kMaskBrush) {
        // The mask's alpha multiplies the premultiplied source; its RGB does not affect the output.
        const auto source = b.ref(0), mask = b.ref(1);
        float rgba[4];
        if (!source || source->type != kColourBrush || !source->vector(colour::Rgba, rgba) || !mask || mask->type != kSurfaceBrush) return;
        const u32 tint = premultiply(rgba);
        if (!(tint >> 24)) return;
        const size_t first = cv.all.size();
        paint(cv, *mask, w, h, m, clip, opacity, false);
        for (size_t i = first; i < cv.all.size(); ++i) {
            cv.all[i].colour = tint;
            cv.all[i].opaque = false;
        }
        return;
    }
    const auto cut = b.type == kNineGrid ? b.ref(nine::Source) : nullptr;  // another brush, whose picture this one cuts up
    const Resource& of = cut ? *cut : b;
    const auto s = of.type == kSurfaceBrush ? of.ref(brush::Surface) : nullptr;
    float q[4]{};
    if (!s && !(of.type == kColourBrush && of.vector(colour::Rgba, q) && q[3] > 0)) return;
    const u32 one = premultiply(q);
    if (!s && inverts) return picture(cv, {.colour = one, .inverts = true, .to = clip, .clip = clip, .opacity = opacity});
    auto draw = [&](Box from, Box to) {
        if (const Box in = within(to, {0, 0, w, h}); !(in == to) && !in.empty()) {  // no more than the visual
            const float x = (from.r - from.l) / (to.r - to.l), y = (from.b - from.t) / (to.b - to.t);
            from = {from.l + (in.l - to.l) * x, from.t + (in.t - to.t) * y, from.r + (in.r - to.r) * x, from.b + (in.b - to.b) * y}, to = in;
        }
        if (s) surface(cv, *s, from, to, m, clip, opacity);
        else picture(cv, {.colour = one, .to = to, .m = m, .clip = clip, .opacity = opacity});
    };
    i32 from[4]{};
    if (s && !of.vector(brush::Part, from))
        pieces(*s, [&](const std::shared_ptr<Frame>&, const Box& all, const Matrix&) { from[2] = i32(all.r), from[3] = i32(all.b); });
    const Box part{float(from[0]), float(from[1]), float(from[2]), float(from[3])};
    if (cut) {  // corners as they are, edges stretched along the sides, the middle both ways
        const float l = cv.of(b, nine::Left), t = cv.of(b, nine::Top), r = cv.of(b, nine::Right), d = cv.of(b, nine::Bottom);
        const float fx[4]{part.l, part.l + l, part.r - r, part.r}, fy[4]{part.t, part.t + t, part.b - d, part.b};
        // Insets cut the source in its own pixels. Their four scales only change the widths drawn on the sprite.
        const float x[4]{0, l * cv.of(b, nine::LeftScale, 1), w - r * cv.of(b, nine::RightScale, 1), w};
        const float y[4]{0, t * cv.of(b, nine::TopScale, 1), h - d * cv.of(b, nine::BottomScale, 1), h};
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                if (i != 1 || j != 1 || !b.whole(nine::Hollow, 0)) draw({fx[i], fy[j], fx[i + 1], fy[j + 1]}, {x[i], y[j], x[i + 1], y[j + 1]});
        return;
    }
    if (!s) return draw({}, {0, 0, w, h});
    const float pw = part.r - part.l, ph = part.b - part.t;
    if (pw <= 0 || ph <= 0) return;
    float x = w / pw, y = h / ph;
    switch (b.whole(brush::Stretch, kUniform)) {
    case kNone: x = y = 1; break;
    case kUniform: x = y = std::min(x, y); break;
    case kUniformToFill: x = y = std::max(x, y); break;
    }
    const float left = (w - pw * x) * cv.of(b, brush::AlignX, .5f), top = (h - ph * y) * cv.of(b, brush::AlignY, .5f);
    const Box to{left, top, left + pw * x, top + ph * y};
    // A surface brush transforms the stretched and aligned image in sprite space. The sprite's clip does not move.
    if (auto t = of.ref(brush::Transform); t && t->type == kBrushTransform) {
        Matrix local;
        if (t->vector(7, local)) {
            const Matrix into = local.then(m);
            const Box all = moved(to, into);
            if (!std::isfinite(all.l) || !std::isfinite(all.t) || !std::isfinite(all.r) || !std::isfinite(all.b)) return;
            const auto outer = cv.cut;
            if (!m.flat() || m.b || m.c) cv.cut = std::make_shared<const Cut>(Cut{seen_from({{0, 0}, {w, 0}, {w, h}, {0, h}}, m), outer});
            surface(cv, *s, part, to, into, within(clip, moved({0, 0, w, h}, m)), opacity);
            cv.cut = outer;
            return;
        }
    }
    draw(part, to);
}

constexpr Box kAll{-1e6f, -1e6f, 1e6f, 1e6f};

// A filter as it is now. group: where the pictures of its visual are.
std::shared_ptr<Filtered> filter_of(Canvas& cv, const Resource& r, const Matrix& m, const Rect& group, int depth = 0) {
    auto out = std::make_shared<Filtered>();
    Filter& f = out->filter;
    f.type = filter_type(r.type);
    if (!f.type || depth > 16) return nullptr;
    out->x = m.x, out->y = m.y;
    auto numbers = [&](u32 buffer, u32 first, std::initializer_list<float> otherwise) {  // and each one that is set by itself
        std::vector<float> v = otherwise;
        if (auto b = r.buffers.find(buffer); b != r.buffers.end()) std::memcpy(v.data(), b->second.data(), std::min(b->second.size(), v.size() * 4));
        for (u32 i = 0; i < v.size(); ++i) f.n.push_back(cv.of(r, first + i, v[i]));
    };
    auto number = [&](u32 k, float otherwise) { f.n.push_back(cv.of(r, k, otherwise)); };
    auto whole = [&](u32 k, i32 otherwise = 0) { f.n.push_back(float(static_cast<i32>(r.whole(k, otherwise)))); };
    switch (f.type) {
    case Filter::kAffine: 
        numbers(6, 8, {1, 0, 0, 1, 0, 0}), whole(4);
        if (const float det = m.a * m.d - m.b * m.c; det != 0) {  // in the units of its visual
            const Matrix own{m.a, m.b, m.c, m.d, 0, 0}, back{m.d / det, -m.b / det, -m.c / det, m.a / det, 0, 0};
            const Matrix all = back.then({f.n[0], f.n[1], f.n[2], f.n[3], f.n[4], f.n[5]}).then(own);
            f.n[0] = all.a, f.n[1] = all.b, f.n[2] = all.c, f.n[3] = all.d, f.n[4] = all.x, f.n[5] = all.y;
        }
        break;
    case Filter::kArithmetic: numbers(4, 6, {1, 0, 0, 0}), whole(5); break;
    case Filter::kBlend: case Filter::kComposite: whole(4); break;
    case Filter::kBrightness: numbers(4, 6, {1, 1}), numbers(5, 8, {0, 0}); break;
    case Filter::kColours: numbers(4, 7, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0}), whole(5, 1), whole(6); break;
    case Filter::kBlur: number(4, 3), whole(6); break;
    case Filter::kHue: number(4, 0); break;
    case Filter::kLinear:
        for (u32 i = 4; i < 16; i += 3) number(i, 0), number(i + 1, 1), whole(i + 2);
        whole(16);
        break;
    case Filter::kSaturation: number(4, .5f); break;
    case Filter::kShadow: number(4, 3), numbers(5, 6, {0, 0, 0, 1}); break;
    case Filter::kTable:
        for (u32 i = 0; i < 4; ++i) {
            auto& t = f.tables[i] = {0, 1};
            if (auto b = r.buffers.find(4 + i); b != r.buffers.end()) {
                t.resize(b->second.size() / 4);
                std::memcpy(t.data(), b->second.data(), t.size() * 4);
            }
            for (u32 k = 0; k < t.size(); ++k)  // only those that move count; Windows forgets what one is set to
                if (const u32 one = 13 + i * 16 + k * 64; r.moving.contains(one)) t[k] = cv.of(r, one, t[k]);
        }
        for (u32 i = 8; i <= 12; ++i) whole(i);
        break;
    case Filter::kTurbulence:
        numbers(4, ~0u - 1, {0, 0}), numbers(5, ~0u - 1, {.01f, .01f}), numbers(6, ~0u - 1, {0, 0});
        whole(7, 1), whole(8), whole(9);
        break;
    }
    for (float& v : f.n)
        if (!std::isfinite(v)) v = 0;
    u32 count = f.type == Filter::kArithmetic || f.type == Filter::kBlend || f.type == Filter::kComposite ? 2 : 1;
    if (f.type == Filter::kComposite)
        while (count < 64 && r.ints.contains(input::There | count)) ++count;
    std::vector<Rect> places;
    for (u32 i = 0; i < count; ++i) {
        Filtered::Input& in = out->in.emplace_back();
        in.at = group;
        if (auto of = r.ref(input::Of | i); of && filter_type(of->type)) {
            if (!(in.other = filter_of(cv, *of, m, group, depth + 1))) return nullptr;
            in.at = in.other->at;
        } else if (of) {
            auto s = as<Surface>(of->object);
            auto frame = s ? s->get() : nullptr;
            if (!frame) return nullptr;
            i32 part[4]{};
            if (!r.vector(input::Part | i, part) || part[2] <= part[0] || part[3] <= part[1])
                part[0] = part[1] = 0, part[2] = frame->width, part[3] = frame->height;
            std::swap(cv.all, in.pictures);
            picture(cv, {.frame = frame, .from = {float(part[0]), float(part[1]), float(part[2]), float(part[3])},
                         .to = {0, 0, float(part[2] - part[0]), float(part[3] - part[1])}, .m = m, .clip = {0, 0, float(cv.w), float(cv.h)}});
            std::swap(cv.all, in.pictures);
            if (in.pictures.empty()) return nullptr;
            in.at = in.pictures[0].at;
        }
        places.push_back(in.at);
    }
    f.across = std::hypot(m.a, m.b), f.down = std::hypot(m.c, m.d);
    out->at = intersect(f.bounds(places, m.x, m.y), {0, 0, cv.w, cv.h});
    return out->at.empty() ? nullptr : out;
}

// w and h: the size of the parent. It is flat on the screen, but not before: what is in a visual is where that is in space. each: a parent said that each of its pictures has the opacity by itself, and this is it.
void visual(Canvas& cv, const Resource& v, const Space& parent, float w, float h, Box clip, int depth, std::optional<float> each = {}) {
    if (depth > 64 || !v.whole(vis::Visible, 1)) return;
    float size[2]{}, share[2]{}, offset[3]{}, offset_share[2]{};
    v.vector(vis::Size, size), v.vector(vis::SizeShare, share), v.vector(vis::Offset, offset), v.vector(vis::OffsetShare, offset_share);
    const float x = w * offset_share[0] + offset[0], y = h * offset_share[1] + offset[1];
    w = w * share[0] + size[0], h = h * share[1] + size[1];
    Space space;
    if (float f[16]; v.vector(vis::Matrix, f)) space = Matrix{f[0], f[1], f[4], f[5], f[12], f[13]};
    else if (auto t = v.ref(vis::Transform)) space = space_of(*t, cv, w, h);
    space = space.then(Space::move(x + cv.of(v, vis::OffsetX), y + cv.of(v, vis::OffsetY), offset[2])).then(parent);
    Matrix m = space.flat();
    const auto outer = cv.cut;
    const bool smooth = cv.smooth, soft = cv.soft, only_front = cv.only_front;
    if (const i32 i = static_cast<i32>(v.whole(vis::Interpolation, -1)); i == 0 || i == 1) cv.smooth = i;
    if (const i32 i = static_cast<i32>(v.whole(vis::Border, -1)); i == 0 || i == 1) cv.soft = !i;
    if (const i32 i = static_cast<i32>(v.whole(vis::FromBehind, -1)); i == 0 || i == 1) cv.only_front = i;
    const i32 sink = cv.sink;
    const bool unhit = cv.unhit;
    cv.unhit |= v.whole(vis::Unhit, 0) != 0;
    auto leave = [&] { cv.cut = outer, cv.smooth = smooth, cv.soft = soft, cv.sink = sink, cv.unhit = unhit, cv.only_front = only_front; };
    float radii[8]{};
    if (Box b; v.vector(vis::ClipRect, b)) {
        cut(cv, b, radii, m, clip);
    } else if (auto r = v.ref(vis::Clip); r && r->type == kRectangleClip) {
        const bool inset = r->whole(clip::IsInset, 0);
        b = inset ? Box{} : kAll;
        r->vector(clip::Insets, b);
        b = {cv.of(*r, clip::Left, b.l), cv.of(*r, clip::Top, b.t), cv.of(*r, clip::Right, b.r), cv.of(*r, clip::Bottom, b.b)};
        for (u32 i = 0; i < 8; ++i) radii[i] = cv.of(*r, clip::Radii + i);
        cut(cv, inset ? Box{b.l, b.t, w - b.r, h - b.b} : b, radii, m, clip);
    }
    float opacity = each.value_or(1) * std::min(cv.of(v, vis::Opacity, 1), 1.f);
    // An effect comes before the clip and the transform. What is in the visual is a flat picture for it.
    auto e = v.ref(vis::Effect);
    if (e && e->type == kEffectGroup) opacity *= std::min(cv.of(*e, effect::Opacity, 1), 1.f), e = e->ref(effect::Transform);
    const bool filter = e && filter_type(e->type);
    bool behind = space.from_behind();
    if (e && !filter) {  // it is flat after that, and has a back only before
        const Space by = space_of(*e, cv, w, h);
        behind = by.then(space).from_behind();
        space = Space(by.flat()).then(space), m = space.flat();
    }
    if (opacity <= 0 || clip.empty()) return leave();
    const Box shown = clip;
    const auto within_this = cv.cut;
    if (filter) {  // all of what is in there counts, and it begins with a pixel
        clip = {0, 0, float(cv.w), float(cv.h)}, cv.cut = nullptr;
        space = space.then(Space::move(std::floor(m.x + .5f) - m.x, std::floor(m.y + .5f) - m.y, 0)), m = space.flat();
    }
    const i64 mode = static_cast<i32>(v.whole(vis::OpacityMode, -1));
    each = !filter && (mode == 1 || (mode != 0 && each)) ? std::optional(opacity) : std::nullopt;
    const float own = each.value_or(1);
    if (v.sink) cv.sink = i32(cv.sinks.all.size()), cv.sinks.all.push_back({v.sink->hwnd, m});
    const size_t first = cv.all.size(), first_place = cv.sinks.places.size();
    const bool seen = !cv.only_front || !behind;
    if (v.type == kSprite && seen) {
        Box in = moved({0, 0, w, h}, m);
        if (cv.soft && !on_pixels(in)) in = {in.l - .5f, in.t - .5f, in.r + .5f, in.b + .5f};
        in = within(clip, in);
        if (auto b = v.ref(sprite::Brush); b && !in.empty()) paint(cv, *b, w, h, m, in, own, v.whole(vis::Mode, 0) == kInvert);
    }
    if (auto r = v.ref(vis::Content); r && seen) surface(cv, *r, kAll, kAll, m, clip, own);
    if (!cv.sinks.all.empty() && !cv.unhit)  // what was there before the first sink is behind them all
        for (size_t i = first; i < cv.all.size(); ++i) cv.sinks.places.push_back({cv.all[i].at, cv.all[i].cut, cv.sink});
    if (auto s = v.place ? as<Shared>(v.object) : nullptr; s && s->root) visual(cv, *s->root, space, w, h, clip, depth + 1, each);
    for (auto& k : v.children)
        if (k) visual(cv, *k, space, w, h, clip, depth + 1, each);
    if (filter) {
        Rect group;
        for (size_t i = first; i < cv.all.size(); ++i) group = unite(group, cv.all[i].at);
        cv.cut = nullptr;
        auto f = filter_of(cv, *e, m, group);
        const Rect at = f ? intersect(f->at, pixels(cv, shown)) : Rect{};
        cv.sinks.places.resize(first_place);
        if (!at.empty() && !cv.sinks.all.empty() && !cv.unhit) cv.sinks.places.push_back({at, within_this, cv.sink});
        if (at.empty()) {
            cv.all.resize(first);
        } else {
            cv.all.insert(cv.all.begin() + ptrdiff_t(first), Picture{.kind = Picture::kBegin, .at = group, .filter = f});
            cv.all.push_back({.kind = Picture::kEnd, .clip = shown, .opacity = opacity, .cut = within_this, .at = at, .filter = f});
        }
    } else if (!each) {
        fade(cv, first, opacity);
    }
    leave();
}

// Brushes that show something of what is outside of the window: what they made before is still good where that looks the same.
void look_outside(Canvas& cv, Window* w, Channel::Shown& was) {
    was.looks = std::any_of(cv.all.begin(), cv.all.end(), [](const Picture& p) { return p.brushed && p.brushed->sees_outside(); });
    const std::vector<Picture> made = std::exchange(was.made, {}), to_make = std::exchange(was.to_make, {});
    if (!was.looks) return;
    Display& d = display();
    d.looked_behind = true;
    const u32 now = d.changed.seq, n = now - was.seen;
    const Rect screen{0, 0, d.w, d.h};
    cv.x = w->client().left - cv.window.left, cv.y = w->client().top - cv.window.top;
    const bool known = was.x == cv.x && was.y == cv.y && n <= std::size(d.changed_at);
    Rect changed = known ? Rect{} : screen;
    for (u32 i = was.seen; known && i != now; ++i) changed = unite(changed, d.changed_at[i % std::size(d.changed_at)]);
    was.seen = now, was.x = cv.x, was.y = cv.y;
    const bool hidden = !really_visible(w);
    bool may = false;
    for (const Window* k = w; g_transparency && k && !may; k = k->top_level() ? nullptr : k->parent()) may = k->looks_behind;

    // So far something further away is in the blur.
    constexpr i32 kFar = 96;
    auto needs = [&](const Picture& p) {
        const Rect r = intersect(p.brushed->visual, {p.at.left - kFar, p.at.top - kFar, p.at.right + kFar, p.at.bottom + kFar});
        return p.brushed->sees(Brushed::Source::kBelow) && may ? offset(r, cv.x, cv.y) : Rect{};
    };
    Rect all;
    for (const Picture& p : cv.all) {
        if (!p.brushed || !p.brushed->sees_outside()) continue;
        Brushed& b = *p.brushed;
        for (const std::vector<Picture>* list : {&std::as_const(was.all), &made})
            for (const Picture& o : *list) {
                if (!o.brushed || !o.brushed->made || !o.same_but_for_pixels(p)) continue;
                if (b.made && i32(o.brushed->seen - b.seen) < 0) continue;  // another thread was faster with a newer one
                b.saw = o.brushed->saw, b.seen = o.brushed->seen, b.made = o.brushed->made, b.made_at = o.brushed->made_at;
                if (list == &made) cv.part = unite(cv.part, p.at);
            }
        if (const Rect r = needs(p); !b.made || (!hidden && !intersect(changed, r).empty())) all = unite(all, r);
    }
    static auto& pixels = *new Pixels;  // as many as the screen has, but most are never used
    static size_t count = 0;
    all = intersect(all, screen);
    if (!all.empty()) {
        if (const size_t n = size_t(d.w) * size_t(d.h); count < n) pixels = Pixels(count = n);
        compose_below(w->top(), all, pixels.data());
    }
    if (!changed.empty() || wallpaper().raw.px.empty()) wallpaper().look();
    for (const Picture& p : cv.all) {
        if (!p.brushed || !p.brushed->sees_outside()) continue;
        Brushed& b = *p.brushed;
        const Rect r = needs(p), there = intersect(r, screen);
        u64 saw = 0xCBF29CE484222325;
        auto add = [&](u64 v) { saw = (saw ^ v) * 0x100000001B3, saw ^= saw >> 29; };
        add(may);
        if (b.sees(Brushed::Source::kWallpaper)) {
            add(u64(u32(cv.x)) << 32 | u32(cv.y));
            for (const u32 c : wallpaper().raw.px) add(c);
        }
        if (b.made && (hidden || (intersect(changed, r).empty() && !b.sees(Brushed::Source::kWallpaper)))) {
            for (const Picture& o : to_make)  // nobody has begun with it yet
                if (o.same_but_for_pixels(p) && i32(o.brushed->seen - b.seen) > 0) was.to_make.push_back(o);
            continue;
        }
        b.wall = wallpaper().soft;
        if (!there.empty() && !r.empty()) {
            b.below = Image::of(offset(there, -cv.x, -cv.y));
            for (i32 y = there.top; y < there.bottom; ++y) {
                const u32* const s = pixels.data() + size_t(y) * size_t(d.w) + size_t(there.left);
                u32* const o = b.below.row(y - cv.y);
                for (i32 x = 0; x < there.width(); ++x) add(o[x] = s[x] | 0xFF000000);
            }
        }
        if (b.made && b.saw != saw) {
            Picture& later = was.to_make.emplace_back(p);
            later.brushed = std::make_shared<Brushed>(b), later.brushed->saw = saw, later.brushed->seen = now, later.brushed->made = nullptr;
            continue;
        }
        b.seen = now;
        if (b.made) continue;
        b.saw = saw;
        cv.part = unite(cv.part, p.at);
    }
}

bool Channel::make_anew() {
    struct One {
        u64 hwnd;
        i32 x, y;
        std::vector<Picture> all;
    };
    std::vector<One> jobs;
    {
        std::lock_guard lk(mu);
        for (auto& [hwnd, s] : shown)
            if (!s.to_make.empty()) jobs.push_back({hwnd, s.x, s.y, std::exchange(s.to_make, {})});
    }
    for (One& j : jobs)
        for (Picture& p : j.all) {
            Canvas cv{nullptr, 0, 0, display_clock()};
            cv.x = j.x, cv.y = j.y;
            make(cv, p);
        }
    std::lock_guard lk(mu);
    for (One& j : jobs)
        if (auto s = shown.find(j.hwnd); s != shown.end()) s->second.made = std::move(j.all);
    return !jobs.empty();
}

bool Channel::draw() {
    UserGuard user;  // first, as in every service that comes here
    std::lock_guard lk(mu);
    std::erase_if(shown, [&](auto& s) { return !roots.contains(s.first) || !window(s.first); });
    size_t max_need = 0;
    for (auto& [hwnd, root] : roots) {
        if (!root && !shown.contains(hwnd)) continue;  // without a root, what was there goes
        Window* w = window(hwnd);
        if (!w) continue;
        i32 cx = w->client().width(), cy = w->client().height();
        if (cx <= 0 || cy <= 0 || cx > 8192 || cy > 8192) continue;
        max_need = std::max(max_need, size_t(cx) * size_t(cy));
    }
    if (max_need == 0) {
        if (!sheet.empty()) std::vector<u32>().swap(sheet);
        return false;
    }
    if (sheet.capacity() > max_need * 4 && sheet.capacity() > (256u << 10))
        std::vector<u32>(max_need, 0).swap(sheet);
    // Trackers and formulas. One may build on another, so until nothing changes any more.
    bool changed = true;
    for (int round = 0; changed && round < 8; ++round) {
        changed = false;
        for (auto& r : counted) changed |= r->type == kTracker ? follow(*r) : count(*r);
    }
    for (auto& r : counted)  // what a limit has cut off does not come back when the limit moves
        for (u32 i = 0; i < 2 && r->type == kTracker; ++i) r->floats[tracker::X + i] = r->numbers(tracker::Position)[i];
    bool moves = false;
    for (auto& [hwnd, root] : roots) {
        if (!root && !shown.contains(hwnd)) continue;
        Window* w = window(hwnd);
        if (!w) continue;
        i32 cx = w->client().width(), cy = w->client().height();
        if (cx <= 0 || cy <= 0 || cx > 8192 || cy > 8192) continue;
        // What is around the window can be seen in it through a filter.
        i32 around = 0;
        if (filters)
            for (auto& [_, r] : resources)
                if (const u32 t = filter_type(r->type); t == Filter::kBlur || t == Filter::kShadow)
                    around += std::clamp(i32(std::ceil(r->number(4, 3, display_clock(), moves) * 3)), 0, 256);
        around = (std::min(around, 256) + 15) & ~15;
        const i32 wide = cx + 2 * around, high = cy + 2 * around;
        const Rect inside{around, around, around + cx, around + cy};
        if (sheet.size() < size_t(wide) * size_t(high)) sheet.resize(size_t(wide) * size_t(high));
        Canvas cv{sheet.data(), wide, high, display_clock()};
        cv.window = inside;
        if (root) visual(cv, *root, Space::move(float(around), float(around), 0), float(cx), float(cy),
                         {float(inside.left), float(inside.top), float(inside.right), float(inside.bottom)}, 0);
        moves |= cv.moves;
        const auto [before, first] = shown.try_emplace(hwnd);
        // Do not let an empty sibling channel (e.g. an unsupported backdrop effect) wipe another channel's overlay.
        if (cv.all.empty() && w->over_by && w->over_by != id) continue;
        bool all = w->over_w != cx || w->over_h != cy || !w->over;
        if (all) {
            if (w->over) shm_free(reinterpret_cast<u64>(w->over));
            w->over = gp<u32>(shm_alloc(u64(cx) * u64(cy) * 4));
            w->over_w = cx;
            w->over_h = cy;
        }
        w->top()->overlays = true;
        before->second.sinks = std::move(cv.sinks);
        cv.part = all || first || w->over_by != id || before->second.around != around ? inside : difference(before->second.all, cv.all);
        Image own;
        if (!(w->exstyle() & 0x200000) && std::any_of(cv.all.begin(), cv.all.end(), [](const Picture& p) { return !p.behind.empty(); })) {
            const Window* top = w->top();
            own = Image::of(inside), cv.own = &own, g_sees_windows = true;
            const i32 dx = w->client().left - top->rect().left - around, dy = w->client().top - top->rect().top - around;
            const Rect there = intersect(inside, {-dx, -dy, top->surf_w - dx, top->surf_h - dy});
            for (i32 y = there.top; top->surf && y < there.bottom && there.right > there.left; ++y) {
                const u32* const s = top->surf + size_t(y + dy) * size_t(top->surf_w) + size_t(there.left + dx);
                u32* const d = own.row(y) + (there.left - inside.left);
                for (i32 x = 0; x < there.width(); ++x) d[x] = s[x] | 0xFF000000;
            }
            if (own.px != before->second.own.px)
                for (const Picture& p : cv.all) cv.part = p.behind.empty() ? cv.part : unite(cv.part, p.at);
        }
        look_outside(cv, w, before->second);
        // Where something is different that an effect brush is in front of, all of what it shows can be, and it needs all of what it sees.
        for (bool more = true; more;) {
            more = false;
            for (const Picture& p : cv.all) {
                if (p.behind.empty() || intersect(unite(p.behind, p.at), cv.part).empty()) continue;
                const Rect now = unite(cv.part, unite(p.behind, p.at));
                more |= !same_place(now, cv.part);
                cv.part = now;
            }
        }
        cv.part = intersect(cv.part, inside);
        w->over_by = id;
        // Drawn aside first: only what is different from before goes to the screen.
        size_t first_put = 0;
        if (!cv.all.empty() && !cv.part.empty()) {
            auto& p0 = cv.all[0];
            i32 dx, dy;
            if (!p0.inverts && !p0.cut && p0.frame && p0.at.left <= cv.part.left && p0.at.top <= cv.part.top && p0.at.right >= cv.part.right &&
                p0.at.bottom >= cv.part.bottom) {
                if (std::lround(std::min(p0.opacity, 1.f) * 256) == 256 && plain(p0, dx, dy)) {
                    const Frame& f = *p0.frame;
                    if (-dx <= cv.part.left && f.width - dx >= cv.part.right &&
                        -dy <= cv.part.top && f.height - dy >= cv.part.bottom) {
                        const i32 w = cv.part.width();
                        const u32 solid = f.opaque ? 0xFF000000 : 0;
                        for (i32 y = cv.part.top; y < cv.part.bottom; ++y) {
                            const u32* s = cv.read(f, y + dy, cv.part.left + dx, w);
                            u32* d = cv.px + size_t(y) * cv.w + cv.part.left;
                            if (solid) over_row(d, s, w, solid);
                            else std::memcpy(d, s, size_t(w) * 4);
                        }
                        p0.frame = nullptr;
                        first_put = 1;
                    }
                }
            }
        }
        if (first_put == 0)
            for (i32 y = cv.part.top; y < cv.part.bottom; ++y) std::fill_n(cv.px + size_t(y) * cv.w + cv.part.left, cv.part.width(), 0);
        put_all(cv, cv.all, first_put);
        let_go(cv.all);
        before->second.all = std::move(cv.all), before->second.around = around, before->second.own = std::move(own);
        cv.part = {cv.part.left - around, cv.part.top - around, cv.part.right - around, cv.part.bottom - around};
        Rect r{cx, cy, 0, 0};
        for (i32 y = cv.part.top; y < cv.part.bottom; ++y) {
            const u32* now = sheet.data() + size_t(y + around) * size_t(wide) + around;
            u32* was = w->over + size_t(y) * cx;
            i32 a = cv.part.left, b = cv.part.right;
            if (!all) {
                if (std::memcmp(now + a, was + a, size_t(b - a) * 4) == 0) continue;
                while (now[a] == was[a]) ++a;
                while (now[b - 1] == was[b - 1]) --b;
            }
            std::memcpy(was + a, now + a, size_t(b - a) * 4);
            r = {std::min(r.left, a), std::min(r.top, y), std::max(r.right, b), y + 1};
        }
        Shown& has = before->second;
        const bool current = has.seen == display().changed.seq;
        if (r.bottom > r.top) damage({w->client().left + r.left, w->client().top + r.top, w->client().left + r.right, w->client().top + r.bottom});
        if (!has.looks) continue;
        if (current) has.seen = display().changed.seq;  // its own picture is not below it
        t_looked = kLooks | std::min(has.seen, t_looked ? u32(t_looked) : ~0u);
    }
    return moves;
}

// Draws everything again; while something moves, sixty times a second. `done` hears of it with the next of these frames.
void look_on();

void redraw(std::shared_ptr<Event> done = nullptr) {
    std::vector<std::shared_ptr<Channel>> all;
    {
        std::lock_guard lk(g_mu);
        std::erase_if(g_channels, [](auto& c) { return c.expired(); });
        for (auto& c : g_channels)
            if (auto s = c.lock()) all.push_back(s);
    }
    bool moves = false;
    // Asked for now and then, and before any lock is held.
    static std::atomic<u64> asked{0};
    if (const u64 now = now_ms(); !asked || (g_looked && now - asked > 1000)) asked = now, g_transparency = transparency_effects();
    t_drawing = true, t_looked = 0;
    for (auto& c : all) moves |= c->draw();
    bool more = false;
    if (t_looked)
        for (auto& c : all)
            if (c->make_anew()) more = true, moves |= c->draw();
    // What was behind them may be different by now, again.
    if (t_drawing = false; more) t_looked = kLooks | (u32(t_looked) - 1);
    g_looked = t_looked;
    if (t_looked) look_on();
    std::lock_guard lk(g_mu);
    g_moving = moves;
    if (done) g_done.push_back(std::move(done));
    if (!moves && g_done.empty()) return;
    g_wake.notify_all();
    if (g_ticking) return;
    g_ticking = true;
    std::thread([] {
        for (;;) {
            std::unique_lock lk(g_mu);
            g_wake.wait(lk, [] { return g_moving || !g_done.empty(); });
            lk.unlock();
            std::this_thread::sleep_for(std::chrono::nanoseconds(picture_time() - display_clock() % picture_time()));
            lk.lock();
            const bool moving = g_moving;
            const auto told = std::exchange(g_done, {});
            lk.unlock();
            {
                std::lock_guard waits(wait_mutex());
                for (auto& e : told) e->set(true);
            }
            if (moving) redraw();
        }
    }).detach();
}

// Draws again whenever something changes on the screen, by any program, while a window shows something of what is behind it. That
// holds the others up: two thirds of the time are theirs.
void look_on() {
    static std::atomic<bool> there{false};
    if (there.exchange(true)) return;
    std::thread([] {
        ShmEvent& changed = display().changed;
        for (;;) {
            const u64 looked = g_looked;
            if (!looked) {
                there = false;
                if (!g_looked || there.exchange(true)) return;
                continue;
            }
            if (u32(looked) == changed.seq) {
                changed.wait(u32(looked), 60'000);
                continue;
            }
            const u64 began = display_clock();
            redraw();
            std::this_thread::sleep_for(std::chrono::nanoseconds(std::max(picture_time(), (display_clock() - began) * 2)));
        }
    }).detach();
}

// The same on a thread of its own, as DWM does it: a program that has presented goes on with its next frame. What comes
// while it draws is drawn once, afterwards.
void redraw_soon() {
    static auto& mu = *new std::mutex;
    static auto& cv = *new std::condition_variable;
    static bool wanted = false, there = false;
    std::lock_guard lk(mu);
    wanted = true;
    cv.notify_one();
    if (there) return;
    there = true;
    std::thread([] {
        for (;;) {
            {
                std::unique_lock lk(mu);
                cv.wait(lk, [] { return wanted; });
                wanted = false;
            }
            redraw();
        }
    }).detach();
}

}  // namespace

void windows_changed() {
    if (g_sees_windows && !t_drawing) redraw_soon();
}
std::shared_ptr<Frame> shown_frame(u64 surface) {
    auto s = object_as<Surface>(surface);
    return s ? s->get() : nullptr;
}
bool show_frame(u64 surface, std::shared_ptr<Frame> f, const Rect& changed) {
    auto s = object_as<Surface>(surface);
    if (!s) return false;
    s->set(std::move(f), changed);
    // A texture of surfaces is read where the program draws on it, which it does not while this runs.
    Surface::textured ? redraw() : redraw_soon();
    return true;
}
// A program may wait until its swap chain takes another frame (IDXGISwapChain2::GetFrameLatencyWaitableObject): for a semaphore,
// up to 40, that DXGI makes just before the chain's surface, on the same thread. No present names it.
std::shared_ptr<Semaphore> frame_slot_of(u64 surface) {
    auto s = object_as<Surface>(surface);
    return s ? s->slot : nullptr;
}

// ---- the services -------------------------------------------------------------------------

// NtCreateCompositionSurfaceHandle(OBJECT_ATTRIBUTES*, access, handle* out)
bool input_sink_at(Window* w, i32 x, i32 y, SinkPlace& out) {
    if (!g_sinks || w->over_by >> 32 != current_pid()) return false;
    std::shared_ptr<Channel> by;
    {
        std::lock_guard lk(g_mu);
        for (auto& c : g_channels)
            if (auto one = c.lock(); one && one->id == w->over_by) by = one;
    }
    if (!by) return false;
    std::lock_guard lk(Channel::mu);
    const auto it = by->shown.find(w->hwnd);
    if (it == by->shown.end()) return false;
    const auto& [all, places] = it->second.sinks;
    const i32 left = w->client().left - it->second.around, top = w->client().top - it->second.around;
    x -= left, y -= top;
    for (size_t i = places.size(); i-- > 0;) {
        const Place& p = places[i];
        if (x < p.at.left || x >= p.at.right || y < p.at.top || y >= p.at.bottom) continue;
        if (p.cut && p.cut->cover(float(x) + .5f, float(y) + .5f) <= 0) continue;
        if (p.sink < 0) return false;
        const auto& [hwnd, m] = all[size_t(p.sink)];
        const Matrix s = m.then({1, 0, 0, 1, float(left), float(top)});
        out = {hwnd, {s.a, s.b, s.p, s.c, s.d, s.q, s.x, s.y, s.r}};
        return true;
    }
    return false;
}

NTSYS(NtCreateCompositionSurfaceHandle) {
    if (!c.arg(2)) return st::INVALID_PARAMETER;
    auto s = std::make_shared<Surface>();
    if (c.th) s->slot = std::exchange(c.th->chain_slot, {}).lock();
    put_word(c.arg(2), handles().insert(s, c.arg32(1)));
    return st::SUCCESS;
}
// The texture behind a handle of Direct3D's, as it is whenever one looks, or null.
static std::shared_ptr<Frame> shared_texture(u64 handle, std::shared_ptr<dxgk::Object>& alpha) {
    NTSTATUS s;
    for (auto& o : dxgk::shared_objects(handle, s))
        for (auto& t : o->whole)
            if (t->memory) {
                const auto& a = t->what;
                if (a.format == 65) {
                    if (a.width && a.height && a.pitch >= a.width && u64(a.height - 1) * a.pitch + a.width <= t->size)
                        alpha = t;
                    return nullptr;  // do not sample one-byte coverage as a color frame
                }
                auto f = std::make_shared<Frame>(Frame{i32(a.width), i32(a.height), {}, t, gp<u8>(t->memory), a.pitch});
                f->rgba = a.format >= 27 && a.format <= 29;  // R8G8B8A8 and its kin
                return f;
            }
    return nullptr;
}
// NtBindCompositionSurface(surface, 1, 0, 0, ?, {.., how many textures@0x9C (32 bits: 0x94), a handle for each}*). A swap chain has
// several, and presents them; a single one is what the surfaces of a DirectComposition device are in.
NTSYS(NtBindCompositionSurface) {
    auto s = object_as<Surface>(c.arg(0));
    if (!s) return st::INVALID_HANDLE;
    if (u64 p = c.arg(5)) {
        p += programs_own(p) ? 0x94 : 0x9C;
        if (*gp<u32>(p) != 1) {
            std::lock_guard lk(s->mu);
            s->bind_coverage(nullptr);
            return st::SUCCESS;
        }
        std::shared_ptr<dxgk::Object> alpha;
        auto frame = shared_texture(get_word(p + 4), alpha);
        s->set(std::move(frame), {}, std::move(alpha));
    }
    return st::SUCCESS;
}
NTSYS(NtUnBindCompositionSurface) {
    auto s = object_as<Surface>(c.arg(0));
    if (!s) return st::INVALID_HANDLE;
    std::lock_guard lk(s->mu);
    s->bind_coverage(nullptr);
    return st::SUCCESS;
}

// NtTokenManagerCreateCompositionTokenHandle({surface, area}*, how many, ...): that is where the program has drawn. dcomp.dll never
// asks for the token itself.
NTSYS(NtTokenManagerCreateCompositionTokenHandle) {
    if (!c.arg(0)) return st::INVALID_PARAMETER;
    return object_as<Surface>(get_word(c.arg(0))) ? st::SUCCESS : st::INVALID_HANDLE;
}

// NtDCompositionCreateChannel(handle* out, size* in out, batch** out)
NTSYS(NtDCompositionCreateChannel) {
    if (!c.arg(0) || !c.arg(1) || !c.arg(2)) return st::INVALID_PARAMETER;
    auto ch = std::make_shared<Channel>();
    ch->size = std::clamp<u64>(get_word(c.arg(1)), 0x1000, 0x100000);
    NTSTATUS s = AddressSpace::get().allocate(ch->batch, ch->size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!nt_success(s)) return s;
    {
        std::lock_guard lk(g_mu);
        g_channels.push_back(ch);
    }
    put_word(c.arg(1), ch->size);
    put_word(c.arg(2), ch->batch);
    put_word(c.arg(0), handles().insert(ch, 0x1F0003));
    return st::SUCCESS;
}
NTSYS(NtDCompositionDestroyChannel) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    {
        std::lock_guard lk(ch->mu);
        ch->clear();
    }
    handles().close(c.arg(0));
    return st::SUCCESS;
}

NTSYS(NtDCompositionReleaseAllResources) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    std::lock_guard lk(ch->mu);
    ch->clear();
    if (c.arg(1)) *gp<u8>(c.arg(1)) = ch->gone->any();
    return st::SUCCESS;
}

u64 composition_to_send(const pn::Object& o, u32& type) {
    if (o.kind != Shared::kKind) return 0;
    const auto& s = static_cast<const Shared&>(o);
    type = s.type;
    return s.id;
}
std::shared_ptr<pn::Object> composition_received(u64 id, u32 type) { return shared_resource(type, id); }

// NtDCompositionCreateSharedResourceHandle(type, handle* out): command 3 takes it into a channel, as the place (1) or as the target (0).
NTSYS(NtDCompositionCreateSharedResourceHandle) {
    // Windows (26100.9711) makes them of two types, which are not in every build what they are here.
    const u32 type = c.arg32(0);
    if (!c.arg(1) || (type != 180 && type != 183 && known_type(type) != kVisual)) return st::INVALID_PARAMETER;
    put_word(c.arg(1), handles().insert(shared_resource(known_type(type)), 0x1F0003));
    return st::SUCCESS;
}

// NtDCompositionProcessChannelBatchBuffer(channel, size, commands done* out, whether marks are there to fetch: a byte, out)
NTSYS(NtDCompositionProcessChannelBatchBuffer) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    std::lock_guard lk(ch->mu);
    NTSTATUS s = st::SUCCESS;
    u32 n = ch->run(ch->batch, ch->batch + std::min<u64>(c.arg32(1), ch->size), s);
    if (c.arg(2)) *gp<u32>(c.arg(2)) = n;
    ch->settle();
    if (c.arg(3)) *gp<u8>(c.arg(3)) = ch->gone->any();
    return s;
}

// NtDCompositionGetDeletedResources(channel, room, marks* out, how many* out): eight at most, and each is told once.
NTSYS(NtDCompositionGetDeletedResources) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::ACCESS_DENIED;
    const u32 room = c.arg32(1);
    const u64 to = c.arg(2);
    if (!room || room > 8 || !to || !c.arg(3)) return st::INVALID_PARAMETER;
    std::lock_guard lk(ch->gone->mu);
    auto& marks = ch->gone->marks;
    u32 n = 0;
    if (!programs_own(to)) std::fill_n(gp<u64>(to), room, 0);
    for (; n < room && !marks.empty(); ++n, marks.pop_front()) put_word(to + n * (programs_own(to) ? 4 : 8), marks.front());
    *gp<u32>(c.arg(3)) = n;
    return st::SUCCESS;
}

// NtDCompositionCreateAndBindSharedSection(channel, resource, size, section handle* out): where
// segments of animations and geometry go.
NTSYS(NtDCompositionCreateAndBindSharedSection) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    u64 size = align_up(c.arg(2), kPage);
    if (!size || size > 0x4000000 || !c.arg(3)) return st::INVALID_PARAMETER;
    auto sec = std::make_shared<Section>();
    sec->size = size;
    sec->prot = PAGE_READWRITE;
    sec->attrs = 0x8000000;  // SEC_COMMIT
    sec->fd = static_cast<int>(syscall(SYS_memfd_create, "dcomp", MFD_CLOEXEC));
    if (sec->fd < 0 || ftruncate(sec->fd, static_cast<off_t>(size)) != 0) return st::NO_MEMORY;
    void* view = mmap(nullptr, size, PROT_READ, MAP_SHARED, sec->fd, 0);
    if (view == MAP_FAILED) return st::NO_MEMORY;
    std::shared_ptr<const u8> keep(static_cast<const u8*>(view), [size](const u8* p) { munmap(const_cast<u8*>(p), size); });
    std::lock_guard lk(ch->mu);
    auto r = ch->get(c.arg32(1));
    if (!r) return st::INVALID_PARAMETER;
    r->section = std::move(keep);
    r->section_size = size;
    put_word(c.arg(3), handles().insert(sec, 0xF001F));
    return st::SUCCESS;
}

// NtDCompositionCommitChannel(channel, batch id* out, ?* out, ...)
NTSYS(NtDCompositionCommitChannel) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    std::shared_ptr<Event> done;
    {
        std::lock_guard lk(ch->mu);
        ++ch->commits;
        auto set = [&](const Resource& r) {
            if (auto t = as<Target>(r.object)) ch->roots[t->hwnd] = r.ref(vis::Root);
            else if (auto s = as<Shared>(r.object); s && !r.place) s->root = r.ref(vis::Root);
        };
        for (auto& r : ch->leaving) set(*r);
        ch->leaving.clear();
        for (auto& [id, r] : ch->resources) set(*r);
        if (c.arg(1)) *gp<u32>(c.arg(1)) = ch->commits;
        if (c.arg(2)) *gp<u32>(c.arg(2)) = 0;
        done = ch->done;
    }
    redraw(std::move(done));
    return st::SUCCESS;
}

// NtDCompositionGetBatchId(channel, which, id* out)
NTSYS(NtDCompositionGetBatchId) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    if (c.arg(2)) *gp<u32>(c.arg(2)) = ch->commits;
    return st::SUCCESS;
}
NTSYS(NtDCompositionWaitForChannel) { return st::SUCCESS; }  // a commit is drawn before it returns
// NtDCompositionSetChannelCommitCompletionEvent(channel, event): it hears of every commit from now on, with the next frame.
NTSYS(NtDCompositionSetChannelCommitCompletionEvent) {
    auto ch = object_as<Channel>(c.arg(0));
    if (!ch) return st::INVALID_HANDLE;
    NTSTATUS s = st::SUCCESS;
    auto ev = ref_as<Event>(c.arg(1), pn::ObjType::Event, s);
    std::lock_guard lk(ch->mu);
    ch->done = ev;
    return s;
}
// NtDCompositionWaitForCompositorClock(how many, handles*, milliseconds): until the next picture, which is the number after the last
// handle's, or one of the handles. A program that draws its own compositor (Windows App SDK) makes a picture each time.
NTSYS(NtDCompositionWaitForCompositorClock) {
    const u32 n = c.arg32(0), limit = c.arg32(2);
    const u64 size = programs_own(c.arg(1)) ? 4 : 8;
    if (n > 32 || (n && !c.arg(1))) return st::INVALID_PARAMETER;
    u64 h[32];
    for (u32 i = 0; i < n; ++i) h[i] = get_word(c.arg(1) + i * size);
    std::vector<std::shared_ptr<pn::Object>> objects;
    if (!resolve_wait_objects(h, n, objects)) return st::INVALID_HANDLE;
    const u64 next = picture_time() - display_clock() % picture_time(), most = u64(limit) * 1'000'000;
    const NTSTATUS s = wait_any(c, objects, -i64(std::min(next, most) / 100 + 1));
    return s == st::TIMEOUT && next <= most ? NTSTATUS(n) : s;
}
NTSYS(NtDCompositionSynchronize) { return st::SUCCESS; }

// NtDCompositionGetFrameStatistics({last frame, rate {Hz, 1}, now, frequency, next frame}* out, {levels of Direct3D (two), whether
// effects are slow, whether there are any, 0}* out or null)
NTSYS(NtDCompositionGetFrameStatistics) {
    const u64 p = c.arg(0);
    if (!p) return st::INVALID_PARAMETER;
    u64 now = performance_counter(), second = performance_frequency(), frame = second / refresh_rate();
    *gp<u64>(p) = now / frame * frame;
    *gp<u32>(p + 8) = refresh_rate();
    *gp<u32>(p + 0xC) = 1;
    *gp<u64>(p + 0x10) = now;
    *gp<u64>(p + 0x18) = second;
    *gp<u64>(p + 0x20) = (now / frame + 1) * frame;
    if (c.arg(1)) {
        const u32 can[5]{0xC100, 0xC100, !gpu_enabled(), 1, 0};
        std::memcpy(gp<void>(c.arg(1)), can, sizeof can);
    }
    return st::SUCCESS;
}

// NtUserCreateDCompositionHwndTarget(hwnd, topmost, handle* out)
NTSYS(NtUserCreateDCompositionHwndTarget) {
    if (!window(c.arg(0)) || !c.arg(2)) return 0;
    auto t = std::make_shared<Target>();
    t->hwnd = c.arg(0);
    put_word(c.arg(2), handles().insert(t, 0x1F0003));
    return 1;
}
NTSYS(NtUserDestroyDCompositionHwndTarget) { return 1; }

// Each process can obtain more than one handle for a window. Keep them
// referring to the same event while a caller holds a handle.
static std::map<u64, std::weak_ptr<Event>> resize_events;
NTSYS(NtUserGetResizeDCompositionSynchronizationObject) {
    Window* w = window(c.arg(0));
    if (!w || !AddressSpace::get().writable(c.arg(1), programs_own(c.arg(1)) ? 4 : 8)) return 0;
    std::erase_if(resize_events, [](const auto& e) { return e.second.expired(); });
    auto& ref = resize_events[w->hwnd];
    auto event = ref.lock();
    if (!event) ref = event = std::make_shared<Event>(true, true);
    put_word(c.arg(1), handles().insert(event, 0x1F0003));
    return 1;
}

NTSYS(NtUserLayoutCompleted) {
    Window* w = window(c.arg(0));
    if (!w) return 0;
    auto it = resize_events.find(w->hwnd);
    if (it != resize_events.end()) {
        if (auto event = it->second.lock()) {
            std::lock_guard lock(wait_mutex());
            event->set(true);
        }
    }
    return 1;
}

// NtCreateCompositionInputSink({size, 4 x {what hears of a kind of input (2: a window, 0: nothing), that window:8, ...}}*, handle* out).
// WinUI 3 gives the same window four times, and XAML in a window of its own three times. A sink for no window is one as well: where
// DirectComposition asks for one with each target, nothing that is composed would be seen without it.
NTSYS(NtCreateCompositionInputSink) {
    auto& vm = AddressSpace::get();
    const u64 desc = c.arg(0), out = c.arg(1);
    if (!vm.readable(desc, sizeof(u32)) || !vm.writable(out, programs_own(out) ? 4 : 8)) return st::ACCESS_VIOLATION;
    const u32 size = *gp<u32>(desc);
    u64 hwnd = 0;
    for (u32 i = 0, at = 8; i < 4 && at + 0x10 <= size; ++i, at += 0x38) {
        if (!vm.readable(desc + at, 0x10)) return st::ACCESS_VIOLATION;
        if (*gp<u32>(desc + at) != 2) continue;
        const Window* w = window(*gp<u64>(desc + at + 8));
        if (!w || w->dead || w->destroying) return st::INVALID_PARAMETER;
        if (w->pid != static_cast<u32>(process().pid)) return st::ACCESS_DENIED;
        if (!i) hwnd = w->hwnd;
    }
    auto sink = std::make_shared<InputSink>(hwnd);
    sink->grantable = 0x20003;
    put_word(out, handles().insert(sink, sink->grantable));
    g_sinks = true;
    return st::SUCCESS;
}

NTSYS(NtQueryCompositionInputSinkLuid) {
    HandleEntry e;
    if (!handles().entry(c.arg(0), e)) return st::INVALID_HANDLE;
    auto sink = as<InputSink>(e.obj);
    if (!sink || e.obj->type != pn::ObjType::Composition) return st::OBJECT_TYPE_MISMATCH;
    if (!(e.access & 1)) return st::ACCESS_DENIED;
    const u64 out = c.arg(1);
    if (!AddressSpace::get().writable(out, sizeof(u64))) return st::ACCESS_VIOLATION;
    std::memcpy(gp<void>(out), &sink->luid, sizeof(sink->luid));
    return st::SUCCESS;
}

// NtDCompositionSetChannelConnectionId(channel, ...): associates a composition channel with a connection id.
NTSYS(NtDCompositionSetChannelConnectionId) {
    return object_as<Channel>(c.arg(0)) ? st::SUCCESS : st::INVALID_HANDLE;
}

// NtCompositionSetDropTarget(sink, ...): registers a drop target on a composition input sink.
NTSYS(NtCompositionSetDropTarget) { return st::SUCCESS; }

}  // namespace pn::win32k
