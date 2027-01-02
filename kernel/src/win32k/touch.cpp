// Fingers as touches: WM_POINTER messages and WM_TOUCH, and the touch screen that programs are told of.
//
// What a program does not take, it gives to DefWindowProc. As on Windows a finger is a mouse then: a tap is a click, held down it is the
// right button, and a finger that moves scrolls or drags.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../boot.hpp"
#include "../log.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"
#include "internal.hpp"
#include "window.hpp"

namespace pn::win32k {

namespace {

constexpr u32 WM_TOUCH = 0x240, WM_POINTERUPDATE = 0x245, WM_POINTERDOWN = 0x246, WM_POINTERUP = 0x247, WM_POINTERENTER = 0x249,
              WM_POINTERLEAVE = 0x24A, WM_POINTERACTIVATE = 0x24B;
// POINTER_FLAG_*; the low 16 bits come with the message.
constexpr u32 NEW = 1, INRANGE = 2, INCONTACT = 4, FIRSTBUTTON = 0x10, PRIMARY = 0x2000, CONFIDENCE = 0x4000, DOWN = 0x10000,
              UPDATE = 0x20000, UP = 0x40000;
constexpr u32 kMost = 10;         // fingers at once
constexpr u32 kTouchHandle = 0x70000000;  // | frame: what WM_TOUCH brings until user32 makes its own of it
constexpr u32 kLongPress = 500;

struct Contact {
    u32 id, flags;
    u64 hwnd;
    i32 x, y;
};

struct Frame {
    u32 id = 0, count = 0, time = 0;
    u64 counter = 0;
    Contact at[kMost];
};

enum class Is : u8 { Unknown, Touch, Mouse };

struct Finger {
    u32 id = 0;    // as programs know it
    i32 key = 0;   // as the one who told of it does
    bool down = false, primary = false;
    u64 hwnd = 0;
    i32 x = 0, y = 0;
    // What the window's thread makes of it.
    Is is = Is::Unknown;
    u32 taken = 0;   // the frame of its last message that was taken
    u32 since = 0;   // when it came down
    i32 from_x = 0, from_y = 0, last_x = 0, last_y = 0;
    u8 mouse = 0;    // 0 waits, 1 scrolls, 2 drags
    i32 rest = 0;    // less than a unit of the wheel
};

struct Touches {
    bool screen = false;
    u32 next_id = 2, next_frame = 1;
    Finger fingers[32];  // by id: the last ones, as their messages may still be on the way
    Frame frames[64];
};
Touches& touches() { return shared_state<Touches>(SLOT_TOUCH); }

Finger* finger(u32 id) {
    Finger& f = touches().fingers[id % 32];
    return id && f.id == id ? &f : nullptr;
}

Frame* frame(u32 id) {
    Frame& f = touches().frames[id % 64];
    return id && f.id == id ? &f : nullptr;
}

const Contact* contact(u32 frame_id, u32 id) {
    if (Frame* f = frame(frame_id))
        for (u32 i = 0; i < f->count; ++i)
            if (f->at[i].id == id) return &f->at[i];
    return nullptr;
}

u64 point(i32 x, i32 y) { return u64(u32(x) & 0xFFFF) | (u64(u32(y) & 0xFFFF) << 16); }

struct Told {
    i32 key, x, y;
    u32 what;  // 0 down, 1 there, 2 up
};

void fingers_came(const Told* told, u32 n) {
    Touches& t = touches();
    const u32 now = static_cast<u32>(now_ms());
    struct Now { Finger* f; u32 flags; bool changed; } all[kMost];
    u32 count = 0;
    u32 down = 0;
    for (auto& f : t.fingers) down += f.down;
    for (u32 i = 0; i < n; ++i) {
        const Told& o = told[i];
        Finger* f = nullptr;
        for (auto& k : t.fingers)
            if (k.down && k.key == o.key) f = &k;
        if (!f) {
            if (o.what != 0 || down >= kMost || count >= kMost) continue;
            Window* w = window_from_point(o.x, o.y);
            if (!w) continue;
            u32 id = t.next_id;
            while (t.fingers[id % 32].down) ++id;
            t.next_id = id >= 0xFFF0 ? 2 : id + 1;
            f = &t.fingers[id % 32];
            *f = Finger{};
            f->id = id;
            f->key = o.key;
            f->down = true;
            f->primary = !down++;
            f->hwnd = w->hwnd;
            f->x = f->from_x = f->last_x = o.x;
            f->y = f->from_y = f->last_y = o.y;
            f->since = now;
            if (w->server_proc || !w->tid) f->is = Is::Mouse;  // a menu
            all[count++] = {f, DOWN | NEW | INRANGE | INCONTACT | FIRSTBUTTON, true};
        } else if (count < kMost) {
            const bool up = o.what == 2, moved = f->x != o.x || f->y != o.y;
            f->x = o.x;
            f->y = o.y;
            if (up) f->down = false;
            all[count++] = {f, up ? UP : UPDATE | INRANGE | INCONTACT | FIRSTBUTTON, up || moved};
        }
    }
    bool any = false;
    for (u32 i = 0; i < count; ++i) any |= all[i].changed;
    if (!any) return;
    Frame& fr = t.frames[t.next_frame % 64];
    fr = Frame{};
    fr.id = t.next_frame;
    t.next_frame = t.next_frame == 0xFFFFFF ? 1 : t.next_frame + 1;
    fr.time = now;
    fr.counter = performance_counter();
    for (u32 i = 0; i < count; ++i)
        fr.at[fr.count++] = {all[i].f->id, all[i].flags | CONFIDENCE | (all[i].f->primary ? PRIMARY : 0), all[i].f->hwnd, all[i].f->x, all[i].f->y};
    for (u32 i = 0; i < count; ++i) {
        const Contact& k = fr.at[i];
        Window* w = window(k.hwnd);
        if (!w || !w->tid) continue;
        Queue& q = queue_of(w->tid);
        auto send = [&](u32 msg, u32 flags) {
            Msg m{w->hwnd, msg, u64(k.id) | u64(flags & 0xFFFF) << 16, point(k.x, k.y), now, k.x, k.y};
            m.frame = fr.id;
            q.input.push_back(m);
        };
        if (k.flags & UPDATE) {
            // Moves run together, as those of a mouse do.
            bool joined = false;
            for (size_t j = q.input.size(); j-- > 0 && q.input[j].frame && q.input[j].message == WM_POINTERUPDATE;) {
                Msg& m = q.input[j];
                if (static_cast<u16>(m.wParam) != k.id) continue;
                m.lParam = point(k.x, k.y);
                m.x = k.x, m.y = k.y;
                m.time = now;
                m.frame = fr.id;
                joined = true;
                break;
            }
            if (!joined) send(WM_POINTERUPDATE, k.flags);
        } else if (k.flags & DOWN) {
            send(WM_POINTERENTER, k.flags & ~(INCONTACT | FIRSTBUTTON));
            send(WM_POINTERDOWN, k.flags);
        } else {
            send(WM_POINTERUP, k.flags);
            send(WM_POINTERLEAVE, k.flags);
        }
        q.notify(0x4 | 0x1000);  // QS_MOUSEBUTTON, which every program waits for, and QS_POINTER
    }
}

// What the mouse does for a finger that no program wanted. The first one only, as on Windows.
void as_mouse(Finger& f, u32 msg, i32 x, i32 y, u32 time, bool plain) {
    if (!f.primary) return;
    const i32 step = dp(48);  // a notch of the wheel
    switch (msg) {
    case WM_POINTERDOWN:
        mouse_by_touch(x, y, plain ? 1 : 0);
        break;
    case WM_POINTERUPDATE: {
        if (plain) return mouse_by_touch(x, y, 1);
        if (!f.mouse) {
            if (std::hypot(x - f.from_x, y - f.from_y) < dp(8)) return;
            const Input& in = input_state();
            const bool known = in.touch_x == f.from_x && in.touch_y == f.from_y;
            f.mouse = known && in.touch == 2 ? 2 : 1;
            if (f.mouse == 2) mouse_by_touch(f.from_x, f.from_y, 1);
        }
        if (f.mouse == 2) return mouse_by_touch(x, y, 1);
        const bool sideways = std::abs(x - f.from_x) > std::abs(y - f.from_y);
        f.rest += (sideways ? f.last_x - x : y - f.last_y) * 120;
        f.last_x = x;
        f.last_y = y;
        if (const i32 by = f.rest / step) {
            f.rest -= by * step;
            wheel_by_touch(by, sideways);
        }
        break;
    }
    case WM_POINTERUP:
        if (!plain && !f.mouse) mouse_by_touch(f.from_x, f.from_y, time - f.since >= kLongPress ? 2 : 1), x = f.from_x, y = f.from_y;
        if (plain || f.mouse != 1) mouse_by_touch(x, y, 0);
        break;
    }
}

Window* touch_window(Window* w) {
    for (; w && w != desktop(); w = w->child() ? w->parent() : nullptr)
        if (w->touches) return w;
    return nullptr;
}

// A finger has come down on one of this thread's windows: which it is, and whether it is on the program's part of it.
Is ask(Call& c, Finger& f) {
    const u32 id = f.id;
    Window* w = window(f.hwnd);
    u64 hit = 1;
    for (int guard = 0; w && guard < 32; ++guard) {
        hit = send_message(c, w, 0x84 /*WM_NCHITTEST*/, 0, point(f.from_x, f.from_y));
        if (w->dead) return Is::Mouse;
        if (static_cast<i32>(hit) != -1) break;  // HTTRANSPARENT: what is behind it
        w = w->child() ? w->parent() : nullptr;
        if (w == desktop()) w = nullptr;
    }
    if (!w || hit != 1 || !enabled(w)) return Is::Mouse;
    Finger* now = finger(id);  // the queue and the fingers may have gone on meanwhile
    if (!now) return Is::Mouse;
    now->hwnd = w->hwnd;
    Window* top = w->top();
    if (top->cls && str(top->cls->name) == u"Shell_TrayWnd") return Is::Mouse;  // the taskbar: Start closes when something else is activated
    if (queue_of(w->tid).active != top->hwnd || foreground_thread() != w->tid) {
        const u64 h = w->hwnd;
        const u64 r = send_message(c, w, WM_POINTERACTIVATE, u64(id) | hit << 16, top->hwnd);
        if (!window(h)) return Is::Mouse;
        if (r != 3 /*PA_NOACTIVATE*/) activate(&c, top, true);
        if (!window(h)) return Is::Mouse;
    }
    return Is::Touch;
}

constexpr u32 kInfo = 96, kTouchInfo = 144;

void write_info(u64 out, const Contact& k, const Frame& f, u32 size) {
    struct Info {
        u32 type, id, frame, flags;
        u64 device, hwnd;
        i32 x, y, hx, hy, rx, ry, rhx, rhy;
        u32 time, count, data, keys;
        u64 counter;
        u32 change, pad;
        u32 touch_flags, mask;
        i32 area[4], raw_area[4];
        u32 orientation, pressure;
    };
    static_assert(sizeof(Info) == kTouchInfo);
    Info i{};
    i.type = 2;  // PT_TOUCH
    i.id = k.id;
    i.frame = f.id;
    i.flags = k.flags;
    i.device = kTouchDevice;
    i.hwnd = k.hwnd;
    const i32 dpi = static_cast<i32>(system_dpi());
    i.x = i.rx = k.x, i.y = i.ry = k.y;
    i.hx = i.rhx = k.x * 2540 / dpi, i.hy = i.rhy = k.y * 2540 / dpi;
    i.time = f.time;
    i.count = 1;
    i.keys = static_cast<u32>(mouse_keys()) & 0xC;  // POINTER_MOD_SHIFT and _CTRL
    i.counter = f.counter;
    i.change = k.flags & DOWN ? 1 : k.flags & UP ? 2 : 0;  // POINTER_CHANGE_FIRSTBUTTON_DOWN, _UP
    i.mask = 1;  // TOUCH_MASK_CONTACTAREA
    const i32 r = dp(8);
    const i32 area[4] = {k.x - r, k.y - r, k.x + r, k.y + r};
    std::memcpy(i.area, area, sizeof area);
    std::memcpy(i.raw_area, area, sizeof area);
    i.pressure = 512;
    std::memcpy(gp<void>(out), &i, size);
}

thread_local u32 g_told_frame;  // the last one that was told with WM_TOUCH, and to which window
thread_local u64 g_told_window;

}  // namespace

bool touch_screen() { return session_has(SLOT_TOUCH) && touches().screen; }

void touch_screen_line(const char* line) {
    touches().screen = *line == '1';
}

// Of each finger on the screen: key, x, y, and 0 it comes, 1 it is there, 2 it goes.
void touch_line(const char* line) {
    Told told[kMost];
    u32 n = 0;
    int used = 0;
    while (n < kMost && std::sscanf(line, "%d %d %d %u%n", &told[n].key, &told[n].x, &told[n].y, &told[n].what, &used) == 4) {
        line += used;
        ++n;
    }
    fingers_came(told, n);
}

bool touch_for_program(Call& c, Queue& q, size_t i) {
    const Msg m = q.input[i];
    const u32 id = static_cast<u16>(m.wParam);
    auto drop = [&] { q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i)); return false; };
    Finger* f = finger(id);
    if (!f) return drop();
    if (f->is == Is::Unknown) {
        if (f->hwnd != m.hwnd) return true;  // being asked, further up this thread's stack
        f->hwnd = 0;
        Finger at = *f;
        at.hwnd = m.hwnd;
        const Is is = ask(c, at);
        if (f = finger(id); f) {
            if (!f->hwnd) f->hwnd = m.hwnd;
            f->is = is;
        }
        return false;  // the queue may be another one
    }
    if (f->is == Is::Touch) {
        // The window that it is for, which is not always the one that it was told to.
        if (m.hwnd != f->hwnd && window(f->hwnd)) q.input[i].hwnd = f->hwnd;
        return window(q.input[i].hwnd) ? true : drop();
    }
    drop();
    as_mouse(*f, m.message, m.x, m.y, m.time, false);
    return false;
}

void touch_taken(const Msg& m) {
    if (Finger* f = finger(static_cast<u16>(m.wParam))) f->taken = m.frame;
}

void touch_left(Call& c, Window* w, u32 msg, u64 wp) {
    Finger* f = finger(static_cast<u16>(wp));
    if (!f) return;
    const Contact* k = contact(f->taken, f->id);
    if (!k) return;
    const Contact at = *k;
    const u32 time = frame(f->taken)->time, id = f->id, number = f->taken;
    Window* t = touch_window(w);
    if (t) {
        // One WM_TOUCH tells of all fingers on the window.
        if (g_told_frame != number || g_told_window != t->hwnd) {
            g_told_frame = number;
            g_told_window = t->hwnd;
            u32 n = 0;
            const Frame& fr = *frame(number);
            for (u32 i = 0; i < fr.count; ++i) n += fr.at[i].hwnd == at.hwnd;
            send_message(c, t, WM_TOUCH, n, kTouchHandle | number);
        }
        if (f = finger(id); !f) return;
    }
    as_mouse(*f, msg, at.x, at.y, time, t != nullptr);
}

u64 touch_info(Call& c) {
    auto& vm = AddressSpace::get();
    auto fail = [&](u32 error) -> u64 { set_last_error(c, error); return 0; };
    // (id, PT_POINTER or PT_TOUCH, history, whole frame, size of one, *frames, *pointers, out)
    const u32 type = c.arg32(1), size = c.arg32(4);
    Finger* f = finger(c.arg32(0));
    Frame* fr = f ? frame(f->taken) : nullptr;
    if (!fr || !((type == 1 && size == kInfo) || (type == 2 && size == kTouchInfo))) return fail(87);
    if (!vm.writable(c.arg(5), 4) || !vm.writable(c.arg(6), 4)) return fail(998);
    const Contact* own = contact(f->taken, f->id);
    if (!own) return fail(87);
    const Contact* give[kMost];
    u32 n = 0;
    if (!c.arg32(3)) give[n++] = own;
    else
        for (u32 i = 0; i < fr->count; ++i)
            if (fr->at[i].hwnd == own->hwnd) give[n++] = &fr->at[i];
    const u64 room = u64(*gp<u32>(c.arg(5))) * *gp<u32>(c.arg(6));
    *gp<u32>(c.arg(5)) = 1;
    *gp<u32>(c.arg(6)) = n;
    if (!c.arg(7)) return 1;
    if (room < n) return fail(122);
    if (!vm.writable(c.arg(7), u64(n) * size)) return fail(998);
    for (u32 i = 0; i < n; ++i) write_info(c.arg(7) + u64(i) * size, *give[i], *fr, size);
    return 1;
}

// NtUserGetPointerType(id, *type)
NTSYS(NtUserGetPointerType) {
    const u32 id = c.arg32(0);
    if (!c.arg(1) || !(id == 1 ? mouse_is_pointer() : finger(id) != nullptr)) return set_last_error(c, 87), 0;
    *gp<u32>(c.arg(1)) = id == 1 ? 4 : 2;  // PT_MOUSE, PT_TOUCH
    return 1;
}

// NtUserGetPointerCursorId(id, *cursor)
NTSYS(NtUserGetPointerCursorId) {
    const u32 id = c.arg32(0);
    if (!c.arg(1) || (id != 1 && !finger(id))) return set_last_error(c, 87), 0;
    *gp<u32>(c.arg(1)) = id == 1 ? 1 : 2;
    return 1;
}

// NtUserDiscardPointerFrameMessages(id): GetPointerFrameInfo has told of all of them.
NTSYS(NtUserDiscardPointerFrameMessages) {
    Finger* f = finger(c.arg32(0));
    if (!f) return set_last_error(c, 87), 0;
    Queue& q = queue_of(w32(c).tid);
    for (size_t i = 0; i < q.input.size();) {
        if (q.input[i].frame == f->taken && q.input[i].message >= WM_POINTERUPDATE && q.input[i].message <= WM_POINTERUP) {
            touch_taken(q.input[i]);
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    return 1;
}

// GetPointerDevices({count} in and out, devices). Some programs take the count without looking at the answer.
NTSYS(NtUserGetPointerDevices) {
    u32* n = gp<u32>(c.arg(0));
    if (!n) return set_last_error(c, 87), 0;  // ERROR_INVALID_PARAMETER
    const u32 room = *n, has = touch_screen();
    *n = has;
    if (!c.arg(1) || !has) return 1;
    if (room < has) return set_last_error(c, 122), 0;
    struct Device {
        u32 orientation, pad;
        u64 device;
        u32 type, pad2;
        u64 monitor;
        u32 first_cursor;
        u16 contacts;
        char16_t name[520];
    } d{};
    static_assert(sizeof(Device) == 1080);
    if (!AddressSpace::get().writable(c.arg(1), sizeof d)) return set_last_error(c, 998), 0;
    d.device = kTouchDevice;
    d.type = 3;  // POINTER_DEVICE_TYPE_TOUCH
    d.monitor = the_monitor();
    d.first_cursor = 2;
    d.contacts = kMost;
    std::u16string(u"Touch screen").copy(d.name, 519);
    std::memcpy(gp<void>(c.arg(1)), &d, sizeof d);
    return 1;
}

// NtUserModifyWindowTouchCapability(hwnd, flags, on)
NTSYS(NtUserModifyWindowTouchCapability) {
    Window* w = window(c.arg(0));
    if (!w) return set_last_error(c, 1400), 0;
    w->touches = c.arg32(2) != 0;
    w->touch_flags = w->touches ? c.arg32(1) : 0;
    return 1;
}

NTSYS(NtUserIsTouchWindow) {
    Window* w = window(c.arg(0));
    if (!w) return set_last_error(c, 1400), 0;
    if (c.arg(1)) *gp<u32>(c.arg(1)) = w->touch_flags;
    return w->touches;
}

// NtUserGetTouchInputInfo(what WM_TOUCH brought, count, TOUCHINPUT*, size of one)
NTSYS(NtUserGetTouchInputInfo) {
    Frame* f = frame(c.arg32(0) & 0xFFFFFF);
    const u32 n = c.arg32(1);
    if (!f || (c.arg32(0) & 0xFF000000) != kTouchHandle) return set_last_error(c, 6), 0;
    struct Touch {
        i32 x, y;
        u64 device;
        u32 id, flags, mask, time;
        u64 extra;
        u32 wide, high;
    };
    static_assert(sizeof(Touch) == 48);
    if (c.arg32(3) != sizeof(Touch) || !AddressSpace::get().writable(c.arg(2), u64(n) * sizeof(Touch))) return set_last_error(c, 87), 0;
    u64 hwnd = g_told_window;
    u32 k = 0;
    for (u32 i = 0; i < f->count && k < n; ++i) {
        const Contact& t = f->at[i];
        if (touch_window(window(t.hwnd)) != window(hwnd)) continue;
        Touch out{};
        out.x = t.x * 100, out.y = t.y * 100;
        out.device = kTouchDevice;
        out.id = t.id;
        // TOUCHEVENTF_MOVE, _DOWN, _UP, _INRANGE, _PRIMARY
        out.flags = (t.flags & DOWN ? 2 : t.flags & UP ? 4 : 1) | (t.flags & INRANGE ? 8 : 0) | (t.flags & PRIMARY ? 0x10 : 0);
        out.mask = 5;  // TOUCHINPUTMASKF_TIMEFROMSYSTEM, _CONTACTAREA
        out.time = f->time;
        out.wide = out.high = static_cast<u32>(dp(16)) * 100;
        std::memcpy(gp<void>(c.arg(2) + u64(k++) * sizeof out), &out, sizeof out);
    }
    return k == n;
}

// NtUserInitializeTouchInjection(most at once, feedback), and NtUserInjectTouchInput(count, POINTER_TOUCH_INFO*)
NTSYS(NtUserInitializeTouchInjection) {
    if (!c.arg32(0) || c.arg32(0) > 256 || !(c.arg32(1) >= 1 && c.arg32(1) <= 3)) return set_last_error(c, 87), 0;
    return 1;
}
NTSYS(NtUserInjectTouchInput) {
    const u32 n = c.arg32(0);
    if (!n || n > kMost || !AddressSpace::get().readable(c.arg(1), u64(n) * kTouchInfo)) return set_last_error(c, 87), 0;
    Told told[kMost];
    for (u32 i = 0; i < n; ++i) {
        const u64 at = c.arg(1) + u64(i) * kTouchInfo;
        const u32 flags = *gp<u32>(at + 12);
        told[i] = {static_cast<i32>(0x10000 + *gp<u32>(at + 4)), *gp<i32>(at + 32), *gp<i32>(at + 36), flags & DOWN ? 0u : flags & UP ? 2u : 1u};
    }
    fingers_came(told, n);
    return 1;
}

}  // namespace pn::win32k
