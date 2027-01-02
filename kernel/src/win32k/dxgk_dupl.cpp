// DXGI desktop duplication (IDXGIOutput1::DuplicateOutput), with which programs record the screen or send it elsewhere. On Windows the
// window manager draws the desktop into three textures of the program's in turn, each with a keyed mutex: 1 is the program's turn.
// Here nobody draws ahead: the pixels are brought when the program asks for its turn, so that they are never old and cost nothing else.
#include <algorithm>
#include <cstring>

#include "../boot.hpp"
#include "../syscall.hpp"
#include "draw.hpp"
#include "dxgk.hpp"
#include "window.hpp"

namespace pn::win32k {

int texture_to_send(const pn::Object& handle);

namespace {
using namespace dxgk;

struct Surface {
    std::shared_ptr<pn::Object> handle;
    std::shared_ptr<dxgk::Object> mutex, pixels;
    u64 number = 0;  // the picture that is in it
};
struct Duplication {
    std::mutex mu;
    std::vector<Surface> surfaces;
    u32 turn = 0;
    i32 width = 0, height = 0;
    bool lost = false;  // the screen has another size: the program is to begin anew
    std::vector<u32> last;  // the picture that the program had last
    u64 number = 0;
    std::vector<Rect> changed;
    // The pointer.
    bool seen = false, visible = false;
    i32 x = 0, y = 0;
    u64 cursor = 0;
    PointerShape shape;
    // Of the last frame.
    u64 presented = 0, moved = 0;
    u32 pictures = 0;
    bool new_shape = false;
};
// A program has one at most, as it has one screen.
std::mutex g_dupl_mu;
std::shared_ptr<Duplication> g_dupl;

std::shared_ptr<Duplication> duplication() {
    std::lock_guard lk(g_dupl_mu);
    return g_dupl;
}

// Takes what is different on the screen, with the user lock held. False: nothing is.
bool take_picture(Duplication& d) {
    const u32* from = screen_pixels();
    const size_t w = size_t(d.width);
    const bool first = d.last.empty();
    if (first) d.last.assign(w * d.height, 0);
    d.changed.clear();
    for (i32 y = 0; y < d.height; ++y) {
        const u32* now = from + y * w;
        u32* old = d.last.data() + y * w;
        if (!first && !std::memcmp(now, old, w * 4)) continue;
        i32 left = 0, right = d.width;
        if (!first) {
            while (now[left] == old[left]) ++left;
            while (now[right - 1] == old[right - 1]) --right;
        }
        std::memcpy(old + left, now + left, size_t(right - left) * 4);
        // Rows that are near each other are one part: a program copies each by itself.
        if (!d.changed.empty() && y - d.changed.back().bottom < 16) {
            Rect& r = d.changed.back();
            r.left = std::min(r.left, left), r.right = std::max(r.right, right), r.bottom = y + 1;
        } else {
            d.changed.push_back({left, y, right, y + 1});
        }
    }
    return !d.changed.empty();
}

bool take_pointer(Duplication& d) {
    const Input& in = input_state();
    const bool visible = pointer_shape() != 0;
    const bool other = visible && (in.cursor != d.cursor || d.shape.bits.empty());
    if (other) {
        PointerShape p;
        if (pointer_shape_of(in.cursor, p)) d.shape = std::move(p), d.new_shape = true;
        d.cursor = in.cursor;
    }
    const i32 x = in.x - d.shape.hot_x, y = in.y - d.shape.hot_y;
    const bool moved = !d.seen || visible != d.visible || x != d.x || y != d.y;
    d.seen = true, d.visible = visible, d.x = x, d.y = y;
    return moved || d.new_shape;
}

void fill(const Duplication& d, const Surface& s) {
    const bool rgba = s.pixels->what.format == 28;  // DXGI_FORMAT_R8G8B8A8_UNORM
    const size_t w = size_t(d.width);
    auto row = [&](u8* at, i32 y) {
        const u32* in = d.last.data() + y * w;
        u32* out = reinterpret_cast<u32*>(at);
        if (rgba) for (size_t i = 0; i < w; ++i) out[i] = 0xFF000000u | (in[i] & 0xFF00) | (in[i] >> 16 & 0xFF) | (in[i] & 0xFF) << 16;
        else for (size_t i = 0; i < w; ++i) out[i] = 0xFF000000u | in[i];
    };
    if (const auto& c = s.pixels->crossing) {
        gpu::Exchange& x = *c->at;
        const u32 v = (x.version + 1) | 1;
        __atomic_store_n(&x.version, v, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (i32 y = 0; y < d.height; ++y) row(reinterpret_cast<u8*>(&x) + x.pixels + y * w * 4, y);
        __atomic_store_n(&x.version, v + 1, __ATOMIC_RELEASE);
    } else {
        for (i32 y = 0; y < d.height; ++y) row(gp<u8>(s.pixels->memory + u64(y) * s.pixels->what.pitch), y);
    }
}

}  // namespace

namespace dxgk {
// The program wants its turn with a texture: true if that is one of these, and then s says how it went. left is as for a keyed mutex.
bool duplicate_frame(const std::shared_ptr<Object>& mutex, u64 key, i64 left, NTSTATUS& s) {
    if (key != 1) return false;
    auto d = duplication();
    if (!d) return false;
    std::lock_guard lk(d->mu);
    auto at = std::find_if(d->surfaces.begin(), d->surfaces.end(), [&](const Surface& x) { return x.mutex == mutex; });
    if (at == d->surfaces.end()) return false;
    s = st::SUCCESS;
    const u64 until = left < 0 ? ~0ull : now_ms() + u64(left) / 10'000;
    d->presented = d->moved = 0, d->pictures = 0;
    for (;;) {
        Display& all = display();
        const u32 seen = all.captured.seq.load(std::memory_order_acquire);
        {
            UserGuard g;
            if (screen_w() != d->width || screen_h() != d->height) return d->lost = true;  // it hears so when it asks about the frame
            const u64 now = now_ms();
            // The screen is not composed while nobody looks at it: what changed before this is not in its picture yet.
            all.direct_watched = now;  // frames that go to the display directly are to be in their windows too
            if (all.captured_until.exchange(now + 1000) < now) damage(Rect{0, 0, screen_w(), screen_h()});
            if (const u64 number = screen_frames() + 1; number != d->number) {
                if (take_picture(*d)) d->presented = performance_counter(), d->pictures = d->number ? u32(number - d->number) : 1;
                d->number = number;
            }
            if (take_pointer(*d)) d->moved = performance_counter();
        }
        if (d->presented || d->moved) break;
        const u64 now = now_ms();
        if (now >= until) return s = st::TIMEOUT, true;
        all.captured.wait(seen, std::min<u64>(until - now, 10));  // nobody says that the mouse has moved
    }
    if (at->number != d->number) fill(*d, *at), at->number = d->number;
    return true;
}
}  // namespace dxgk

// D3DKMT_CREATE_OUTPUTDUPL {hAdapter, source, count, how many there are to be@0xC out, the textures' handles@0x10, flags@0x28}. The first
// call has none and asks how many.
NTSYS(NtGdiDdDDICreateOutputDupl) {
    u64 p = c.arg(0);
    if (!p || !is_adapter(*gp<u32>(p)) || gp<u32>(p)[1]) return st::INVALID_PARAMETER;
    constexpr u32 kSurfaces = 3;
    const u32 count = gp<u32>(p)[2];
    gp<u32>(p)[3] = kSurfaces;
    if (duplication()) return 0xC0000718;  // STATUS_ALREADY_REGISTERED: one for each program
    if (!count) return st::SUCCESS;
    if (count != kSurfaces) return st::INVALID_PARAMETER;
    auto d = std::make_shared<Duplication>();
    d->width = screen_w(), d->height = screen_h();
    for (u32 i = 0; i < count; ++i) {
        NTSTATUS s = st::SUCCESS;
        Surface x;
        x.handle = ref_as<pn::Object>(gp<u64>(p + 0x10)[i], pn::ObjType::Graphics, s);
        if (!x.handle) return s;
        for (auto& o : shared_objects(*x.handle)) {
            if (o->type == Object::KeyedMutex) x.mutex = o;
            if (o->type == Object::Resource && o->whole.size() == 1) x.pixels = o->whole[0];
        }
        if (!x.mutex || !x.pixels) return st::INVALID_PARAMETER;
        const auto& what = x.pixels->what;
        if (i32(what.width) != d->width || i32(what.height) != d->height || (what.format != 87 && what.format != 28)) return st::NOT_SUPPORTED;
        // The driver has the picture in an image of the GPU's: it takes what comes as it does from another process.
        if (texture_to_send(*x.handle) < 0 && (!x.pixels->memory || u64(what.pitch) * what.height > x.pixels->size)) return st::NOT_SUPPORTED;
        d->surfaces.push_back(std::move(x));
    }
    std::lock_guard lk(g_dupl_mu);
    if (g_dupl) return 0xC0000718;
    g_dupl = std::move(d);
    return st::SUCCESS;
}
NTSYS(NtGdiDdDDIDestroyOutputDupl) {
    std::shared_ptr<Duplication> gone;  // goes after the lock
    std::lock_guard lk(g_dupl_mu);
    return g_dupl ? gone.swap(g_dupl), st::SUCCESS : st::INVALID_PARAMETER;
}

// {hAdapter, source, DXGI_OUTDUPL_FRAME_INFO@8}
NTSYS(NtGdiDdDDIOutputDuplGetFrameInfo) {
    u64 p = c.arg(0);
    auto d = duplication();
    if (!p || !d) return st::INVALID_PARAMETER;
    std::lock_guard lk(d->mu);
    if (d->lost) return st::NOT_FOUND;  // DXGI_ERROR_ACCESS_LOST
    gp<u64>(p + 8)[0] = d->presented;
    gp<u64>(p + 8)[1] = d->moved;
    gp<u32>(p + 0x18)[0] = d->pictures;
    gp<u32>(p + 0x18)[1] = 0;  // the parts are not more than what has changed: RectsCoalesced would say so
    gp<u32>(p + 0x18)[2] = 0;  // ProtectedContentMaskedOut
    gp<i32>(p + 0x24)[0] = d->x;
    gp<i32>(p + 0x24)[1] = d->y;
    gp<u32>(p + 0x24)[2] = d->visible;
    gp<u32>(p + 0x24)[3] = d->presented ? u32(d->changed.size() * sizeof(Rect)) : 0;
    gp<u32>(p + 0x24)[4] = d->new_shape ? u32(d->shape.bits.size()) : 0;
    return st::SUCCESS;
}

// {hAdapter, source, kind@8 (0: what has changed, 1: what has moved), size@0xC, buffer@0x10, how much there is@0x18 out}
NTSYS(NtGdiDdDDIOutputDuplGetMetaData) {
    u64 p = c.arg(0);
    auto d = duplication();
    if (!p || !d || gp<u32>(p)[2] > 1) return st::INVALID_PARAMETER;
    std::lock_guard lk(d->mu);
    const u32 size = gp<u32>(p)[2] || !d->presented ? 0 : u32(d->changed.size() * sizeof(Rect));
    *gp<u32>(p + 0x18) = size;
    if (gp<u32>(p)[3] < size) return st::BUFFER_TOO_SMALL;
    if (size) std::memcpy(gp<void>(*gp<u64>(p + 0x10)), d->changed.data(), size);
    return st::SUCCESS;
}

// {hAdapter, source, size@8, buffer@0x10, how much there is@0x18 out, DXGI_OUTDUPL_POINTER_SHAPE_INFO@0x1C}
NTSYS(NtGdiDdDDIOutputDuplGetPointerShapeData) {
    u64 p = c.arg(0);
    auto d = duplication();
    if (!p || !d) return st::INVALID_PARAMETER;
    std::lock_guard lk(d->mu);
    const PointerShape& s = d->shape;
    *gp<u32>(p + 0x18) = u32(s.bits.size());
    if (gp<u32>(p)[2] < s.bits.size()) return st::BUFFER_TOO_SMALL;
    if (!s.bits.empty()) std::memcpy(gp<void>(*gp<u64>(p + 0x10)), s.bits.data(), s.bits.size());
    const u32 info[] = {s.type, s.width, s.height, s.pitch, u32(s.hot_x), u32(s.hot_y)};
    std::memcpy(gp<void>(p + 0x1C), info, sizeof info);
    return st::SUCCESS;
}

// {hAdapter, source, which texture is next@8 out}
NTSYS(NtGdiDdDDIOutputDuplReleaseFrame) {
    u64 p = c.arg(0);
    auto d = duplication();
    if (!p || !d) return st::INVALID_PARAMETER;
    std::lock_guard lk(d->mu);
    d->new_shape = false;
    *gp<u32>(p + 8) = d->turn = (d->turn + 1) % u32(d->surfaces.size());
    return d->lost ? st::NOT_FOUND : st::SUCCESS;
}

}  // namespace pn::win32k
