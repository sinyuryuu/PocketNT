// The keyboard's layout (keyboard.cpp). Modifiers: Shift 1, Ctrl 2, Alt 4.
#pragma once
#include <string>

#include "../nt.hpp"

namespace pn::win32k {

// One input layout of the session: its number (KLID), the language in its handle, the number in the handle, and the layout
// DLL's name in System32 without ".DLL".
struct LayoutEntry {
    u16 lang = 0;
    u32 klid = 0;
    char16_t file[16] = {};
    u16 id = 0;
};

// Reads the session's layouts once, before the first GUI thread or user server connection needs system metrics.
void layouts_init();
void update_keyboard_metric();  // if the display host already made the shared system metrics
u32 layout_count();
LayoutEntry layout_at(u32 i);
u32 layout_default();  // KLID of the default layout
u64 layout_handle_of(u32 klid);  // HKL
u32 klid_from_hkl(u64 hkl);  // 0: none such
u32 layout_charset(u32 klid);  // for WM_INPUTLANGCHANGE's wParam
u32 layout_next_language(u32 klid);     // next layout of another language (Alt+Shift)
u32 layout_next_same_language(u32 klid);  // next layout of the same language (Ctrl+Shift)
u32 layout_next(u32 klid);              // HKL_NEXT
u32 layout_prev(u32 klid);              // HKL_PREV

u32 layout_vk(u32 klid, u32 scan);  // the key with a plain scan code, 0: none
u32 layout_scan(u32 klid, u32 vk);
bool layout_has_altgr(u32 klid);
struct Typed {
    std::u16string text;
    bool dead = false;  // an accent that waits for its letter
};
Typed typed_by(u32 klid, u32 vk, u32 mods, bool caps);
std::u16string with_accent(u32 klid, char16_t accent, char16_t ch);  // one character, or both if they do not go together
u32 key_for(u32 klid, char16_t ch);  // the key and modifiers << 8 that type it, ~0: none

}  // namespace pn::win32k
