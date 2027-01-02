// Keyboard and mouse state, and input that comes in from outside (host.cpp).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "../nt/pad.hpp"
#include "../boot.hpp"
#include "../log.hpp"
#include "../nls.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"
#include "draw.hpp"
#include "keyboard.hpp"
#include "window.hpp"

namespace pn::win32k {

Input& input_state() { return shared_state<Input>(SLOT_INPUT); }

u32 key_modifiers() {
    const u8* k = input_state().keys;
    return key_modifiers(k) | (((k[0x5B] | k[0x5C]) & 0x80) ? 8 : 0);
}
u32 key_modifiers(const u8* k) {
    return ((k[0x10] & 0x80) ? 1 : 0) | ((k[0x11] & 0x80) ? 2 : 0) | ((k[0x12] & 0x80) ? 4 : 0);
}

void set_key(u8* keys, u8 vk, bool down) {
    auto set = [&](u8 k, bool pressed) {
        if (pressed && !(keys[k] & 0x80)) keys[k] ^= 1;
        keys[k] = static_cast<u8>((keys[k] & 1) | (pressed ? 0x80 : 0));
    };
    // A key sent without its side has the left scan code. Releasing one side leaves the other held.
    if (vk >= 0x10 && vk <= 0x12) vk = static_cast<u8>(0xA0 + (vk - 0x10) * 2);
    set(vk, down);
    if (vk >= 0xA0 && vk <= 0xA5) {
        const u8 both = static_cast<u8>(0x10 + (vk - 0xA0) / 2);
        set(both, down || (keys[vk ^ 1] & 0x80));
    }
}

u32 thread_layout(u32 tid) {
    if (Queue* q = find_queue(tid); q && q->layout) return q->layout;
    return layout_default();
}

void cursor_pos(i32& x, i32& y) {
    x = input_state().x;
    y = input_state().y;
}

void set_cursor_pos(i32 x, i32 y) {
    input_state().x = std::clamp(x, 0, screen_w() - 1);
    input_state().y = std::clamp(y, 0, screen_h() - 1);
}

Rect cursor_clip() {
    const Input& in = input_state();
    const Rect all{0, 0, screen_w(), screen_h()};
    if (!in.clip_tid) return all;
    const Rect r = intersect(in.clip, all);
    return r.empty() ? all : r;
}

void keep_in_clip(i32& x, i32& y) {
    const Rect r = cursor_clip();
    x = std::clamp(x, r.left, r.right - 1);
    y = std::clamp(y, r.top, r.bottom - 1);
}

u64 mouse_keys() {
    u32 b = input_state().buttons, m = key_modifiers();
    return (b & 3) | ((b & 4) ? 0x10 : 0) | ((b & 0x18) << 2) | ((m & 1) ? 4 : 0) | ((m & 2) ? 8 : 0);
}

// ---- keys ----------------------------------------------------------------------------------

namespace {

// The keys that have a scan code after a byte E0. The others are the layout's (keyboard.cpp).
constexpr struct {
    u8 scan, vk;
} kExtended[] = {{0x1C, 0x0D}, {0x1D, 0xA3}, {0x35, 0x6F}, {0x37, 0x2C}, {0x38, 0xA5}, {0x47, 0x24}, {0x48, 0x26}, {0x49, 0x21}, {0x4B, 0x25},
                 {0x4D, 0x27}, {0x4F, 0x23}, {0x50, 0x28}, {0x51, 0x22}, {0x52, 0x2D}, {0x53, 0x2E}, {0x5B, 0x5B}, {0x5C, 0x5C}, {0x5D, 0x5D},
                 {0x10, 0xB1}, {0x19, 0xB0}, {0x20, 0xAD}, {0x22, 0xB3}, {0x24, 0xB2}, {0x2E, 0xAE}, {0x30, 0xAF}, {0x32, 0xAC}};

u32 vk_of_scan(u32 scan, u32 layout) {  // 0xE0nn for the second kind; Shift, Ctrl and Alt with their side
    if (scan >> 8 == 0xE0) {
        for (auto& e : kExtended)
            if (e.scan == (scan & 0xFF)) return e.vk;
        return 0;
    }
    return layout_vk(layout, scan);
}

u32 scan_of_vk(u32 vk, u32 layout) {
    if (vk >= 0x10 && vk <= 0x12) vk = 0xA0 + (vk - 0x10) * 2;
    if (vk >= 0x60 && vk <= 0x69) {
        static constexpr u8 pad[] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49};
        return pad[vk - 0x60];
    }
    if (vk == 0x6E) return 0x53;
    if (vk != 0x0D && vk)
        for (auto& e : kExtended)
            if (e.vk == vk) return 0xE000u | e.scan;
    return layout_scan(layout, vk);
}

// The one character that a key alone types, 0 for others.
u32 plain_char(u32 vk, u32 layout) {
    const Typed t = typed_by(layout, vk, 0, false);
    return t.text.empty() ? 0 : t.text[0];
}

// Right Alt selects the Ctrl+Alt column of an AltGr layout. Keep the actual modifier state for shortcuts.
u32 typing_modifiers(u32 layout, const u8* keys) {
    u32 mods = key_modifiers(keys);
    if ((mods & 6) == 4 && (keys[0xA5] & 0x80) && layout_has_altgr(layout)) mods |= 2;
    return mods;
}

// A supplied character, including AltGr, belongs to Android only on the default layout.
bool types_override(u32 layout, u32 mods, const u8* keys) {
    return layout == layout_default() && (!(mods & 6) || ((keys[0xA5] & 0x80) && !(keys[0x11] & 0x80)));
}

// What the keys are called that have no character of their own.
const char* key_name(u32 scan, bool extended) {
    if (extended) switch (scan) {
        case 0x1C: return "Num Enter";
        case 0x1D: return "Right Ctrl";
        case 0x35: return "Num /";
        case 0x37: return "Prnt Scrn";
        case 0x38: return "Right Alt";
        case 0x45: return "Num Lock";
        case 0x46: return "Break";
        case 0x47: return "Home";
        case 0x48: return "Up";
        case 0x49: return "Page Up";
        case 0x4B: return "Left";
        case 0x4D: return "Right";
        case 0x4F: return "End";
        case 0x50: return "Down";
        case 0x51: return "Page Down";
        case 0x52: return "Insert";
        case 0x53: return "Delete";
        case 0x5B: return "Left Windows";
        case 0x5C: return "Right Windows";
        case 0x5D: return "Application";
        default: return nullptr;
        }
    static constexpr const char* f[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10"};
    static constexpr const char* f13[] = {"F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23"};
    static constexpr const char* pad[] = {"Num 7", "Num 8", "Num 9", "Num -", "Num 4", "Num 5", "Num 6", "Num +", "Num 1", "Num 2", "Num 3", "Num 0", "Num Del"};
    if (scan >= 0x3B && scan <= 0x44) return f[scan - 0x3B];
    if (scan >= 0x64 && scan <= 0x6E) return f13[scan - 0x64];
    if (scan >= 0x47 && scan <= 0x53) return pad[scan - 0x47];
    switch (scan) {
    case 0x01: return "Esc";
    case 0x0E: return "Backspace";
    case 0x0F: return "Tab";
    case 0x1C: return "Enter";
    case 0x1D: return "Ctrl";
    case 0x2A: return "Shift";
    case 0x36: return "Right Shift";
    case 0x37: return "Num *";
    case 0x38: return "Alt";
    case 0x39: return "Space";
    case 0x3A: return "Caps Lock";
    case 0x45: return "Pause";
    case 0x46: return "Scroll Lock";
    case 0x54: return "Sys Req";
    case 0x57: return "F11";
    case 0x58: return "F12";
    case 0x76: return "F24";
    }
    return nullptr;
}

}  // namespace

// NtUserGetKeyState(vk) / NtUserGetAsyncKeyState(vk): SHORT, high bit down
NTSYS(NtUserGetKeyState) {
    u8 k = queue_of(w32(c).tid).keys[c.arg32(0) & 0xFF];
    return static_cast<u16>(((k & 0x80) ? 0xFF80 : 0) | (k & 1));
}

NTSYS(NtUserGetAsyncKeyState) {
    u32 vk = c.arg32(0) & 0xFF;
    const u8* keys = w32(c).ll_key_depth ? queue_of(w32(c).tid).keys : input_state().keys;
    return (keys[vk] & 0x80) ? 0x8000 : 0;
}

// NtUserGetKeyboardState(u8[256])
NTSYS(NtUserGetKeyboardState) {
    std::memcpy(gp<void>(c.arg(0)), queue_of(w32(c).tid).keys, 256);
    return 1;
}

NTSYS(NtUserSetKeyboardState) {
    std::memcpy(queue_of(w32(c).tid).keys, gp<void>(c.arg(0)), 256);
    return 1;
}

static void mouse_put();

// NtUserSetCursorPos(x, y)
NTSYS(NtUserSetCursorPos) {
    i32 x = static_cast<i32>(c.arg32(0)), y = static_cast<i32>(c.arg32(1));
    keep_in_clip(x, y);
    Input& in = input_state();
    const i32 was_x = in.x, was_y = in.y;
    set_cursor_pos(x, y);
    // Where it already is, nothing is said: a program that puts it back into the middle at each WM_MOUSEMOVE would never come to an end.
    if ((in.x != was_x || in.y != was_y) && !raw_mouse_only()) mouse_put();
    const u64 now = now_ms();
    in.warps = now - in.warped < 500 ? std::min(in.warps + 1, 100u) : 1;
    in.warped = now;
    return 1;
}

// NtUserGetKeyboardLayout(tid) -> HKL
NTSYS(NtUserGetKeyboardLayout) {
    u32 tid = c.arg32(0);
    if (!tid) tid = w32(c).tid;
    return layout_handle_of(thread_layout(tid));
}

// NtUserGetKeyboardLayoutName(UNICODE_STRING*)
NTSYS(NtUserGetKeyboardLayoutName) {
    u64 us = c.arg(0);
    if (!us || !*gp<u64>(us + 8) || gp<u16>(us)[1] < 18) return 0;
    char number[9];
    std::snprintf(number, sizeof number, "%08X", thread_layout(w32(c).tid));
    std::copy(number, number + 9, gp<char16_t>(*gp<u64>(us + 8)));
    *gp<u16>(us) = 16;
    return 1;
}

// NtUserGetKeyboardLayoutList(count, HKL*)
NTSYS(NtUserGetKeyboardLayoutList) {
    const u32 n = layout_count(), room = c.arg32(0);
    if (!room || !c.arg(1)) return n;
    const bool narrow = programs_own(c.arg(1));  // a 32-bit program's HKL is 4 bytes
    u32 k = 0;
    for (; k < n && k < room; ++k) put_word(c.arg(1) + k * (narrow ? 4 : 8), layout_handle_of(layout_at(k).klid));
    return k;
}

// The thread types with this layout from now on. WM_INPUTLANGCHANGE goes to its focused or active top-level window.
static void make_thread_layout(Call& c, u32 next, u32 flags) {
    const u32 tid = w32(c).tid, cur = thread_layout(tid);
    if (flags & 0x100 /*KLF_SETFORPROCESS*/) set_process_layout(current_pid(), next);
    if (next == cur) return;
    Queue& q = queue_of(tid);
    q.layout = next;
    q.accent = 0;
    Window* w = window(q.focus);
    if (!w) w = window(q.active);
    if (w) w = w->top();
    if (w && w != desktop() && w->tid == tid) send_message(c, w, 0x51 /*WM_INPUTLANGCHANGE*/, layout_charset(next), layout_handle_of(next));
}

// NtUserActivateKeyboardLayout(hkl, flags) -> the previous HKL, 0 if none such. KLF_SETFORPROCESS: 0x100.
NTSYS(NtUserActivateKeyboardLayout) {
    const u64 hklarg = c.arg(0);
    const u32 cur = thread_layout(w32(c).tid);
    u32 next = 0;
    if (hklarg == 1) next = layout_next(cur);
    else if (hklarg == 0) next = layout_prev(cur);
    else next = klid_from_hkl(hklarg);
    if (!next) {
        set_last_error(c, 87);  // ERROR_INVALID_PARAMETER
        return 0;
    }
    const u64 old = layout_handle_of(cur);
    make_thread_layout(c, next, c.arg32(1));
    return old;
}

// NtUserLoadKeyboardLayoutEx(the layout's file, where its tables are in it, ?, ?, ?, UNICODE_STRING* with the layout's number, the
// handle that user32 has worked out, flags) -> HKL, 0 if there is none such. Seen from what user32 passes for LoadKeyboardLayoutW;
// the file is not needed, keyboard.cpp reads the tables itself. KLF_ACTIVATE 1, KLF_SUBSTITUTE_OK 2, KLF_SETFORPROCESS 0x100.
NTSYS(NtUserLoadKeyboardLayoutEx) {
    const u64 us = c.arg(5);
    const u32 flags = c.arg32(7);
    AddressSpace& as = AddressSpace::get();
    std::u16string name;
    if (us && as.readable(us, 16)) {
        const u16 len = *gp<u16>(us);
        const u64 text = *gp<u64>(us + 8);
        if (len && len <= 32 && text && as.readable(text, len)) name.assign(gp<char16_t>(text), len / 2);
    }
    const u32 klid = load_layout(name, c.arg(6), (flags & 2) != 0);
    if (!klid) {
        set_last_error(c, 87);  // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (flags & 1) make_thread_layout(c, klid, flags);
    return layout_handle_of(klid);
}

// NtUserUnloadKeyboardLayout(hkl) -> whether it is gone. Not one of the user's preload list, and not one that a thread types with.
NTSYS(NtUserUnloadKeyboardLayout) {
    const u32 klid = klid_from_hkl(c.arg(0));
    if (!klid || layout_in_use(klid) || !unload_layout(klid)) {
        set_last_error(c, 87);  // ERROR_INVALID_PARAMETER
        return 0;
    }
    return 1;
}

// NtUserGetKeyboardType(type): 0 enhanced 101/102-key (4), 1 subtype (0), 2 function keys (12)
NTSYS(NtUserGetKeyboardType) {
    switch (c.arg32(0)) {
    case 0: return 4;
    case 1: return 0;
    case 2: return 12;
    }
    return 0;
}

// NtUserMapVirtualKeyEx(code, type, ?, hkl): MAPVK_VK_TO_VSC 0, VSC_TO_VK 1, VK_TO_CHAR 2, VSC_TO_VK_EX 3, VK_TO_VSC_EX 4
NTSYS(NtUserMapVirtualKeyEx) {
    u32 code = c.arg32(0), type = c.arg32(1);
    u32 layout = klid_from_hkl(c.arg(2));
    if (!layout) layout = klid_from_hkl(c.arg(3));
    if (!layout) layout = thread_layout(w32(c).tid);
    switch (type) {
    case 0: return scan_of_vk(code, layout) & 0xFF;
    case 1: {
        u32 vk = vk_of_scan(code, layout);
        return vk >= 0xA0 && vk <= 0xA5 ? 0x10 + (vk - 0xA0) / 2 : vk;
    }
    case 2: {  // the unshifted character, letters in upper case; an accent has the highest bit
        if (code >= 'A' && code <= 'Z') return code;
        const Typed t = typed_by(layout, code, 0, false);
        return t.text.empty() ? 0 : t.text[0] | (t.dead ? 0x80000000u : 0);
    }
    case 3: return vk_of_scan(code, layout);
    case 4: return scan_of_vk(code, layout);
    }
    return 0;
}

// NtUserGetKeyNameText(lParam of a key's message, buffer, characters) -> its length. Bit 25: the side does not matter.
NTSYS(NtUserGetKeyNameText) {
    u32 lp = c.arg32(0), scan = lp >> 16 & 0xFF, room = c.arg32(2);
    bool extended = lp & 1u << 24;
    if (lp & 1u << 25) {
        if (scan == 0x36) scan = 0x2A, extended = false;
        if (scan == 0x1D || scan == 0x38) extended = false;
    }
    const u32 layout = thread_layout(w32(c).tid);
    std::u16string name;
    if (const char* n = key_name(scan, extended)) name.assign(n, n + std::strlen(n));
    else if (u32 vk = extended ? 0 : vk_of_scan(scan, layout))
        if (u32 ch = vk >= 'A' && vk <= 'Z' ? vk : plain_char(vk, layout)) name.assign(1, static_cast<char16_t>(ch));
    if (!c.arg(1) || !room) return 0;
    if (name.size() >= room) name.resize(room - 1);
    std::memcpy(gp<void>(c.arg(1)), name.c_str(), name.size() * 2 + 2);
    return name.size();
}

// NtUserVkKeyScanEx(ch, hkl) -> vk | shift << 8
NTSYS(NtUserVkKeyScanEx) {
    u32 layout = klid_from_hkl(c.arg(1));
    if (!layout) layout = thread_layout(w32(c).tid);
    if (static_cast<char16_t>(c.arg32(0)) == 3) return 3;  // VK_CANCEL types it by itself
    const u32 k = key_for(layout, static_cast<char16_t>(c.arg32(0)));
    if (k != ~0u) return k;
    return static_cast<u64>(-1);
}

// ---- input lines --------------------------------------------------------------------------
//
//   k <vk> <1|0> [<ch>] a key down or up (Windows virtual-key code), and what it types on the keyboard it is from,
//                       which may have another layout than Windows
//   k 0 1               Android took a shortcut. Its modifiers are no longer a tap or a language switch.
//   c <codepoint>       a character, as a keyboard with an input method sends it
//   t <utf-8 text>      characters
//   m <x> <y> <buttons> [<dx> <dy>]  the pointer, in screen pixels; buttons: 1 left, 2 right, 4 middle, 8 and 16 at the side; how far a
//                       mouse went, which is more than the pointer does at the edge of the screen
//   w <delta>           the mouse wheel, in WHEEL_DELTA units of 120; positive is away
//   h <delta>           the same sideways; positive is to the right
//   p <utf-8 text>      the clipboard's text, from outside; \\n and \\\\ are escapes
//   P <paths>           files that were copied outside, as Windows calls them, each on its line, with the same escapes
//   a <pid>             brings a process's window to the front

namespace {

// Where the keyboard goes: the focus of the foreground thread.
Window* keyboard_target() {
    if (Queue* q = find_queue(foreground_thread())) {
        if (Window* f = window(q->focus)) return f;
        if (Window* a = window(q->active)) return a;
    }
    for (Window* k = desktop()->first_child(); k; k = k->next())
        if (k->visible() && !k->destroying && !k->server_proc && !(k->style() & WS_DISABLED)) return k;
    return nullptr;
}

void post_input(Window* w, u32 msg, u64 wp, u64 lp) {
    if (!w) return;
    Queue& q = queue_of(w->tid);
    Input& in = input_state();
    if (msg < 0x200) in.typed = now_ms();
    q.input.push_back(Msg{w->hwnd, msg, wp, lp, static_cast<u32>(now_ms()), in.x, in.y, false});
    if (msg >= 0x200) q.input.back().keys = wp & 0xFFFF;
    q.notify(0x1 /*QS_KEY*/);
}

// Switch only on release so a third key can still make this a shortcut, such as Ctrl+Shift+S.
void switch_language(bool with_ctrl, bool right_shift, bool injected) {
    Window* target = keyboard_target();
    if (!target || !target->tid) return;
    const u32 cur = thread_layout(target->tid);
    // Alt+Shift changes the input language; Ctrl+Right Shift goes to the next layout and Ctrl+Left Shift to the previous, as on Windows.
    const u32 next = with_ctrl ? (right_shift ? layout_next(cur) : layout_prev(cur)) : layout_next_language(cur);
    if (!injected && (with_ctrl || next != cur)) {
        Display& d = display();
        d.keyboard_notice = next;
        d.only_keyboard = next == cur;
        d.ev.notify_all();
    }
    if (next == cur) return;
    Queue& q = queue_of(target->tid);
    q.layout = next;
    q.accent = 0;
    Window* top = target->top();
    if (top && top != desktop()) post_input(top, 0x51 /*WM_INPUTLANGCHANGE*/, layout_charset(next), layout_handle_of(next));
}

// A hot key goes to the program that asked for it, and some keys open Start; the others are for the window in front. Hooks for all
// keys (WH_KEYBOARD_LL) come before this, and what one of them keeps does not get here.
bool system_key(u8 vk, bool down, u32 mods, bool win_tap) {
    Input& in = input_state();
    if (down && hot_key(vk, mods)) {
        in.eaten = vk;
        in.alt_alone = false;
        return true;
    }
    if (!down && vk == in.eaten) {
        in.eaten = 0;
        return true;
    }
    const bool ctrl_esc = vk == 0x1B && down && (mods & 15) == 2;
    if (win_tap || ctrl_esc) shell_task_list();
    if (ctrl_esc) in.eaten = vk;
    return ctrl_esc;
}

// The hooks see a key before the window does, and who has them passes it on (deliver_legacy_key) or keeps it. False: nobody is there.
bool to_ll_hooks(u32 owner, const LlKey& k, Call* call) {
    if (call && call->th && static_cast<u32>(call->th->tid) == owner) {
        if (!call_ll_key_hooks(*call, k)) deliver_legacy_key(k);
        return true;
    }
    Queue* q = find_queue(owner);
    if (!q) return false;
    q->ll_keys.push_back(k);
    q->notify(0x40 /*QS_SENDMESSAGE*/);
    return true;
}

void key(u8 vk, bool down, bool extended = false, char16_t types = 0, bool injected = false, u64 extra = 0,
         Call* call = nullptr, u32 override_scan = 0) {
    Input& in = input_state();
    if (down) in.types[vk] = types;
    const bool was_down = in.keys[vk] & 0x80;
    set_key(in.keys, vk, down);
    u32 mods = key_modifiers();
    bool alt = mods & 4, ctrl = mods & 2, is_alt = vk == 0x12 || vk == 0xA4 || vk == 0xA5;
    const bool is_shift = vk == 0x10 || vk == 0xA0 || vk == 0xA1, is_ctrl = vk == 0x11 || vk == 0xA2 || vk == 0xA3;
    if (down && (!was_down || !(is_shift || is_ctrl || is_alt))) {
        // Ctrl+Shift switches keyboards as on Windows; the app's option turns it off for editors that use the chord.
        static const bool cycle = [] {
            const char* v = std::getenv("POCKETNT_CTRL_SHIFT_LAYOUT");
            return v && !std::strcmp(v, "1");
        }();
        in.lang_pending = 0;
        if (mods == 5 && (is_alt || is_shift)) in.lang_pending = 1;
        if (mods == 3 && (is_ctrl || is_shift) && cycle) in.lang_pending = 2;
    } else if (!down && in.lang_pending && (is_shift || (in.lang_pending == 1 ? is_alt : is_ctrl))) {
        // Ctrl+Right Shift goes to the next keyboard, Ctrl+Left Shift to the previous; either Shift if it is the one held.
        const bool right = vk == 0xA1 || (vk != 0xA0 && vk != 0x10 && (in.keys[0xA1] & 0x80));
        switch_language(in.lang_pending == 2, right, injected);
        in.lang_pending = 0;
    }
    bool is_win = vk == 0x5B || vk == 0x5C;
    if (is_win && down) in.win_alone = !(mods & 7);
    else if (!is_win) in.win_alone = false;
    const bool win_tap = is_win && !down && in.win_alone;
    const u32 ll_owner = ll_key_hook_owner();
    if (!ll_owner && system_key(vk, down, mods, win_tap)) return;
    if (is_alt && down) in.alt_alone = !(mods & 3) && vk != 0xA5;  // the right Alt is AltGr, not a menu key
    else if (!is_alt) in.alt_alone = false;
    Window* tgt = keyboard_target();
    const u32 layout = thread_layout(tgt ? tgt->tid : 0);
    const bool altgr = alt && !ctrl && (in.keys[0xA5] & 0x80) &&
                       (layout_has_altgr(layout) || (in.types[vk] && layout == layout_default()));
    u32 msg = (alt && !ctrl && !altgr) || is_alt || vk == 0x79 ? (down ? 0x104u : 0x105u) : (down ? 0x100u : 0x101u);
    const u32 scan = override_scan ? override_scan : (vk == 0x13 ? 0x45 : scan_of_vk(vk, layout));  // Pause has the number of Num Lock, which is an extended key
    const bool is_ext = (scan >> 8) != 0 || extended || vk == 0x90;
    const bool quiet = raw_key(vk, scan | (extended ? 0xE000 : 0), down);
    u64 lp = 1 | (u64(scan & 0xFF) << 16) | (alt ? 1ull << 29 : 0) | (was_down || !down ? 1ull << 30 : 0) | (down ? 0 : 1ull << 31);
    if (is_ext) lp |= 1ull << 24;
    // Low-level hooks see side-specific Shift/Ctrl/Alt virtual-key codes.
    u32 ll_vk = vk;
    if (ll_vk == 0x10) ll_vk = 0xA0;
    else if (ll_vk == 0x11) ll_vk = 0xA2;
    else if (ll_vk == 0x12) ll_vk = 0xA4;
    // Messages name Shift, Ctrl and Alt without the side, of which the extended bit and the scan code tell.
    // What the key types goes with it, as the same key may type something else before the program looks (take_input).
    const u64 legacy_vk = ((vk >= 0xA0 && vk <= 0xA5) ? static_cast<u8>(0x10 + (vk - 0xA0) / 2) : vk) | (down ? u64(types) << 16 : 0);
    if (ll_owner) {
        LlKey lk;
        lk.msg = msg;
        lk.vk = ll_vk;
        lk.scan = scan & 0xFF;
        lk.flags = (is_ext ? 0x01u : 0u) | (injected ? 0x10u : 0u) | (alt ? 0x20u : 0u) | (down ? 0u : 0x80u);
        lk.time = static_cast<u32>(now_ms());
        lk.extra = extra;
        lk.target = tgt ? tgt->hwnd : 0;
        lk.legacy_vk = legacy_vk;
        lk.legacy_lp = lp;
        lk.quiet = quiet;
        lk.key = vk;
        lk.mods = static_cast<u8>(mods);
        lk.win_tap = win_tap;
        if (to_ll_hooks(ll_owner, lk, call)) return;
    }
    if (quiet) return;
    post_input(tgt, msg, legacy_vk, lp);
}

// A character that no key stands for comes as the key VK_PACKET, of which TranslateMessage makes WM_CHAR. WM_CHAR alone would do for
// most programs, but some take only text that belongs to a key. Low-level hooks find the character in the place of the scan code.
void packet(Window* w, char16_t ch, bool down, u64 extra = 0, Call* call = nullptr) {
    LlKey k;
    k.msg = down ? 0x100 : 0x101;
    k.vk = k.key = 0xE7;
    k.scan = ch;
    k.flags = 0x10u /*LLKHF_INJECTED*/ | (down ? 0u : 0x80u);
    k.time = static_cast<u32>(now_ms());
    k.extra = extra;
    k.target = w ? w->hwnd : 0;
    k.legacy_vk = 0xE7 | u64(ch) << 16;
    k.legacy_lp = down ? 1 : 0xC0000001;
    if (const u32 owner = ll_key_hook_owner(); owner && to_ll_hooks(owner, k, call)) return;
    post_input(w, k.msg, k.legacy_vk, k.legacy_lp);
}

// A phone's input method and the extra key row send a tap without any time between down and up. DirectInput's
// unbuffered GetDeviceState can miss both, even though its raw-input thread received them. A program in front that reads the
// keyboard raw gets the key up a few frames later, from a thread of its own, so that the mouse and other keys do not wait for it.
// Ordinary text fields and Windows SendInput keep their usual timing.
struct LateUp {
    u8 vk;
    std::chrono::steady_clock::time_point due;
};
std::mutex g_late_mu;  // the user lock is taken first
std::condition_variable g_late_cv;
std::deque<LateUp> g_late;  // in the order in which they came; also keys whose time is over already, but which come after others

void late_ups() {
    for (;;) {
        {
            std::unique_lock lk(g_late_mu);
            g_late_cv.wait(lk, [] { return !g_late.empty(); });
            const auto due = g_late.front().due;
            if (std::chrono::steady_clock::now() < due) {
                g_late_cv.wait_until(lk, due);
                continue;
            }
        }
        UserGuard g;
        u8 vk;
        {
            std::lock_guard lk(g_late_mu);
            if (g_late.empty() || std::chrono::steady_clock::now() < g_late.front().due) continue;  // it went up meanwhile
            vk = g_late.front().vk;
            g_late.pop_front();
        }
        key(vk, false);
    }
}

// The keys that are to go up do so now: all of them, or this one.
void up_now(int vk = -1) {
    std::vector<u8> up;
    {
        std::lock_guard lk(g_late_mu);
        for (auto& l : g_late)
            if (vk < 0 || l.vk == vk) up.push_back(l.vk);
        std::erase_if(g_late, [&](const LateUp& l) { return vk < 0 || l.vk == vk; });
    }
    for (u8 k : up) key(k, false);
}

bool is_modifier(u8 vk) { return (vk >= 0x10 && vk <= 0x12) || (vk >= 0xA0 && vk <= 0xA5) || vk == 0x5B || vk == 0x5C; }

// A modifier of the tap before would change the next key.
void modifiers_up() {
    bool late = false;
    {
        std::lock_guard lk(g_late_mu);
        for (auto& l : g_late) late |= is_modifier(l.vk);
    }
    if (late) up_now();
}

// The user lock is held.
void host_key(u8 vk, bool down, char16_t types = 0) {
    static std::chrono::steady_clock::time_point pressed[256];
    constexpr std::chrono::milliseconds kTap{50};
    const auto now = std::chrono::steady_clock::now();
    if (down) {
        modifiers_up();
        up_now(vk);  // the same key again
        if (!(input_state().keys[vk] & 0x80)) pressed[vk] = now;
        return key(vk, true, false, types);
    }
    if (input_state().keys[vk] & 0x80) {
        const Queue* front = find_queue(foreground_thread());
        const auto& raw = input_state().raw;
        const bool polling = front && std::any_of(raw.begin(), raw.end(), [&](const auto& r) { return r.usage == 6 && r.pid == front->pid; });
        std::lock_guard lk(g_late_mu);
        if (std::any_of(g_late.begin(), g_late.end(), [&](const LateUp& l) { return l.vk == vk; })) return;
        if ((polling && now - pressed[vk] < kTap) || !g_late.empty()) {
            auto due = pressed[vk] + kTap;
            if (!g_late.empty()) due = std::max(due, g_late.back().due);
            g_late.push_back({vk, due});
            static std::once_flag once;
            std::call_once(once, [] { std::thread(late_ups).detach(); });
            g_late_cv.notify_one();
            return;
        }
    }
    key(vk, false, false, types);
}

void character(u32 ch) {
    Window* w = keyboard_target();
    const u32 layout = thread_layout(w ? w->tid : 0);
    // What a key of the layout types comes as that key, also from a keyboard on the screen: hooks for all keys look for keys, games and
    // players have shortcuts, and some fields for a password take nothing else.
    // Not for Remote Desktop: the input method of the other computer would compose the letters again that Android's is done with. The space
    // bar stays a key there, as it does more than to type.
    if (ch >= 0x20 && ch <= 0xFFFF && (ch == ' ' || !ll_key_hook_wants_text())) {
        const u32 mapped = key_for(layout, static_cast<char16_t>(ch));
        if (mapped != ~0u && !(mapped & 0x600)) {
            const u8 vk = static_cast<u8>(mapped & 0xFF);
            modifiers_up();
            const u8* keys = input_state().keys;
            const bool caps = vk >= 'A' && vk <= 'Z' && (keys[0x14] & 1);
            const bool shift = ((mapped & 0x100) != 0) != caps && !(keys[0x10] & 0x80);
            if (shift) host_key(0xA0, true);
            host_key(vk, true, static_cast<char16_t>(ch));
            host_key(vk, false);
            if (shift) host_key(0xA0, false);
            return;
        }
    }
    if (ch == 8 || ch == 9 || ch == 13 || ch == 27) {  // these are keys, and programs look for them as such
        host_key(static_cast<u8>(ch), true, static_cast<char16_t>(ch));
        host_key(static_cast<u8>(ch), false);
        return;
    }
    auto put = [&](u32 unit) {
        packet(w, static_cast<char16_t>(unit), true);
        packet(w, static_cast<char16_t>(unit), false);
    };
    if (ch > 0xFFFF) {
        put(0xD800 + ((ch - 0x10000) >> 10));
        put(0xDC00 + ((ch - 0x10000) & 0x3FF));
        return;
    }
    put(ch);
}

}  // namespace

static u64 g_nc_hover_hwnd = 0;

static void clear_caption_hover() {
    if (!g_nc_hover_hwnd) return;
    if (Window* old = window(g_nc_hover_hwnd); old && old->hovered) {
        old->hovered = 0;
        if (!old->dead && !old->destroying && old->visible()) draw_frame(old);
    }
    g_nc_hover_hwnd = 0;
}

static void update_caption_hover(i32 x, i32 y, Window* now) {
    Window* top = now ? now->top() : nullptr;
    u8 hit = 0;
    if (top && !top->dead && !top->destroying && top->visible() && !top->server_proc && !top->pressed && enabled(top)) {
        const u32 s = top->style();
        const Rect& cl = top->client();
        const bool in_client = x >= cl.left && x < cl.right && y >= cl.top && y < cl.bottom;
        if ((s & (WS_CAPTION | WS_SYSMENU)) == (WS_CAPTION | WS_SYSMENU) && (top->glass || !in_client)) {
            for (u32 b : {20u, 9u, 8u}) {
                if (b == 9 && !(s & WS_MAXIMIZEBOX) && !(s & WS_MINIMIZE)) continue;
                if (b == 8 && !(s & WS_MINIMIZEBOX)) continue;
                const Rect r = button_rect(top, b);
                if (!r.empty() && x >= r.left && x < r.right && y >= top->rect().top && y < r.bottom) {
                    hit = static_cast<u8>(b);
                    break;
                }
            }
        }
    }
    const u64 next_hwnd = hit ? top->hwnd : 0;
    if (g_nc_hover_hwnd && g_nc_hover_hwnd != next_hwnd) clear_caption_hover();
    if (top && top->hovered != hit) {
        top->hovered = hit;
        draw_frame(top);
    }
    g_nc_hover_hwnd = next_hwnd;
}

void check_leave(i32 x, i32 y, Window* now, bool sink) {
    Input& in = input_state();
    u64 h = now ? now->hwnd : 0;
    if (Window* old = window(in.over)) {
        Queue& q = queue_of(old->tid);
        Window* t = window(q.track_hwnd);
        if (t && (q.track_flags & 2)) {
            Rect cl = t->client();
            bool inside = h == t->hwnd && (sink || (q.track_flags & 0x10) || (x >= cl.left && x < cl.right && y >= cl.top && y < cl.bottom));
            if (!inside) {
                bool nc = q.track_flags & 0x10;
                q.track_flags = 0;
                q.track_hwnd = 0;
                post_message(t, nc ? 0x2A2 : 0x2A3 /*WM_MOUSELEAVE*/, 0, 0);
            }
        }
    }
    in.over = h;
    in.over_sink = sink;
    update_caption_hover(x, y, now);
}

void leave_sink(Msg* next) {
    Input& in = input_state();
    Window *w = window(in.sink.hwnd), *to = next ? window(next->sink.hwnd) : nullptr;
    if (!in.sink.hwnd || (to && to == w)) return;
    if (w && to && to->tid == w->tid) next->left = w->hwnd;
    else if (w) post_message(w, 0x24A /*WM_POINTERLEAVE*/, u64(in.sink_flags) << 16 | 1, 0);
    in.sink = {}, in.sink_held = false;
}

void leave_pointed(Window* now) {
    Input& in = input_state();
    Window* w = window(in.pointed);
    if (!w || (now && now->tid == w->tid)) return;
    post_message(w, 0x24A, u64(in.pointed_flags & 0x2002) << 16 | 1, 0);  // no button is down; who let it go may have been a loop of ours
    in.pointed = 0;
}
// The window at the mouse gets a WM_MOUSEMOVE though the user has not moved it, also one that hears of the mouse as of a pointer, or that of
// an input sink. No pointer has left another for that: this is told when the mouse moves.
static void tell_of_mouse(Window* w) {
    const Input& in = input_state();
    if (Window* held = in.capture || in.sink_held ? nullptr : window(in.pointed_held)) w = held;
    if (!w || !w->tid) return check_leave(in.x, in.y, w);
    Queue& q = queue_of(w->tid);
    if (!q.input.empty() && q.input.back().still) q.input.pop_back();  // one is enough, for a thread that takes none for a while
    Msg m = message_now(w->hwnd, 0x200, mouse_keys());
    m.pointer_counter = performance_counter();
    m.raw = m.still = true;
    q.input.push_back(m);
    q.notify(0x2);
}

// A program has moved the mouse. What the user moved before stays in the queue: a game adds it up.
static void mouse_put() {
    Input& in = input_state();
    Window* w = window(in.capture);
    if (!w) {
        w = window_from_point(in.x, in.y);
        in.under = w ? w->hwnd : 0;
    }
    tell_of_mouse(w);
}

// A window comes under the mouse by itself: it opens or moves, or the one above it goes. As on Windows it gets a WM_MOUSEMOVE then:
// Office takes a press only where it saw the mouse before. Whether the mouse has left the other one is known after the hit test.
void look_under_mouse() {
    Input& in = input_state();
    if (in.layout == layout_generation() || !(in.said_x || in.said_y) || window(in.capture)) return;  // or the mouse was nowhere yet
    in.layout = layout_generation();
    Window* w = window_from_point(in.x, in.y);
    if ((w ? w->hwnd : 0) == in.under) return;
    in.under = w ? w->hwnd : 0;
    tell_of_mouse(w);
}

// Of the mouse event that is being told: what GetMessageExtraInfo says of its messages.
static thread_local u64 g_extra;

namespace {

void pointer(i32 x, i32 y, u32 buttons, const i32* moved, u64 counter) {
    Input& in = input_state();
    const i32 dx = moved ? moved[0] : x - in.said_x, dy = moved ? moved[1] : y - in.said_y;
    in.said_x = x;
    in.said_y = y;
    // A game that puts the pointer back into the middle all the time wants to know how far the mouse went.
    if (moved && in.warped && now_ms() - in.warped < 1000) x = in.x + dx, y = in.y + dy;
    if (moved) keep_in_clip(x, y);
    const bool moved_only = (dx || dy) && raw_move(dx, dy);
    set_cursor_pos(x, y);
    u32 old = in.buttons;
    in.buttons = buttons;
    if (!dx && !dy) look_under_mouse();  // a window that has just opened hears of the mouse before it is clicked
    Window* over = window_from_point(in.x, in.y);
    Window* cap = window(in.capture);
    Window* w = cap ? cap : over;
    if (Window* s = !cap ? window(in.sink_held ? in.sink.hwnd : in.pointed_held) : nullptr) w = s;
    if (!cap && !(old | buttons)) leave_pointed(over);
    if (!cap) {
        // Whether it is still at the sink is known after the hit test. Who has it while a button is down hears of that when it is let go.
        if (!over || !over->tid || (!in.over_sink && !window(in.pointed_held))) check_leave(in.x, in.y, over);
        in.under = over ? over->hwnd : 0;
    } else {
        clear_caption_hover();
    }
    if (over && over->server_proc) {  // a menu follows the finger
        in.touch_x = in.x;
        in.touch_y = in.y;
        in.touch = 2;
    }
    if (!w || !w->tid) return leave_sink();
    Queue& q = queue_of(w->tid);
    q.hover_due = now_ms() + q.hover_time;
    // The thread that gets it finds out what part of which window it is (message.cpp).
    auto send = [&](u32 msg, u32 which = 0) {
        if (msg == 0x200 && !q.input.empty() && q.input.back().raw && q.input.back().message == 0x200) {
            Msg& m = q.input.back();  // moves run together
            m.x = in.x;
            m.y = in.y;
            m.wParam = mouse_keys();
            m.time = static_cast<u32>(now_ms());
            m.pointer_counter = counter;
            m.extra = g_extra;
            return;
        }
        q.input.push_back(Msg{w->hwnd, msg, mouse_keys() | which << 16, 0, static_cast<u32>(now_ms()), in.x, in.y, true});
        q.input.back().pointer_counter = counter;
        q.input.back().extra = g_extra;
        q.notify(msg == 0x200 ? 0x2 : 0x4);
    };
    // Its message, or the one for both at the side and which of them it is; VK_LBUTTON and the others; RI_MOUSE_LEFT_BUTTON_DOWN and the others,
    // each before its _UP.
    static const struct { u32 bit, down, which; u8 vk; u32 raw; } kButtons[] = {
        {1, 0x201, 0, 1, 1}, {2, 0x204, 0, 2, 4}, {4, 0x207, 0, 4, 0x10}, {8, 0x20B, 1, 5, 0x40}, {16, 0x20B, 2, 6, 0x100}};
    bool any = false;
    for (auto& b : kButtons) {
        if (!((buttons ^ old) & b.bit)) continue;
        any = true;
        in.alt_alone = false;
        in.lang_pending = 0;
        const bool quiet = raw_button((buttons & b.bit) ? b.raw : b.raw * 2, 0);
        set_key(input_state().keys, b.vk, (buttons & b.bit) != 0);
        if (b.bit == 1 && (buttons & 1)) {
            in.click = now_ms();
            in.click_in = w->hwnd;
            in.click_at_x = in.x;
            in.click_at_y = in.y;
        }
        if (!quiet) send((buttons & b.bit) ? b.down : b.down + 1, b.which);
    }
    if (!any && !moved_only) send(0x200);
    if (!buttons) in.pointed_held = 0;
}

void wheel(i32 delta, bool sideways = false) {
    Input& in = input_state();
    if (raw_button(sideways ? 0x800 : 0x400, u32(delta) & 0xFFFF)) return;
    Window* w = window(in.capture);
    if (!w) w = window_from_point(in.x, in.y);
    if (!w || !w->tid) w = keyboard_target();
    u64 wp = (u64(u32(delta) & 0xFFFF) << 16) | mouse_keys();
    u64 lp = u64(u32(in.x) & 0xFFFF) | (u64(u32(in.y) & 0xFFFF) << 16);
    post_input(w, sideways ? 0x20E /*WM_MOUSEHWHEEL*/ : 0x20A /*WM_MOUSEWHEEL*/, wp, lp);
}

struct Injected {  // by SendInput
    u64 extra;
    Call& call;
};

// Shows it to the low-level hook, on that thread, and goes on from there; false when there is none.
bool hook_mouse(LlMouse m, const Injected* by) {
    const u32 owner = ll_mouse_hook_owner();
    Queue* q = owner ? find_queue(owner) : nullptr;
    if (!q) return false;
    m.time = static_cast<u32>(now_ms());
    if (by) m.flags = 1 /*LLMHF_INJECTED*/;
    m.extra = g_extra;
    if (by && by->call.th && static_cast<u32>(by->call.th->tid) == owner) {
        if (!call_ll_mouse_hooks(by->call, m)) deliver_mouse(m);
        return true;
    }
    if (m.msg == 0x200 && !q->ll_mice.empty()) {  // moves run together
        LlMouse& last = q->ll_mice.back();
        if (last.msg == 0x200 && last.relative == m.relative && last.flags == m.flags) {
            m.by[0] += last.by[0], m.by[1] += last.by[1];
            last = m;
            return true;
        }
    }
    q->ll_mice.push_back(m);
    q->notify(0x40 /*QS_SENDMESSAGE*/);
    return true;
}

// What came from the mouse: a hook sees a move, and each button, by itself.
void mouse_came(i32 x, i32 y, u32 buttons, const i32* moved, const Injected* by = nullptr) {
    Input& in = input_state();
    const u32 changed = buttons ^ in.told_buttons;
    in.told_buttons = buttons;
    // Save the arrival time before any hook can delay delivery.
    const u64 counter = performance_counter();
    if (by) g_extra = by->extra;
    struct Said { ~Said() { g_extra = 0; } } said;
    if (!ll_mouse_hook_owner()) return pointer(x, y, buttons, moved, counter);
    LlMouse m;
    m.pointer_counter = counter;
    m.to_x = m.x = x, m.to_y = m.y = y;
    if (moved) m.relative = true, m.by[0] = moved[0], m.by[1] = moved[1];
    if (moved && in.warped && now_ms() - in.warped < 1000) m.x = in.x + moved[0], m.y = in.y + moved[1];
    if (moved ? moved[0] || moved[1] : x != in.said_x || y != in.said_y || !changed) {
        m.msg = 0x200;
        if (!hook_mouse(m, by)) deliver_mouse(m);
    }
    static constexpr u32 kDown[] = {0x201, 0x204, 0x207, 0x20B, 0x20B};
    for (u32 i = 0; i < 5; ++i) {
        if (!(changed & (1u << i))) continue;
        m.msg = kDown[i] + ((buttons >> i & 1) ? 0 : 1);
        m.data = i < 3 ? 0 : (i - 2) << 16;
        if (!hook_mouse(m, by)) deliver_mouse(m);
    }
}

void wheel_came(i32 delta, bool sideways, const Injected* by = nullptr) {
    if (by) g_extra = by->extra;
    struct Said { ~Said() { g_extra = 0; } } said;
    LlMouse m;
    m.msg = sideways ? 0x20E : 0x20A;
    m.data = (u32(delta) & 0xFFFF) << 16;
    m.x = input_state().x, m.y = input_state().y;
    if (!hook_mouse(m, by)) wheel(delta, sideways);
}

// The user is there. Messengers stop sending and getting messages when nobody has touched anything for long.
void input_came() { *gp<u32>(server_info() + srv::dwLastInput) = tick_count(); }

}  // namespace

void deliver_mouse(const LlMouse& m) {
    Input& in = input_state();
    static constexpr i32 kStays[2] = {};
    g_extra = m.extra;
    struct Said { ~Said() { g_extra = 0; } } said;
    if (m.msg == 0x200) return pointer(m.to_x, m.to_y, in.buttons, m.relative ? m.by : nullptr, m.pointer_counter);
    if (m.msg == 0x20A || m.msg == 0x20E) return wheel(static_cast<i16>(m.data >> 16), m.msg == 0x20E);
    const u32 bit = m.msg < 0x204 ? 1 : m.msg < 0x207 ? 2 : m.msg < 0x20A ? 4 : m.data >> 16 == 1 ? 8 : 16;
    const bool down = m.msg == 0x201 || m.msg == 0x204 || m.msg == 0x207 || m.msg == 0x20B;
    pointer(in.said_x, in.said_y, down ? in.buttons | bit : in.buttons & ~bit, m.relative ? kStays : nullptr, m.pointer_counter);
}

constexpr u64 kByTouch = 0xFF515780;  // MI_WP_SIGNATURE, and the bit that tells a finger from a pen
void mouse_by_touch(i32 x, i32 y, u32 buttons) {
    g_extra = kByTouch;
    mouse_came(x, y, buttons, nullptr);
}
void wheel_by_touch(i32 delta, bool sideways) {
    g_extra = kByTouch;
    wheel_came(delta, sideways);
}

void deliver_legacy_key(const LlKey& k) {
    if (system_key(k.key, !(k.flags & 0x80), k.mods, k.win_tap) || k.quiet) return;
    Window* w = k.target ? window(k.target) : nullptr;
    if (!w) w = keyboard_target();
    post_input(w, k.msg, k.legacy_vk, k.legacy_lp);
}

void input_line(const std::string& line) {
    if (line.size() < 2) return;
    const char* a = line.c_str() + 2;
    UserGuard g;
    if (std::strchr("kctmwhu", line[0])) input_came();
    switch (line[0]) {
    case 'k': {
        unsigned vk = 0, down = 0, ch = 0;
        if (std::sscanf(a, "%u %u %u", &vk, &down, &ch) < 2) break;
        if (!vk && down) {
            Input& in = input_state();
            in.alt_alone = in.win_alone = false;
            in.lang_pending = 0;
        } else host_key(static_cast<u8>(vk), down != 0, static_cast<char16_t>(ch));
        break;
    }
    case 'c': {
        unsigned ch = 0;
        if (std::sscanf(a, "%u", &ch) == 1) character(ch);
        break;
    }
    case 'j':
        pad_line(a);
        break;
    case 't': {
        std::u16string s = cp_to_utf16(65001, std::string(a));
        for (char16_t ch : s) character(ch == u'\n' ? u'\r' : ch);
        break;
    }
    case 'w': {
        int d = 0;
        if (std::sscanf(a, "%d", &d) == 1) wheel_came(d, false);
        break;
    }
    case 'h': {
        int d = 0;
        if (std::sscanf(a, "%d", &d) == 1) wheel_came(d, true);
        break;
    }
    case 'u':
        touch_line(a);
        break;
    case 'U':
        touch_screen_line(a);
        break;
    case 'm': {
        int x = 0, y = 0, by[2] = {};
        unsigned b = 0;
        const int n = std::sscanf(a, "%d %d %u %d %d", &x, &y, &b, &by[0], &by[1]);
        if (n >= 3) mouse_came(x, y, b, n == 5 ? by : nullptr);
        break;
    }
    case 'I':
        clipboard_set_image(line);
        break;
    case 'P':
    case 'p': {
        std::string s;
        for (const char* p = a; *p; ++p) {
            if (*p == '\\' && p[1]) {
                ++p;
                if (*p == 'n') s += line[0] == 'P' ? "\n" : "\r\n";
                else s += *p;
            } else {
                s += *p;
            }
        }
        if (line[0] == 'P') clipboard_set_files(cp_to_utf16(65001, s));
        else clipboard_set_text(cp_to_utf16(65001, s));
        break;
    }
    case 'd': {  // for debugging: the windows, in z-order
        std::function<void(Window*, int)> show = [&](Window* w, int depth) {
            for (Window* k = w->first_child(); k; k = k->next()) {
                const Rect &r = k->rect(), &cl = k->client();
                PN_INFO("[tree] %*s%llx %s '%s' %d,%d %dx%d client %d,%d %dx%d style %x ex %x%s%s layered %x surface %d%s", depth * 2, "",
                        k->hwnd, narrow(k->cls ? str(k->cls->name) : u"").c_str(), narrow(k->title()).c_str(), r.left,
                        r.top, r.width(), r.height(), cl.left, cl.top, cl.width(), cl.height(), k->style(), k->exstyle(),
                        k->visible() ? "" : " hidden", k->has_shape ? " shaped" : "", k->layered, k->surf != nullptr, k->glass ? " glass" : "");
                show(k, depth + 1);
            }
        };
        show(desktop(), 0);
        break;
    }
    case 'a': {
        unsigned pid = 0;
        if (std::sscanf(a, "%u", &pid) != 1) break;
        for (Window* k = desktop()->first_child(); k; k = k->next())
            if (k->pid == pid && k->visible() && !k->server_proc) {
                activate(nullptr, k);
                break;
            }
        break;
    }
    case 'T': {  // host tray click: T <hwnd> <id> <0=open|1=menu>
        unsigned long long hwnd = 0;
        unsigned id = 0;
        int action = 0;
        if (std::sscanf(a, "%llu %u %d", &hwnd, &id, &action) != 3) break;
        Display& d = display();
        for (u32 i = 0; i < d.tray_count; ++i) {
            const TrayIcon& t = d.tray[i];
            if (t.hwnd != hwnd || t.id != id || !t.callback) continue;
            Window* tw = window(t.hwnd);
            if (!tw) break;
            const i32 x = std::max(0, screen_w() - 40), y = std::max(0, screen_h() - 60);
            if (action == 1) {
                input_state().x = x;
                input_state().y = y;
            }
            const u64 pt = static_cast<u32>(x & 0xFFFF) | (static_cast<u64>(y & 0xFFFF) << 16);
            auto tell = [&](u32 m) {
                if (t.version >= 4) post_message(tw, t.callback, pt, m | (static_cast<u64>(t.id) << 16));
                else post_message(tw, t.callback, t.id, m);
            };
            if (action == 1) {
                tell(0x205 /*WM_RBUTTONUP*/);
                if (t.version >= 3 /*NOTIFYICON_VERSION*/) tell(0x7B /*WM_CONTEXTMENU*/);
            } else {
                tell(0x202 /*WM_LBUTTONUP*/);
                tell(t.version >= 3 /*NOTIFYICON_VERSION*/ ? 0x400 /*NIN_SELECT*/ : 0x203 /*WM_LBUTTONDBLCLK*/);
                for (Window* k = desktop()->first_child(); k; k = k->next()) {
                    if (k->pid == tw->pid && main_window(k)) {
                        if (k->style() & WS_MINIMIZE) post_message(k, 0x0112 /*WM_SYSCOMMAND*/, 0xF120 /*SC_RESTORE*/, 0);
                        break;
                    }
                }
            }
            break;
        }
        break;
    }
    }
}

// NtUserSendInput(count, INPUT*, size of one) -> how many were taken
NTSYS(NtUserSendInput) {
    u32 n = c.arg32(0);
    if (!c.arg(1) || c.arg32(2) != 40) {
        set_last_error(c, 87);
        return 0;
    }
    if (n) input_came();
    for (u32 i = 0; i < n; ++i) {
        u64 at = c.arg(1) + u64(i) * 40, in = at + 8;
        u32 type = *gp<u32>(at);
        if (type == 1) {  // the keyboard
            u16 vk = *gp<u16>(in), scan = *gp<u16>(in + 2);
            u32 flags = *gp<u32>(in + 4);
            u64 extra = *gp<u64>(in + 16);
            bool up = flags & 2 /*KEYEVENTF_KEYUP*/;
            if (flags & 4 /*KEYEVENTF_UNICODE*/) {
                packet(keyboard_target(), static_cast<char16_t>(scan), !up, extra, &c);
            } else {
                const bool extended = flags & 1;
                if (flags & 8 /*KEYEVENTF_SCANCODE*/) {
                    Window* target = keyboard_target();
                    vk = static_cast<u16>(vk_of_scan(scan | (extended ? 0xE000 : 0), thread_layout(target ? target->tid : w32(c).tid)));
                }
                if (vk) key(static_cast<u8>(vk), !up, extended && vk == 0x0D, 0, true, extra, &c,
                            (flags & 8) ? (scan | (extended ? 0xE000u : 0u)) : 0);
            }
        } else if (type == 0) {  // the mouse
            i32 dx = *gp<i32>(in), dy = *gp<i32>(in + 4), data = *gp<i32>(in + 8);
            u32 flags = *gp<u32>(in + 12), buttons = input_state().told_buttons;
            const Injected from{*gp<u64>(in + 24), c};
            i32 x = input_state().x, y = input_state().y;
            if (flags & 1) {  // MOUSEEVENTF_MOVE
                bool absolute = flags & 0x8000;
                x = absolute ? static_cast<i32>(i64(dx) * screen_w() / 65536) : x + dx;
                y = absolute ? static_cast<i32>(i64(dy) * screen_h() / 65536) : y + dy;
                keep_in_clip(x, y);
            }
            for (u32 b = 0; b < 3; ++b) {
                if (flags & (2u << (2 * b))) buttons |= 1u << b;
                if (flags & (4u << (2 * b))) buttons &= ~(1u << b);
            }
            if (flags & 0x80 /*MOUSEEVENTF_XDOWN*/) buttons |= (data & 3) << 3;
            if (flags & 0x100) buttons &= ~((data & 3u) << 3);
            const i32 by[2] = {(flags & 1) ? dx : 0, (flags & 1) ? dy : 0};
            if ((flags & 1) || buttons != input_state().told_buttons) mouse_came(x, y, buttons, (flags & 0x8001) == 0x8001 ? nullptr : by, &from);
            if (flags & 0x800) wheel_came(data, false, &from);
            if (flags & 0x1000) wheel_came(data, true, &from);
        }
    }
    return n;
}

// ---- translation --------------------------------------------------------------------------

// NtUserTranslateMessage(MSG*, flags): WM_KEYDOWN -> WM_CHAR
NTSYS(NtUserTranslateMessage) {
    u64 m = c.arg(0);
    if (!m) return 0;
    u32 msg = *gp<u32>(m + 8);
    if (msg != 0x100 && msg != 0x104) return 0;
    Window* w = window(*gp<u64>(m));
    if (!w) return 0;
    u32 vk = static_cast<u32>(*gp<u64>(m + 0x10));
    Queue& q = queue_of(w->tid);
    const u8* keys = q.keys;
    const u32 layout = thread_layout(w->tid);
    const u32 mods = typing_modifiers(layout, keys);
    Typed t = typed_by(layout, vk, mods, keys[0x14] & 1);
    if (const char16_t ch = q.types[vk & 0xFF]; ch && types_override(layout, mods, keys)) t = {std::u16string(1, ch), false};
    if (vk == 0xE7 && q.packet) t = {std::u16string(1, q.packet), false};
    if (t.text.empty()) return 0;
    const bool alt = msg == 0x104;
    if (q.accent) t = {with_accent(layout, q.accent, t.text[0]), false};
    q.accent = t.dead ? t.text[0] : 0;
    // WM_CHAR, WM_DEADCHAR and the same with Alt
    for (auto ch = t.text.rbegin(); ch != t.text.rend(); ++ch)
        q.posted.push_front(message_now(w->hwnd, (alt ? 0x106u : 0x102u) + (t.dead ? 1 : 0), *ch, *gp<u64>(m + 0x18)));
    return 1;
}

// NtUserToUnicodeEx(vk, scan, keystate[256], buffer, count, flags, hkl) -> characters, -1 for an accent.
// Flag 4: the accent that waits stays as it is.
NTSYS(NtUserToUnicodeEx) {
    u32 vk = c.arg32(0);
    const u8* ks = c.arg(2) ? gp<u8>(c.arg(2)) : nullptr;
    u64 buf = c.arg(3);
    i32 n = static_cast<i32>(c.arg32(4));
    if (!ks || !buf || n < 1) return 0;
    if (c.arg32(1) & 0x8000) return 0;  // the key goes up
    u32 layout = klid_from_hkl(c.arg(6));
    if (!layout) layout = thread_layout(w32(c).tid);
    const u32 mods = typing_modifiers(layout, ks);
    Typed t = typed_by(layout, vk, mods, ks[0x14] & 1);
    Queue& q = queue_of(w32(c).tid);
    const Input& in = input_state();
    const char16_t ch = q.keys[vk & 0xFF] & 0x80 ? q.types[vk & 0xFF] : in.keys[vk & 0xFF] & 0x80 ? in.types[vk & 0xFF] : u'\0';
    if (ch && types_override(layout, mods, ks)) t = {std::u16string(1, ch), false};
    if (vk == 0xE7 && q.packet) t = {std::u16string(1, q.packet), false};
    if (t.text.empty()) return 0;
    if (q.accent) t = {with_accent(layout, q.accent, t.text[0]), false};
    if (!(c.arg32(5) & 4)) q.accent = t.dead ? t.text[0] : 0;
    const u32 len = std::min<u32>(static_cast<u32>(n), static_cast<u32>(t.text.size()));
    std::memcpy(gp<void>(buf), t.text.data(), len * 2);
    if (len < static_cast<u32>(n)) gp<char16_t>(buf)[len] = 0;
    return t.dead ? static_cast<u64>(-1) : len;
}

// NtUserGetCursorPos(POINT*)
NTSYS(NtUserGetCursorPos) {
    if (!c.arg(0)) return 0;
    i32 x, y;
    cursor_pos(x, y);
    gp<i32>(c.arg(0))[0] = x;
    gp<i32>(c.arg(0))[1] = y;
    return 1;
}

}  // namespace pn::win32k
