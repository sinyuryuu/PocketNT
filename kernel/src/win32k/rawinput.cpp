// Raw input: what the mouse and the keyboard did, for programs that registered for it. Games turn their view by it.
//
// There is one mouse and one keyboard, and as many game controllers as the phone has (nt/pad.cpp). WM_INPUT carries an HRAWINPUT, which programs only hand back to GetRawInputData: here it
// is the event itself, in 31 bits, for the lParam of a 32-bit program has no more than 32.
#include "../boot.hpp"
#include "../log.hpp"
#include "../nt/pad.hpp"
#include "../syscall.hpp"
#include "../thread.hpp"
#include "window.hpp"

namespace pn::win32k {

namespace {

constexpr u32 kMove = 1, kButton = 2, kKey = 3, kPad = 4;  // bits 28 to 30
constexpr u64 kMouse = 0x10001, kKeyboard = 0x10003, kPad0 = 0x10011;  // the controllers follow by twos
constexpr u32 kHeader = 24, kMouseSize = kHeader + 24, kKeySize = kHeader + 16, kPadSize = kHeader + 8 + 16;
constexpr u32 WM_INPUT_DEVICE_CHANGE = 0xFE, WM_INPUT = 0xFF;
constexpr u32 RIDEV_REMOVE = 1, RIDEV_NOLEGACY = 0x30, RIDEV_INPUTSINK = 0x100, RIDEV_EXINPUTSINK = 0x1000, RIDEV_DEVNOTIFY = 0x2000;
constexpr u32 QS_RAWINPUT = 0x400;
constexpr size_t kMost = 2000;  // waiting for a program that does not look

i32 signed14(u32 v) { return static_cast<i32>(v << 18) >> 18; }

// The program in front has asked for no other messages of this device.
bool only_raw(const auto& r, const Queue* front) { return front && front->pid == r.pid && (r.flags & RIDEV_NOLEGACY) == RIDEV_NOLEGACY; }

bool give(u16 usage, u32 event) {
    Input& in = input_state();
    if (in.raw.empty()) return false;
    Queue* front = find_queue(in.foreground);
    bool quiet = false;
    for (auto& r : in.raw) {
        if (r.usage != usage) continue;
        const bool here = front && front->pid == r.pid;
        if (!here && !(r.flags & (RIDEV_INPUTSINK | RIDEV_EXINPUTSINK))) continue;
        if (only_raw(r, front)) quiet = true;
        Window* w = window(r.hwnd ? r.hwnd : here ? (front->focus ? front->focus : front->active) : 0);
        if (!w || !w->tid) continue;
        Queue& q = queue_of(w->tid);
        if (event >> 28 == kMove && !q.input.empty()) {  // moves run together
            Msg& m = q.input.back();
            const i32 x = signed14(static_cast<u32>(m.lParam)) + signed14(event), y = signed14(static_cast<u32>(m.lParam) >> 14) + signed14(event >> 14);
            if (m.message == WM_INPUT && m.hwnd == w->hwnd && m.lParam >> 28 == kMove && std::abs(x) < 8000 && std::abs(y) < 8000) {
                m.lParam = kMove << 28 | (u32(y) & 0x3FFF) << 14 | (u32(x) & 0x3FFF);
                continue;
            }
        }
        if (q.input.size() >= kMost) continue;
        q.input.push_back(Msg{w->hwnd, WM_INPUT, here ? 0u : 1u, event, tick_count(), in.x, in.y, false});
        q.notify(QS_RAWINPUT);
    }
    return quiet;
}

// The RAWINPUT of an event; its size.
u32 write_event(u64 at, u32 event, u64 wparam) {
    if (event >> 28 == kPad) {  // RIM_TYPEHID: {bytes of a report, how many, the reports}
        const int i = event >> 24 & 15;
        std::memset(gp<void>(at), 0, kPadSize);
        gp<u32>(at)[0] = 2, gp<u32>(at)[1] = kPadSize;
        gp<u64>(at)[1] = kPad0 + 2 * static_cast<u32>(i);
        gp<u64>(at)[2] = wparam;
        gp<u32>(at + kHeader)[0] = pad_reports(), gp<u32>(at + kHeader)[1] = 1;
        pad_report(i, event & 0xFFFFFF, gp<u8>(at + kHeader + 8));
        return kPadSize;
    }
    const bool key = event >> 28 == kKey;
    const u32 size = key ? kKeySize : kMouseSize;
    std::memset(gp<void>(at), 0, size);
    gp<u32>(at)[0] = key;  // RIM_TYPEMOUSE 0, RIM_TYPEKEYBOARD 1
    gp<u32>(at)[1] = size;
    *gp<u64>(at + 8) = key ? kKeyboard : kMouse;
    *gp<u64>(at + 16) = wparam;
    at += kHeader;
    if (key) {  // {scan code, RI_KEY_*, 0, virtual key, message, extra}
        const u32 vk = event & 0xFF, up = event >> 16 & 1;
        gp<u16>(at)[0] = event >> 8 & 0xFF;
        gp<u16>(at)[1] = static_cast<u16>(up | (event >> 16 & 2) | (event >> 16 & 4));
        gp<u16>(at)[3] = static_cast<u16>(vk);
        *gp<u32>(at + 8) = ((event >> 19 & 1) ? 0x104 : 0x100) + up;
    } else if (event >> 28 == kButton) {  // {flags, buttons: what, how far@4, raw buttons, x@0xC, y@0x10, extra}
        gp<u16>(at)[2] = event >> 16 & 0xFFF;
        gp<u16>(at)[3] = event & 0xFFFF;
    } else {
        *gp<i32>(at + 0xC) = signed14(event);
        *gp<i32>(at + 0x10) = signed14(event >> 14);
    }
    return size;
}

bool is_event(u64 h) { return h >> 28 >= kMove && h >> 28 <= kPad; }
int pad_of(u64 h) { return h >= kPad0 && h < kPad0 + 8 && (h & 1) && pad_there(static_cast<int>(h - kPad0) / 2) ? static_cast<int>(h - kPad0) / 2 : -1; }

u64 fail(Call& c, u32 error) {
    set_last_error(c, error);
    return 0xFFFFFFFF;
}

}  // namespace

bool raw_move(i32 dx, i32 dy) {
    dx = std::clamp(dx, -8000, 8000);
    dy = std::clamp(dy, -8000, 8000);
    return give(2, kMove << 28 | (u32(dy) & 0x3FFF) << 14 | (u32(dx) & 0x3FFF));
}
bool raw_button(u32 flags, u32 data) { return give(2, kButton << 28 | flags << 16 | data); }
bool raw_key(u8 vk, u32 scan, bool down) {
    const u32 mods = key_modifiers();
    const u32 prefix = scan >> 8 == 0xE0 ? 2 : scan >> 8 == 0xE1 ? 4 : 0;
    const u32 system = (mods & 4) && !(mods & 2) ? 8 : 0;
    if (vk >= 0xA0 && vk <= 0xA5) vk = static_cast<u8>(0x10 + (vk - 0xA0) / 2);
    return give(6, kKey << 28 | (prefix | system | (down ? 0 : 1)) << 16 | (scan & 0xFF) << 8 | vk);
}
bool raw_mouse_only() {
    const Input& in = input_state();
    if (in.raw.empty()) return false;
    const Queue* front = find_queue(in.foreground);
    return std::any_of(in.raw.begin(), in.raw.end(), [&](auto& r) { return r.usage == 2 && only_raw(r, front); });
}
void raw_pad(int i, u32 seq) { give(5, kPad << 28 | static_cast<u32>(i) << 24 | (seq & 0xFFFFFF)); }
void raw_pad_came(int i, bool there) {
    for (auto& r : input_state().raw)
        if (Window* w = r.usage == 5 && (r.flags & RIDEV_DEVNOTIFY) ? window(r.hwnd) : nullptr)
            post_message(w, WM_INPUT_DEVICE_CHANGE, there ? 1 : 2, kPad0 + 2 * static_cast<u32>(i));
    if (!desktop()) return;
    for (Window* w = desktop()->first_child(); w; w = w->next())
        post_message(w, 0x219 /*WM_DEVICECHANGE*/, 7 /*DBT_DEVNODES_CHANGED*/, 0);
}
// Registration belongs to the process, even if a temporary initialization thread made it.
void raw_gone(u32 pid) {
    std::erase_if(input_state().raw, [&](auto& r) { return r.pid == pid; });
}

// NtUserRegisterRawInputDevices(RAWINPUTDEVICE {usage page:16, usage:16, flags, hwnd}*, count, size of one)
NTSYS(NtUserRegisterRawInputDevices) {
    if (!c.arg(0) || !c.arg32(1) || c.arg32(2) != 16) return set_last_error(c, 87), 0;
    UserGuard g;
    Input& in = input_state();
    const u32 pid = static_cast<u32>(process().pid);
    for (u32 i = 0; i < c.arg32(1); ++i) {
        const u64 at = c.arg(0) + u64(i) * 16;
        const u16 page = gp<u16>(at)[0], usage = gp<u16>(at)[1];
        const u32 flags = *gp<u32>(at + 4);
        const u64 hwnd = *gp<u64>(at + 8);
        if ((flags & RIDEV_REMOVE) && hwnd) return set_last_error(c, 87), 0;
        if ((flags & (RIDEV_INPUTSINK | RIDEV_EXINPUTSINK)) && !window(hwnd)) return set_last_error(c, 87), 0;
        if (page != 1 || (usage != 2 && usage != 6 && usage != 4 && usage != 5 && usage != 8)) continue;
        std::erase_if(in.raw, [&](auto& r) { return r.pid == pid && r.usage == usage; });
        if (flags & RIDEV_REMOVE) continue;
        in.raw.push_back({pid, static_cast<u32>(c.th->tid), usage, flags, hwnd});
        if (Window* w = (flags & RIDEV_DEVNOTIFY) && usage == 5 ? window(hwnd) : nullptr)
            for (int k = 0; k < 4; ++k)
                if (pad_there(k)) post_message(w, WM_INPUT_DEVICE_CHANGE, 1, kPad0 + 2 * static_cast<u32>(k));
        if (Window* w = (flags & RIDEV_DEVNOTIFY) && (usage == 2 || usage == 6) ? window(hwnd) : nullptr) post_message(w, WM_INPUT_DEVICE_CHANGE, 1 /*GIDC_ARRIVAL*/, usage == 2 ? kMouse : kKeyboard);
    }
    return 1;
}

// NtUserGetRegisteredRawInputDevices(RAWINPUTDEVICE*, count* in out, size of one) -> count
NTSYS(NtUserGetRegisteredRawInputDevices) {
    if (!c.arg(1) || c.arg32(2) != 16) return fail(c, 87);
    UserGuard g;
    const u32 pid = static_cast<u32>(process().pid);
    u32 n = 0;
    for (auto& r : input_state().raw) n += r.pid == pid;
    const u32 room = *gp<u32>(c.arg(1));
    if (!c.arg(0) || room < n) {
        *gp<u32>(c.arg(1)) = n;
        return c.arg(0) ? fail(c, 122) : 0;
    }
    u64 at = c.arg(0);
    for (auto& r : input_state().raw) {
        if (r.pid != pid) continue;
        gp<u16>(at)[0] = 1;
        gp<u16>(at)[1] = r.usage;
        *gp<u32>(at + 4) = r.flags;
        *gp<u64>(at + 8) = r.hwnd;
        at += 16;
    }
    return n;
}

// NtUserGetRawInputDeviceList({handle, type}*, count* in out, size of one) -> count
NTSYS(NtUserGetRawInputDeviceList) {
    if (!c.arg(1) || c.arg32(2) != 16) return fail(c, 87);
    const u32 room = *gp<u32>(c.arg(1));
    UserGuard g;
    u32 n = 2;
    for (int i = 0; i < 4; ++i) n += pad_there(i);
    if (!c.arg(0) || room < n) {
        *gp<u32>(c.arg(1)) = n;
        return c.arg(0) ? fail(c, 122) : 0;
    }
    gp<u64>(c.arg(0))[0] = kMouse, gp<u64>(c.arg(0))[1] = 0;
    gp<u64>(c.arg(0))[2] = kKeyboard, gp<u64>(c.arg(0))[3] = 1;
    u64* to = gp<u64>(c.arg(0)) + 4;
    for (int i = 0; i < 4; ++i)
        if (pad_there(i)) *to++ = kPad0 + 2 * static_cast<u32>(i), *to++ = 2;
    return n;
}

// NtUserGetRawInputDeviceInfo(handle, RIDI_*, data, size* in out) -> how much it wrote, characters for the name
NTSYS(NtUserGetRawInputDeviceInfo) {
    const u64 h = c.arg(0);
    UserGuard g;
    const int pad = pad_of(h);
    if (h != kMouse && h != kKeyboard && pad < 0) return fail(c, 6);
    if (!c.arg(3)) return fail(c, 0x3E6);
    u32& size = *gp<u32>(c.arg(3));
    switch (c.arg32(1)) {
    case 0x20000005: {  // RIDI_PREPARSEDDATA: neither the mouse nor the keyboard has it
        u32 n = 0;
        const void* data = pad_preparsed(n);
        if (pad < 0) return size = 0, 0;
        if (!c.arg(2) || size < n) {
            size = n;
            return c.arg(2) ? fail(c, 122) : 0;
        }
        std::memcpy(gp<void>(c.arg(2)), data, n);
        return n;
    }
    case 0x20000007: {  // RIDI_DEVICENAME
        const std::u16string name = pad >= 0 ? pad_hid_path(pad) : h == kMouse ? u"\\\\?\\ROOT#POCKETNT_MOU#0000#{378de44c-56ef-11d1-bc8c-00a0c91405dd}"
                                                : u"\\\\?\\ROOT#POCKETNT_KBD#0000#{884b96c3-56ef-11d1-bc8c-00a0c91405dd}";
        const u32 n = static_cast<u32>(name.size()) + 1, room = size;
        if (!c.arg(2) || room < n) {
            size = n;
            return c.arg(2) ? fail(c, 122) : 0;
        }
        std::memcpy(gp<void>(c.arg(2)), name.c_str(), n * 2);
        return n;
    }
    case 0x2000000B: {  // RIDI_DEVICEINFO: RID_DEVICE_INFO {size, type, ...}
        if (!c.arg(2) || size < 32) {
            size = 32;
            return c.arg(2) ? fail(c, 122) : 0;
        }
        u32* p = gp<u32>(c.arg(2));
        std::memset(p, 0, 32);
        p[0] = 32;
        if (pad >= 0) p[1] = 2, p[2] = 0x045E, p[3] = 0x028E, p[4] = 0x0114, p[5] = 5 << 16 | 1;  // type, vendor, product, version, a gamepad
        else if (h == kMouse) p[2] = 2, p[3] = 5, p[4] = 100, p[5] = 1;  // id, buttons, times a second, a wheel that goes sideways
        else p[1] = 1, p[2] = 4, p[3] = 0, p[4] = 1, p[5] = 12, p[6] = 3, p[7] = 101;  // type, subtype, mode, function keys, lights, keys
        return 32;
    }
    }
    return fail(c, 87);
}

// NtUserGetRawInputData(HRAWINPUT, RID_*, data, size* in out, size of the header) -> how much it wrote
NTSYS(NtUserGetRawInputData) {
    if (c.arg32(4) != kHeader || !c.arg(3)) return fail(c, 87);
    if (!is_event(c.arg(0))) return fail(c, 6);
    alignas(8) u8 b[kMouseSize];
    u32 n = write_event(reinterpret_cast<u64>(b), static_cast<u32>(c.arg(0)), 0);
    if (c.arg32(1) == 0x10000005) n = kHeader;  // RID_HEADER
    else if (c.arg32(1) != 0x10000003) return fail(c, 87);
    u32& size = *gp<u32>(c.arg(3));
    if (!c.arg(2) || size < n) {
        const bool asked = !c.arg(2);
        size = n;
        return asked ? 0 : fail(c, 122);
    }
    std::memcpy(gp<void>(c.arg(2)), b, n);
    return n;
}

// NtUserGetRawInputBuffer(RAWINPUT*, size* in out, size of the header) -> how many: what is in the queue, without messages
NTSYS(NtUserGetRawInputBuffer) {
    if (c.arg32(2) != kHeader || !c.arg(1)) return fail(c, 87);
    UserGuard g;
    Queue& q = queue_of(static_cast<u32>(c.th->tid));
    u32& size = *gp<u32>(c.arg(1));
    u32 used = 0, n = 0;
    for (size_t i = 0; i < q.input.size();) {
        const Msg m = q.input[i];
        if (m.message != WM_INPUT) {
            ++i;
            continue;
        }
        const u32 need = m.lParam >> 28 == kPad ? kPadSize : m.lParam >> 28 == kKey ? kKeySize : kMouseSize;
        if (!c.arg(0)) {
            size = need;
            return 0;
        }
        if (used + need > size) {
            if (n) break;
            size = need;
            return fail(c, 122);
        }
        used += write_event(c.arg(0) + used, static_cast<u32>(m.lParam), m.wParam);
        ++n;
        q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
    }
    if (!c.arg(0)) size = 0;
    return n;
}

}  // namespace pn::win32k
