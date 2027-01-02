// Moving and sizing a window with the pointer or the arrow keys.
#include "../boot.hpp"
#include "../syscall.hpp"
#include "draw.hpp"
#include "window.hpp"

namespace pn::win32k {

static u64 send_rect(Call& c, Window* w, u32 msg, u64 wp, Rect& r) {
    HeapBlock b(sizeof(Rect));
    *gp<Rect>(b.p) = r;
    u64 res = send_message(c, w, msg, wp, b.p);
    r = *gp<Rect>(b.p);
    return res;
}

static bool same(const Rect& a, const Rect& b) { return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom; }

static bool snap_bar_visible() {
    for (Window* k = desktop()->first_child(); k; k = k->next())
        if (k->visible() && !k->destroying && k->cls && str(k->cls->name) == u"PntSnapBar") return true;
    return false;
}

// A window that is let go with the pointer at the left or the right edge of the screen gets that half of it, and at the top all of it.
// before: where it was when the drag began.
static void snap(Call& c, Window* w, i32 x, i32 y, const Rect& before, const MinMaxInfo& mm) {
    if (!w->top_level() || w->view_w) return;
    if (snap_bar_visible()) return;  // shell's Snap Layouts bar owns the drop when visible
    const Rect work = work_area();
    const i32 near = dp(8);  // a finger does not get to the last pixel
    if (y < work.top + near) {
        if (!(w->style() & WS_MAXIMIZEBOX)) return;
        show_window(c, w, 3);
        if (!w->dead && (w->style() & WS_MAXIMIZE)) w->normal = before;
        return;
    }
    const bool left = x < work.left + near;
    // Half of an upright screen is too narrow for most programs.
    if ((!left && x < work.right - near) || !(w->style() & WS_THICKFRAME) || work.height() > work.width()) return;
    const i32 edge = frame_width(w) - 1;  // the frame's part that cannot be seen
    const i32 cx = std::clamp(work.width() / 2 + 2 * edge, mm.min_track[0], mm.max_track[0]);
    const i32 at = left ? work.left - edge : work.right + edge - cx;
    set_window_pos(c, w, 0, at, work.top, cx, work.height() + edge, 0x14);
    if (w->dead) return;
    w->snapped = w->rect();
    w->before_snap = before;
}

// hit: HTCAPTION 2 moves; HTLEFT 10 ... HTBOTTOMRIGHT 17 size.
void move_size_loop(Call& c, Window* w, u32 hit, bool keyboard) {
    u64 h = w->hwnd;
    Queue& q = queue_of(w->tid);
    // A program may ask for it when the button is up again, after a tap on the title bar that it draws. Windows does nothing
    // then. Here the window would go along with the pointer, and have the mouse to itself, with no button to end it.
    if (!keyboard && !(q.keys[1] & 0x80)) return;
    i32 sx, sy;
    if (keyboard) set_cursor_pos((w->rect().left + w->rect().right) / 2, w->rect().top + dp(12));
    cursor_pos(sx, sy);
    if (!keyboard && (q.last.x || q.last.y)) {
        // Where the message that the program handles found the pointer, which may be further by now. The place in the command
        // itself says nothing: programs that draw their own title bar give the command too, Qt with 0 for it and LINE with -1.
        sx = q.last.x;
        sy = q.last.y;
    }
    bool move = hit == 2;
    if (move && (w->style() & WS_MINIMIZE)) return;
    bool maximized = (w->style() & WS_MAXIMIZE) != 0;
    if (maximized && !move) return;
    bool left = hit == 10 || hit == 13 || hit == 16, right = hit == 11 || hit == 14 || hit == 17;
    bool top = hit == 12 || hit == 13 || hit == 14, bottom = hit == 15 || hit == 16 || hit == 17;
    MinMaxInfo mm = min_max_info(c, w);
    if (w->dead) return;
    change_capture(c, q, h);
    if (w->dead) return;
    Rect start = w->rect(), now = start;
    q.move_size = h;
    send_message(c, w, 0x231 /*WM_ENTERSIZEMOVE*/, 0, 0);
    bool moved = false, cancelled = false, dropped = false;
    i32 drop_x = 0, drop_y = 0;
    u64 last_resize_ms = 0;
    // A window of that size, where the pointer has its caption at the same part of the width.
    auto held = [&](const Rect& size, i32 y) {
        const i32 x = sx - static_cast<i32>(i64(sx - start.left) * size.width() / std::max(1, start.width()));
        return Rect{x, y, x + size.width(), y + size.height()};
    };
    while (window(h) && q.capture == h) {
        Msg m;
        // The program may have taken the end of the drag out of the queue itself, from a timer: Chrome and Edge look there for messages.
        const bool taken = !keyboard && !(q.keys[1] & 0x80);
        if (taken) m = {}, m.message = 0x202, cursor_pos(m.x, m.y);
        else if (!next_message(c, q, 0, 0, 0, true, m)) {
            wait_for_message(q);
            continue;
        }
        // Coalesce consecutive queued WM_MOUSEMOVE events so dragging/resizing always tracks the latest pointer position.
        if (!keyboard && m.message == 0x200) {
            while (!q.posted.empty() && q.posted.front().message == 0x200) {
                m = q.posted.front();
                q.posted.pop_front();
            }
            if (q.posted.empty()) {
                i32 lx, ly;
                cursor_pos(lx, ly);
                m.x = lx;
                m.y = ly;
            }
        }
        bool done = false;
        if (m.message == 0x100 || m.message == 0x104) {
            i32 dx = 0, dy = 0;
            switch (m.wParam) {
            case 0x1B: cancelled = done = true; break;
            case 0x0D: done = true; break;
            case 0x25: dx = -10; break;
            case 0x27: dx = 10; break;
            case 0x26: dy = -10; break;
            case 0x28: dy = 10; break;
            }
            if (dx || dy) {
                i32 x, y;
                cursor_pos(x, y);
                set_cursor_pos(x + dx, y + dy);
                cursor_pos(m.x, m.y);
                if (keyboard && !move && !left && !right && !top && !bottom) {
                    left = dx < 0; right = dx > 0; top = dy < 0; bottom = dy > 0;
                }
                m.message = 0x200;
            }
        }
        if (m.message == 0x200 || m.message == 0x202) {
            i32 dx = m.x - sx, dy = m.y - sy;
            if (m.message == 0x202) done = true;
            if (!moved && !keyboard && std::abs(dx) < 4 && std::abs(dy) < 4) {
                if (done) break;
                continue;
            }
            if (maximized && move) {
                // Dragging a maximized window takes it off the maximized size, under the pointer.
                if (!moved && dy < 8 && std::abs(dx) < 24 && !done) continue;
                if (done && !moved) break;
                w->normal = held(w->have_normal ? w->normal : start, start.top + 8);
                w->have_normal = true;
                show_window(c, w, 9);
                if (w->dead) return;
                maximized = false;
                start = now = w->rect();
            } else if (move && !moved && !w->snapped.empty() && same(start, w->snapped)) {
                const Rect r = held(w->before_snap, start.top);
                set_window_pos(c, w, 0, r.left, r.top, r.width(), r.height(), 0x14);
                if (w->dead) return;
                start = now = w->rect();
            }
            moved = true;
            Rect r = start;
            if (move) {
                // The caption stays where a finger can reach it.
                dy = std::max(dy, -start.top);
                dy = std::min(dy, screen_h() - dp(24) - start.top);
                r = offset(start, dx, dy);
            } else {
                if (left) r.left = std::clamp(r.left + dx, r.right - mm.max_track[0], r.right - mm.min_track[0]);
                if (right) r.right = std::clamp(r.right + dx, r.left + mm.min_track[0], r.left + mm.max_track[0]);
                if (top) r.top = std::clamp(r.top + dy, r.bottom - mm.max_track[1], r.bottom - mm.min_track[1]);
                if (bottom) r.bottom = std::clamp(r.bottom + dy, r.top + mm.min_track[1], r.top + mm.max_track[1]);
            }
            if (r.left != now.left || r.top != now.top || r.right != now.right || r.bottom != now.bottom) {
                // Frame-pace live edge resizing (~60Hz) so heavy Win32 apps (e.g. Explorer) don't stutter with back-to-back synchronous repaints.
                const u64 tnow = now_ms();
                if (!move && !done && tnow - last_resize_ms < 16) continue;
                last_resize_ms = tnow;
                static const u8 edge[] = {1, 2, 3, 4, 5, 6, 7, 8};  // WMSZ_* for HTLEFT..HTBOTTOMRIGHT
                send_rect(c, w, move ? 0x216 /*WM_MOVING*/ : 0x214 /*WM_SIZING*/, move ? 9 : edge[(hit - 10) & 7], r);
                if (w->dead) return;
                now = r;
                const Rect at = to_parent(w, r);
                // Nobody is to see it between two sizes, with a part that is still blank. A program that is slow does not
                // stop the picture for long.
                if (!move) display().not_before = now_ms() + 100;
                set_window_pos(c, w, 0, at.left, at.top, r.width(), r.height(), 0x14 | (move ? 1 : 0));
                if (!move && !w->dead) update_now(c, w);
                if (!move) {
                    display().not_before = 0;
                    display().ev.notify_all();
                }
                if (w->dead) return;
            }
            if (done) {
                dropped = move;
                drop_x = m.x, drop_y = m.y;
                break;
            }
            continue;
        }
        if (done) break;
        dispatch(c, m);
    }
    q.move_size = 0;
    if (q.capture == h) change_capture(c, q, 0);
    if (!window(h)) return;
    if (cancelled && moved) {
        const Rect at = to_parent(w, start);
        set_window_pos(c, w, 0, at.left, at.top, start.width(), start.height(), 0x14);
    } else if (dropped) {
        snap(c, w, drop_x, drop_y, start, mm);
    }
    if (!w->dead) send_message(c, w, 0x232 /*WM_EXITSIZEMOVE*/, 0, 0);
}

}  // namespace pn::win32k
