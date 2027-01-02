// The device that gives pictures of windows and of the screen, \Device\PntCapture: driver/common/capture.hpp. On Windows the window
// manager hands them on as it composes. Here they are read, by the program that wants them, from where the host has them too.
#include "capture.hpp"

#include <algorithm>
#include <cstring>

#include "../../../driver/common/capture.hpp"
#include "../vm.hpp"
#include "../win32k/draw.hpp"
#include "../win32k/window.hpp"

namespace pn {
namespace {

using namespace win32k;
using capture::Picture, capture::Request;

// With the user lock held. True: p says what there is, and a new picture is copied.
bool look(const Request& r, Picture& p) {
    Display& d = display();
    Window* w = nullptr;
    Rect at{0, 0, screen_w(), screen_h()};
    d.direct_watched = now_ms();  // frames that go to the display directly are to be in their windows too, for as long as this is so
    if (r.window) {
        w = window(r.window);
        if (!w || w->destroying) return p.state = capture::kGone, true;
        if (!really_visible(w) || (w->style() & WS_MINIMIZE)) return p.state = capture::kHidden, false;
        at = w->rect();
        p.number = d.changes;
        if (now_ms() < d.not_before) return false;  // it is about to paint itself
    } else {
        p.number = screen_frames() + 1;
    }
    p.left = at.left, p.top = at.top, p.width = at.width(), p.height = at.height();
    if (at.empty() || p.number == r.seen) return false;
    p.state = capture::kNew;
    const size_t count = size_t(at.width()) * at.height();
    if (count > r.room) return p.number = r.seen, true;
    u32* to = gp<u32>(r.pixels);
    if (w) window_picture(w, at, to, true);
    else std::memcpy(to, screen_pixels(), count * 4);
    for (size_t i = 0; i < count; ++i) to[i] |= 0xFF000000u;
    return true;
}

}  // namespace

NTSTATUS capture_ioctl(u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info) {
    if (code != capture::kRead) return st::INVALID_DEVICE_REQUEST;
    if (!in || in_len < sizeof(Request)) return st::INVALID_PARAMETER;
    if (!out || out_len < sizeof(Picture)) return st::BUFFER_TOO_SMALL;
    const Request r = *gp<Request>(in);
    if (r.room && !AddressSpace::get().writable(r.pixels, u64(r.room) * 4)) return st::ACCESS_VIOLATION;
    Picture p{};
    const u64 until = now_ms() + std::min(r.wait, 10000u);
    for (;;) {
        u64 now = now_ms(), soon = until;
        Display& d = display();
        const u32 seen = d.captured.seq.load(std::memory_order_acquire);
        {
            UserGuard g;
            // The screen is not composed while nobody looks at it: what changed before this is not in its picture yet.
            if (d.captured_until.exchange(now + 1000) < now && !r.window) damage(Rect{0, 0, screen_w(), screen_h()});
            p.state = capture::kSame;
            if (look(r, p)) break;
            if (r.window && d.not_before > now) soon = std::min<u64>(soon, d.not_before);
        }
        now = now_ms();
        if (now >= until) break;
        d.captured.wait(seen, std::clamp<u64>(soon > now ? soon - now : 0, 1, 500));
    }
    *gp<Picture>(out) = p;
    info = sizeof p;
    return st::SUCCESS;
}

}  // namespace pn
