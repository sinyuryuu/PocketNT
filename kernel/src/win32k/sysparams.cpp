// System metrics, colours and parameters. user32 reads metrics and colours from SERVERINFO
// (GetSystemMetrics, GetSysColor, GetSysColorBrush) and asks for the rest.
#include <cstring>

#include "../boot.hpp"
#include "../log.hpp"
#include "../nls.hpp"
#include "../registry.hpp"
#include "../syscall.hpp"
#include "draw.hpp"
#include "keyboard.hpp"
#include "window.hpp"

namespace pn::win32k {

namespace {

constexpr char16_t kDesktopKey[] = u"\\REGISTRY\\USER\\S-1-5-21-1385281523-3014575127-2380912836-1000\\Control Panel\\Desktop";

// Defaults of Windows 10/11 at 96 DPI (COLORREF).
constexpr u32 kColors[31] = {
    0xC8C8C8, 0x000000, 0xD1B499, 0xDBCDBF, 0xF0F0F0, 0xFFFFFF, 0x646464, 0x000000,
    0x000000, 0x000000, 0xB4B4B4, 0xFCF7F4, 0xABABAB, 0xD77800, 0xFFFFFF, 0xF0F0F0,
    0xA0A0A0, 0x6D6D6D, 0x000000, 0x000000, 0xFFFFFF, 0x696969, 0xE3E3E3, 0x000000,
    0xE1FFFF, 0xB5B5B5, 0xCC6600, 0xEAD1B9, 0xF2E4D7, 0xFF9933, 0xF0F0F0,
};

// The metrics user32 scales by DPI live in a second table, in this order.
constexpr int kDpiMetric[][2] = {
    {2, 0}, {3, 1}, {4, 2}, {9, 3}, {10, 4}, {11, 5}, {12, 6}, {13, 7}, {14, 8}, {15, 9},
    {20, 10}, {21, 11}, {30, 12}, {31, 13}, {32, 14}, {33, 15}, {34, 16}, {35, 17}, {38, 18},
    {39, 19}, {49, 20}, {50, 21}, {51, 22}, {52, 23}, {53, 24}, {54, 25}, {55, 26}, {71, 27},
    {72, 28}, {92, 29},
};

}  // namespace

// A length at 96 DPI, at another.
static i32 at_dpi(i32 v, u32 dpi) { return (v * static_cast<i32>(dpi) + 48) / 96; }

i32 sys_metric(int i, u32 dpi) {
    i32 w = screen_w(), h = screen_h();
    auto s = [dpi](i32 v) { return at_dpi(v, dpi); };
    switch (i) {
    case 0: case 16: case 78: return w;
    case 1: case 79: return h;
    case 17: return h - s(23);
    case 2: case 3: case 9: case 10: case 20: case 21: return s(17);
    case 4: case 51: return s(23);
    case 5: case 6: case 83: case 84: return 1;
    case 7: case 8: return 3;
    case 11: case 12: case 13: case 14: return s(32);
    case 15: return s(20);
    case 19: case 75: case 80: case 81: return 1;
    case 28: case 34: return s(136);
    case 29: case 35: return s(39);
    case 30: return s(36);
    case 31: return s(22);
    case 32: case 33: return 3 + s(1);
    case 36: case 37: case 68: case 69: return s(4);
    case 38: case 39: return s(75);
    case 43: return 5;
    case 45: case 46: return 2;
    case 47: case 57: return s(160);
    case 48: case 58: return s(28);
    case 49: case 50: return s(16);
    case 52: case 53: case 54: case 55: return s(22);
    case 56: return s(8);
    case 59: return w + s(26);
    case 60: return h + s(26);
    case 61: return w + s(16);
    case 62: return h + s(16);
    case 63: return 3;
    case 71: case 72: return s(15);
    case 42: return cp_double_byte(g_config.acp);  // SM_DBCSENABLED
    case 74:  // SM_MIDEASTENABLED: editors use this to enable bidirectional controls
        for (u32 k = 0; k < layout_count(); ++k) {
            const u16 language = layout_at(k).lang & 0x3FF;
            if (language == 0x0D || language == 0x01) return 1;  // Hebrew or Arabic
        }
        return 0;
    case 92: return s(4);
    default: return 0;
    }
}
i32 sys_metric(int i) { return sys_metric(i, system_dpi()); }

u32 sys_color(int i) { return i >= 0 && i < 31 ? kColors[i] : 0; }

// user32 answers SM_DBCSENABLED and SM_MIDEASTENABLED from flags, not from the table of metrics. By the first it also knows that a
// character of Chinese, Japanese or Korean is two bytes for an ANSI program: in CharNextA, and as two WM_CHAR.
constexpr u32 kDoubleByte = 2, kMidEast = 8;
static void set_right_to_left(u64 psi) {
    const i32 on = sys_metric(74);
    *gp<i32>(psi + srv::aiSysMet + 4 * 74) = on;
    *gp<u32>(psi) = (*gp<u32>(psi) & ~kMidEast) | (on ? kMidEast : 0);
}

// The host can create the desktop before a Windows process has read the keyboard preload list.
void update_keyboard_metric() {
    if (!session_has(SLOT_SHARED)) return;
    set_right_to_left(server_info());
}

void fill_screen_metrics(u64 psi) {
    for (int i : {0, 1, 16, 17, 59, 60, 61, 62, 78, 79}) *gp<i32>(psi + srv::aiSysMet + 4u * i) = sys_metric(i);
}

static u32 step_dpi(u32 k) { return k ? 96 + 24 * (k - 1) : system_dpi(); }

namespace {

void logfont(u64 p, i32 height, i32 weight) {
    // ANSI controls interpret bytes using the selected font's character set.
    const char16_t* face = installed_language().ui_font;
    std::memset(gp<void>(p), 0, 0x5c);
    *gp<i32>(p) = height;
    *gp<i32>(p + 0x10) = weight;
    *gp<u8>(p + 0x17) = 1;  // DEFAULT_CHARSET
    *gp<u8>(p + 0x1a) = 5;  // CLEARTYPE_QUALITY
    for (int i = 0; face[i] && i < 31; ++i) gp<char16_t>(p + 0x1c)[i] = face[i];
}

}  // namespace

void fill_server_metrics(u64 psi) {
    for (int i = 0; i < 0x60; ++i) *gp<i32>(psi + srv::aiSysMet + 4u * i) = sys_metric(i);
    if (sys_metric(42)) *gp<u32>(psi) |= kDoubleByte;
    set_right_to_left(psi);
    for (u32 k = 0; k < srv::dpiSteps; ++k)
        for (auto& m : kDpiMetric)
            *gp<i32>(psi + srv::aiSysMetDpi + u64(k) * srv::dpiMetrics * 4 + 4u * m[1]) = sys_metric(m[0], step_dpi(k));
    for (int i = 0; i < 31; ++i) *gp<u32>(psi + srv::argbSystem + 4u * i) = kColors[i];
    *gp<u16>(psi + srv::dpiSystem) = static_cast<u16>(system_dpi());
    *gp<u16>(psi + srv::dpiSystem2) = static_cast<u16>(system_dpi());
    *gp<u16>(psi + srv::bitsPixel) = 32;
    logfont(psi + srv::lfMessage, -at_dpi(12, system_dpi()) - 1, 400);  // user32 rounds the height up, which makes it 1 less high
    for (u32 k = 0; k < srv::dpiSteps; ++k) {
        const u64 e = psi + srv::dpiInfo + k * srv::dpiInfoSize;
        const u32 dpi = step_dpi(k);
        *gp<i32>(e + srv::dpiInfo_iBorder) = 1;
        // The system font: 16 high (13 above the baseline, 3 below), 7 wide on average, 14 at most, bold.
        gp<i32>(e + srv::dpiInfo_cxSysFontChar)[0] = at_dpi(8, dpi);
        gp<i32>(e + srv::dpiInfo_cxSysFontChar)[1] = at_dpi(16, dpi);
        const i32 up = at_dpi(13, dpi), all = at_dpi(16, dpi), inner = at_dpi(3, dpi), aspect = static_cast<i32>(system_dpi());
        const i32 metrics[11] = {all, up, all - up, inner, 0, at_dpi(7, dpi), at_dpi(14, dpi), 700, 0, aspect, aspect};
        std::memcpy(gp<void>(e + srv::dpiInfo_tmSysFont), metrics, sizeof metrics);
    }
}

void fill_server_brushes(u64 psi, const std::function<u64(u32)>& make) {
    for (int i = 0; i < 31; ++i) *gp<u64>(psi + srv::ahbrSystem + 8u * i) = make(kColors[i]);
}

// NtUserGetSysColorBrush... are client-side. NtUserSetSysColors: accepted, not kept.
NTSYS(NtUserSetSysColors) { return 1; }

// A number below the person's Control Panel, which is there as text or as a number.
static u32 person_number(const char16_t* key, const char16_t* name, u32 without) {
    constexpr char16_t kPanel[] = u"\\REGISTRY\\USER\\S-1-5-21-1385281523-3014575127-2380912836-1000\\Control Panel\\";
    std::shared_ptr<RegNode> node;
    RegistryLock lock;
    const RegValue* v = nt_success(reg_open(std::u16string(kPanel) + key, false, node)) && node ? reg_value(*node, name) : nullptr;
    if (!v || v->data.size() < 4) return without;
    if (v->type == reg::REG_DWORD) {
        u32 n;
        std::memcpy(&n, v->data.data(), 4);
        return n;
    }
    std::string text;
    for (size_t i = 0; i + 1 < v->data.size() && v->data[i]; i += 2) text += static_cast<char>(v->data[i]);
    if (text == "yes" || text == "Yes") return 1;
    char* end;
    const long n = std::strtol(text.c_str(), &end, 10);
    return end == text.c_str() ? without : static_cast<u32>(n);
}

// How long the mouse rests on a window before that is told, for a program that does not say how long.
u32 mouse_hover_time() { return person_number(u"Mouse", u"MouseHoverTime", 400); }

// The switches of the user interface from SPI_GETACTIVEWINDOWTRACKING (0x1000) on are the bits of one value in the registry. Without it they are as
// Windows has them for a new person (DefaultValue below HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\VisualEffects): menus, lists,
// tooltips and what is in windows move and fade, and shadows are drawn, but not the one of the mouse pointer.
static bool preference(u32 bit) {
    u8 mask[8] = {0x9e, 0x1e, 0x07, 0x80, 0x12};
    std::shared_ptr<RegNode> key;
    RegistryLock lock;
    const RegValue* v = nt_success(reg_open(kDesktopKey, false, key)) && key ? reg_value(*key, u"UserPreferencesMask") : nullptr;
    if (v) std::memcpy(mask, v->data.data(), std::min(v->data.size(), sizeof mask));
    return bit / 8 < sizeof mask && mask[bit / 8] >> (bit % 8) & 1;
}

// The settings that are one number: where the person's registry has it, if it does, and what it is without that. The last ones (from
// SPI_GETMOUSEDOCKTHRESHOLD on, without a name) are what Windows 11 says at 96 DPI.
struct Setting {
    u32 action;
    const char16_t* key;
    const char16_t* name;
    u32 without;
    bool yes_or_no = false;
};
constexpr Setting kSettings[] = {
    {0x01, u"Sound", u"Beep", 1, true},                        // SPI_GETBEEP
    {0x05, nullptr, nullptr, 1},                               // SPI_GETBORDER
    {0x0a, u"Keyboard", u"KeyboardSpeed", 31},                 // SPI_GETKEYBOARDSPEED
    {0x0e, u"Desktop", u"ScreenSaveTimeOut", 0},               // SPI_GETSCREENSAVETIMEOUT
    {0x10, nullptr, nullptr, 0},                               // SPI_GETSCREENSAVEACTIVE: there is no screen saver
    {0x16, u"Keyboard", u"KeyboardDelay", 1},                  // SPI_GETKEYBOARDDELAY
    {0x19, u"Desktop\\WindowMetrics", u"IconTitleWrap", 1, true},  // SPI_GETICONTITLEWRAP
    {0x1b, nullptr, nullptr, 0},                               // SPI_GETMENUDROPALIGNMENT
    {0x23, nullptr, nullptr, 1},                               // SPI_GETFASTTASKSWITCH
    {0x26, u"Desktop", u"DragFullWindows", 1, true},           // SPI_GETDRAGFULLWINDOWS
    {0x38, u"Accessibility\\ShowSounds", u"On", 0, true},      // SPI_GETSHOWSOUNDS
    {0x44, u"Accessibility\\Keyboard Preference", u"On", 0, true},  // SPI_GETKEYBOARDPREF
    {0x46, u"Accessibility\\Blind Access", u"On", 0, true},    // SPI_GETSCREENREADER
    {0x4a, u"Desktop", u"FontSmoothing", 1, true},             // SPI_GETFONTSMOOTHING
    {0x4f, nullptr, nullptr, 0},                               // SPI_GETLOWPOWERTIMEOUT
    {0x50, nullptr, nullptr, 0},                               // SPI_GETPOWEROFFTIMEOUT
    {0x53, nullptr, nullptr, 0},                               // SPI_GETLOWPOWERACTIVE
    {0x54, nullptr, nullptr, 0},                               // SPI_GETPOWEROFFACTIVE
    {0x5e, u"Mouse", u"MouseTrails", 0},                       // SPI_GETMOUSETRAILS
    {0x5f, u"Mouse", u"SnapToDefaultButton", 0, true},         // SPI_GETSNAPTODEFBUTTON
    {0x62, u"Mouse", u"MouseHoverWidth", 4},                   // SPI_GETMOUSEHOVERWIDTH
    {0x64, u"Mouse", u"MouseHoverHeight", 4},                  // SPI_GETMOUSEHOVERHEIGHT
    {0x66, u"Mouse", u"MouseHoverTime", 400},                  // SPI_GETMOUSEHOVERTIME
    {0x68, u"Desktop", u"WheelScrollLines", 3},                // SPI_GETWHEELSCROLLLINES
    {0x6a, u"Desktop", u"MenuShowDelay", 400},                 // SPI_GETMENUSHOWDELAY
    {0x6c, u"Desktop", u"WheelScrollChars", 3},                // SPI_GETWHEELSCROLLCHARS
    {0x6e, nullptr, nullptr, 1},                               // SPI_GETSHOWIMEUI
    {0x70, u"Mouse", u"MouseSensitivity", 10},                 // SPI_GETMOUSESPEED
    {0x72, nullptr, nullptr, 0},                               // SPI_GETSCREENSAVERRUNNING
    {0x76, u"Desktop", u"ScreenSaverIsSecure", 0, true},       // SPI_GETSCREENSAVESECURE
    {0x78, u"Desktop", u"HungAppTimeout", 5000},               // SPI_GETHUNGAPPTIMEOUT
    {0x7a, u"Desktop", u"WaitToKillAppTimeout", 5000},         // SPI_GETWAITTOKILLTIMEOUT
    {0x7c, nullptr, nullptr, 5000},                            // SPI_GETWAITTOKILLSERVICETIMEOUT
    {0x82, u"Desktop", u"WindowArrangementActive", 1, true},   // SPI_GETWINARRANGING
    {0x8c, u"Desktop", u"DragFromMaximize", 1, true},          // SPI_GETDRAGFROMMAXIMIZE
    {0x8e, u"Desktop", u"SnapSizing", 1, true},                // SPI_GETSNAPSIZING
    {0x90, u"Desktop", u"DockMoving", 1, true},                // SPI_GETDOCKMOVING
    {0x9e, nullptr, nullptr, 0},                               // SPI_GETLOGICALDPIOVERRIDE
    {0x2000, u"Desktop", u"ForegroundLockTimeout", 200000},    // SPI_GETFOREGROUNDLOCKTIMEOUT
    {0x2002, u"Desktop", u"ActiveWndTrkTimeout", 0},           // SPI_GETACTIVEWNDTRKTIMEOUT
    {0x2004, u"Desktop", u"ForegroundFlashCount", 7},          // SPI_GETFOREGROUNDFLASHCOUNT
    {0x2006, u"Desktop", u"CaretWidth", 1},                    // SPI_GETCARETWIDTH
    {0x2008, u"Desktop", u"ClickLockTime", 1200},              // SPI_GETMOUSECLICKLOCKTIME
    {0x200a, u"Desktop", u"FontSmoothingType", 2},             // SPI_GETFONTSMOOTHINGTYPE
    {0x200c, nullptr, nullptr, 1200},                          // SPI_GETFONTSMOOTHINGCONTRAST
    {0x200e, u"Desktop", u"FocusBorderWidth", 1},              // SPI_GETFOCUSBORDERWIDTH
    {0x2010, u"Desktop", u"FocusBorderHeight", 1},             // SPI_GETFOCUSBORDERHEIGHT
    {0x2012, u"Desktop", u"FontSmoothingOrientation", 1},      // SPI_GETFONTSMOOTHINGORIENTATION
    {0x2014, nullptr, nullptr, 0},                             // SPI_GETMINIMUMHITRADIUS
    {0x2016, u"Accessibility", u"MessageDuration", 5},         // SPI_GETMESSAGEDURATION
    {0x201c, u"Desktop", u"MouseWheelRouting", 2},             // SPI_GETMOUSEWHEELROUTING
    {0x2022, u"Desktop", u"CaretTimeout", 5000},               // SPI_GETCARETTIMEOUT
    {0x2024, nullptr, nullptr, 0},                             // SPI_GETHANDEDNESS
    {0x7e, nullptr, nullptr, 64},                              // SPI_GETMOUSEDOCKTHRESHOLD
    {0x80, nullptr, nullptr, 72},                              // SPI_GETPENDOCKTHRESHOLD
    {0x84, nullptr, nullptr, 138},                             // SPI_GETMOUSEDRAGOUTTHRESHOLD
    {0x86, nullptr, nullptr, 144},                             // SPI_GETPENDRAGOUTTHRESHOLD
    {0x88, nullptr, nullptr, 64},                              // SPI_GETMOUSESIDEMOVETHRESHOLD
    {0x8a, nullptr, nullptr, 144},                             // SPI_GETPENSIDEMOVETHRESHOLD
    {0xa0, nullptr, nullptr, 6},                               // SPI_GETMOUSECORNERCLIPLENGTH
    {0x2018, nullptr, nullptr, 1},                             // SPI_GETCONTACTVISUALIZATION
    {0x201a, nullptr, nullptr, 31},                            // SPI_GETGESTUREVISUALIZATION
    {0x201e, nullptr, nullptr, 35},                            // SPI_GETPENVISUALIZATION
    {0x2020, nullptr, nullptr, 3},                             // SPI_GETPENARBITRATIONTYPE
};

// The settings that are a structure which begins with its size, and how large that is for a 64-bit program. The system takes no other size
// there; uiParam is 0 or the size, and for SPI_GETANIMATION it has to be the size. The rest is numbers, in the order of the structure.
static bool structure(u32 action, u32 ui, u64 pv) {
    auto fill = [&](u32 size, std::initializer_list<u32> numbers) {
        if (!pv || *gp<u32>(pv) != size || (ui != size && (ui || action == 0x48))) return false;
        std::memset(gp<void>(pv + 4), 0, size - 4);
        u64 at = pv;
        for (u32 n : numbers) *gp<u32>(at += 4) = n;
        return true;
    };
    constexpr char16_t kKeys[] = u"Accessibility\\Keyboard Response", kMouse[] = u"Accessibility\\MouseKeys";
    switch (action) {
    case 0x32:  // SPI_GETFILTERKEYS: flags, and how long to wait, until it repeats, between that, and after a key
        return fill(24, {person_number(kKeys, u"Flags", 126), person_number(kKeys, u"DelayBeforeAcceptance", 1000), person_number(kKeys, u"AutoRepeatDelay", 1000),
                         person_number(kKeys, u"AutoRepeatRate", 500), person_number(kKeys, u"BounceTime", 0)});
    case 0x34: return fill(8, {person_number(u"Accessibility\\ToggleKeys", u"Flags", 62)});  // SPI_GETTOGGLEKEYS
    case 0x36:  // SPI_GETMOUSEKEYS: flags, the highest speed and the time until then
        return fill(28, {person_number(kMouse, u"Flags", 62), person_number(kMouse, u"MaximumSpeed", 80), person_number(kMouse, u"TimeToMaximumSpeed", 3000)});
    case 0x3a: return fill(8, {person_number(u"Accessibility\\StickyKeys", u"Flags", 510)});  // SPI_GETSTICKYKEYS
    case 0x3c: return fill(12, {person_number(u"Accessibility\\TimeOut", u"Flags", 2), person_number(u"Accessibility\\TimeOut", u"TimeToWait", 300000)});  // SPI_GETACCESSTIMEOUT
    case 0x40:  // SPI_GETSOUNDSENTRY: flags, three numbers each for text and for graphics, and what flashes
        return fill(56, {person_number(u"Accessibility\\SoundSentry", u"Flags", 2), 0, 0, 0, 0, 0, 0, person_number(u"Accessibility\\SoundSentry", u"WindowsEffect", 1)});
    case 0x48: return fill(8, {person_number(u"Desktop\\WindowMetrics", u"MinAnimate", 1)});  // SPI_GETANIMATION
    case 0x74: return fill(12, {person_number(u"Accessibility\\AudioDescription", u"On", 0), 0});  // SPI_GETAUDIODESCRIPTION
    }
    return false;
}

// NtUserSystemParametersInfo(action, uiParam, pvParam, fWinIni)

// "Transparency effects" in Settings.
bool transparency_effects() {
    std::shared_ptr<RegNode> key;
    constexpr char16_t kPath[] = u"\\REGISTRY\\USER\\S-1-5-21-1385281523-3014575127-2380912836-1000\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\"
                                 u"Themes\\Personalize";
    RegistryLock lock;
    const RegValue* v = nt_success(reg_open(kPath, false, key)) && key ? reg_value(*key, u"EnableTransparency") : nullptr;
    return !v || v->data.size() < 4 || v->data[0] || v->data[1] || v->data[2] || v->data[3];
}

// How long the mouse rests on a window before that is told, for a program that does not say how long.
u32 mouse_hover_time() { return person_number(u"Mouse", u"MouseHoverTime", 400); }

// The switches of the user interface from SPI_GETACTIVEWINDOWTRACKING (0x1000) on are the bits of one value in the registry. Without it they are as
// Windows has them for a new person (DefaultValue below HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\VisualEffects): menus, lists,
// tooltips and what is in windows move and fade, and shadows are drawn, but not the one of the mouse pointer.
static bool preference(u32 bit) {
    u8 mask[8] = {0x9e, 0x1e, 0x07, 0x80, 0x12};
    std::shared_ptr<RegNode> key;
    RegistryLock lock;
    const RegValue* v = nt_success(reg_open(kDesktopKey, false, key)) && key ? reg_value(*key, u"UserPreferencesMask") : nullptr;
    if (v) std::memcpy(mask, v->data.data(), std::min(v->data.size(), sizeof mask));
    return bit / 8 < sizeof mask && mask[bit / 8] >> (bit % 8) & 1;
}

// The settings that are one number: where the person's registry has it, if it does, and what it is without that. The last ones (from
// SPI_GETMOUSEDOCKTHRESHOLD on, without a name) are what Windows 11 says at 96 DPI.
struct Setting {
    u32 action;
    const char16_t* key;
    const char16_t* name;
    u32 without;
    bool yes_or_no = false;
};
constexpr Setting kSettings[] = {
    {0x01, u"Sound", u"Beep", 1, true},                        // SPI_GETBEEP
    {0x05, nullptr, nullptr, 1},                               // SPI_GETBORDER
    {0x0a, u"Keyboard", u"KeyboardSpeed", 31},                 // SPI_GETKEYBOARDSPEED
    {0x0e, u"Desktop", u"ScreenSaveTimeOut", 0},               // SPI_GETSCREENSAVETIMEOUT
    {0x10, nullptr, nullptr, 0},                               // SPI_GETSCREENSAVEACTIVE: there is no screen saver
    {0x16, u"Keyboard", u"KeyboardDelay", 1},                  // SPI_GETKEYBOARDDELAY
    {0x19, u"Desktop\\WindowMetrics", u"IconTitleWrap", 1, true},  // SPI_GETICONTITLEWRAP
    {0x1b, nullptr, nullptr, 0},                               // SPI_GETMENUDROPALIGNMENT
    {0x23, nullptr, nullptr, 1},                               // SPI_GETFASTTASKSWITCH
    {0x26, u"Desktop", u"DragFullWindows", 1, true},           // SPI_GETDRAGFULLWINDOWS
    {0x38, u"Accessibility\\ShowSounds", u"On", 0, true},      // SPI_GETSHOWSOUNDS
    {0x44, u"Accessibility\\Keyboard Preference", u"On", 0, true},  // SPI_GETKEYBOARDPREF
    {0x46, u"Accessibility\\Blind Access", u"On", 0, true},    // SPI_GETSCREENREADER
    {0x4a, u"Desktop", u"FontSmoothing", 1, true},             // SPI_GETFONTSMOOTHING
    {0x4f, nullptr, nullptr, 0},                               // SPI_GETLOWPOWERTIMEOUT
    {0x50, nullptr, nullptr, 0},                               // SPI_GETPOWEROFFTIMEOUT
    {0x53, nullptr, nullptr, 0},                               // SPI_GETLOWPOWERACTIVE
    {0x54, nullptr, nullptr, 0},                               // SPI_GETPOWEROFFACTIVE
    {0x5e, u"Mouse", u"MouseTrails", 0},                       // SPI_GETMOUSETRAILS
    {0x5f, u"Mouse", u"SnapToDefaultButton", 0, true},         // SPI_GETSNAPTODEFBUTTON
    {0x62, u"Mouse", u"MouseHoverWidth", 4},                   // SPI_GETMOUSEHOVERWIDTH
    {0x64, u"Mouse", u"MouseHoverHeight", 4},                  // SPI_GETMOUSEHOVERHEIGHT
    {0x66, u"Mouse", u"MouseHoverTime", 400},                  // SPI_GETMOUSEHOVERTIME
    {0x68, u"Desktop", u"WheelScrollLines", 3},                // SPI_GETWHEELSCROLLLINES
    {0x6a, u"Desktop", u"MenuShowDelay", 400},                 // SPI_GETMENUSHOWDELAY
    {0x6c, u"Desktop", u"WheelScrollChars", 3},                // SPI_GETWHEELSCROLLCHARS
    {0x6e, nullptr, nullptr, 1},                               // SPI_GETSHOWIMEUI
    {0x70, u"Mouse", u"MouseSensitivity", 10},                 // SPI_GETMOUSESPEED
    {0x72, nullptr, nullptr, 0},                               // SPI_GETSCREENSAVERRUNNING
    {0x76, u"Desktop", u"ScreenSaverIsSecure", 0, true},       // SPI_GETSCREENSAVESECURE
    {0x78, u"Desktop", u"HungAppTimeout", 5000},               // SPI_GETHUNGAPPTIMEOUT
    {0x7a, u"Desktop", u"WaitToKillAppTimeout", 5000},         // SPI_GETWAITTOKILLTIMEOUT
    {0x7c, nullptr, nullptr, 5000},                            // SPI_GETWAITTOKILLSERVICETIMEOUT
    {0x82, u"Desktop", u"WindowArrangementActive", 1, true},   // SPI_GETWINARRANGING
    {0x8c, u"Desktop", u"DragFromMaximize", 1, true},          // SPI_GETDRAGFROMMAXIMIZE
    {0x8e, u"Desktop", u"SnapSizing", 1, true},                // SPI_GETSNAPSIZING
    {0x90, u"Desktop", u"DockMoving", 1, true},                // SPI_GETDOCKMOVING
    {0x9e, nullptr, nullptr, 0},                               // SPI_GETLOGICALDPIOVERRIDE
    {0x2000, u"Desktop", u"ForegroundLockTimeout", 200000},    // SPI_GETFOREGROUNDLOCKTIMEOUT
    {0x2002, u"Desktop", u"ActiveWndTrkTimeout", 0},           // SPI_GETACTIVEWNDTRKTIMEOUT
    {0x2004, u"Desktop", u"ForegroundFlashCount", 7},          // SPI_GETFOREGROUNDFLASHCOUNT
    {0x2006, u"Desktop", u"CaretWidth", 1},                    // SPI_GETCARETWIDTH
    {0x2008, u"Desktop", u"ClickLockTime", 1200},              // SPI_GETMOUSECLICKLOCKTIME
    {0x200a, u"Desktop", u"FontSmoothingType", 2},             // SPI_GETFONTSMOOTHINGTYPE
    {0x200c, nullptr, nullptr, 1200},                          // SPI_GETFONTSMOOTHINGCONTRAST
    {0x200e, u"Desktop", u"FocusBorderWidth", 1},              // SPI_GETFOCUSBORDERWIDTH
    {0x2010, u"Desktop", u"FocusBorderHeight", 1},             // SPI_GETFOCUSBORDERHEIGHT
    {0x2012, u"Desktop", u"FontSmoothingOrientation", 1},      // SPI_GETFONTSMOOTHINGORIENTATION
    {0x2014, nullptr, nullptr, 0},                             // SPI_GETMINIMUMHITRADIUS
    {0x2016, u"Accessibility", u"MessageDuration", 5},         // SPI_GETMESSAGEDURATION
    {0x201c, u"Desktop", u"MouseWheelRouting", 2},             // SPI_GETMOUSEWHEELROUTING
    {0x2022, u"Desktop", u"CaretTimeout", 5000},               // SPI_GETCARETTIMEOUT
    {0x2024, nullptr, nullptr, 0},                             // SPI_GETHANDEDNESS
    {0x7e, nullptr, nullptr, 64},                              // SPI_GETMOUSEDOCKTHRESHOLD
    {0x80, nullptr, nullptr, 72},                              // SPI_GETPENDOCKTHRESHOLD
    {0x84, nullptr, nullptr, 138},                             // SPI_GETMOUSEDRAGOUTTHRESHOLD
    {0x86, nullptr, nullptr, 144},                             // SPI_GETPENDRAGOUTTHRESHOLD
    {0x88, nullptr, nullptr, 64},                              // SPI_GETMOUSESIDEMOVETHRESHOLD
    {0x8a, nullptr, nullptr, 144},                             // SPI_GETPENSIDEMOVETHRESHOLD
    {0xa0, nullptr, nullptr, 6},                               // SPI_GETMOUSECORNERCLIPLENGTH
    {0x2018, nullptr, nullptr, 1},                             // SPI_GETCONTACTVISUALIZATION
    {0x201a, nullptr, nullptr, 31},                            // SPI_GETGESTUREVISUALIZATION
    {0x201e, nullptr, nullptr, 35},                            // SPI_GETPENVISUALIZATION
    {0x2020, nullptr, nullptr, 3},                             // SPI_GETPENARBITRATIONTYPE
};

// The settings that are a structure which begins with its size, and how large that is for a 64-bit program. The system takes no other size
// there; uiParam is 0 or the size, and for SPI_GETANIMATION it has to be the size. The rest is numbers, in the order of the structure.
static bool structure(u32 action, u32 ui, u64 pv) {
    auto fill = [&](u32 size, std::initializer_list<u32> numbers) {
        if (!pv || *gp<u32>(pv) != size || (ui != size && (ui || action == 0x48))) return false;
        std::memset(gp<void>(pv + 4), 0, size - 4);
        u64 at = pv;
        for (u32 n : numbers) *gp<u32>(at += 4) = n;
        return true;
    };
    constexpr char16_t kKeys[] = u"Accessibility\\Keyboard Response", kMouse[] = u"Accessibility\\MouseKeys";
    switch (action) {
    case 0x32:  // SPI_GETFILTERKEYS: flags, and how long to wait, until it repeats, between that, and after a key
        return fill(24, {person_number(kKeys, u"Flags", 126), person_number(kKeys, u"DelayBeforeAcceptance", 1000), person_number(kKeys, u"AutoRepeatDelay", 1000),
                         person_number(kKeys, u"AutoRepeatRate", 500), person_number(kKeys, u"BounceTime", 0)});
    case 0x34: return fill(8, {person_number(u"Accessibility\\ToggleKeys", u"Flags", 62)});  // SPI_GETTOGGLEKEYS
    case 0x36:  // SPI_GETMOUSEKEYS: flags, the highest speed and the time until then
        return fill(28, {person_number(kMouse, u"Flags", 62), person_number(kMouse, u"MaximumSpeed", 80), person_number(kMouse, u"TimeToMaximumSpeed", 3000)});
    case 0x3a: return fill(8, {person_number(u"Accessibility\\StickyKeys", u"Flags", 510)});  // SPI_GETSTICKYKEYS
    case 0x3c: return fill(12, {person_number(u"Accessibility\\TimeOut", u"Flags", 2), person_number(u"Accessibility\\TimeOut", u"TimeToWait", 300000)});  // SPI_GETACCESSTIMEOUT
    case 0x40:  // SPI_GETSOUNDSENTRY: flags, three numbers each for text and for graphics, and what flashes
        return fill(56, {person_number(u"Accessibility\\SoundSentry", u"Flags", 2), 0, 0, 0, 0, 0, 0, person_number(u"Accessibility\\SoundSentry", u"WindowsEffect", 1)});
    case 0x48: return fill(8, {person_number(u"Desktop\\WindowMetrics", u"MinAnimate", 1)});  // SPI_GETANIMATION
    case 0x74: return fill(12, {person_number(u"Accessibility\\AudioDescription", u"On", 0), 0});  // SPI_GETAUDIODESCRIPTION
    }
    return false;
}

// NtUserSystemParametersInfo(action, uiParam, pvParam, fWinIni)
static u64 parameters(Call& c, u32 dpi) {
    u32 action = c.arg32(0), ui = c.arg32(1);
    u64 pv = c.arg(2);
    auto s = [dpi](i32 v) { return at_dpi(v, dpi); };
    switch (action) {
    case 0x29: {  // SPI_GETNONCLIENTMETRICS
        if (!pv) return 0;
        u32 size = *gp<u32>(pv);
        std::vector<u8> m(0x1f8, 0);
        u64 b = reinterpret_cast<u64>(m.data());
        *gp<u32>(b) = size;
        *gp<i32>(b + 0x04) = 1;   // iBorderWidth
        *gp<i32>(b + 0x08) = s(17);  // iScrollWidth
        *gp<i32>(b + 0x0c) = s(17);
        *gp<i32>(b + 0x10) = s(36);  // iCaptionWidth
        *gp<i32>(b + 0x14) = s(22);
        logfont(b + 0x18, -s(12), 400);
        *gp<i32>(b + 0x74) = s(22);
        *gp<i32>(b + 0x78) = s(22);
        logfont(b + 0x7c, -s(12), 400);
        *gp<i32>(b + 0xd8) = s(19);
        *gp<i32>(b + 0xdc) = s(19);
        logfont(b + 0xe0, -s(12), 400);
        logfont(b + 0x13c, -s(12), 400);
        logfont(b + 0x198, -s(12), 400);
        *gp<i32>(b + 0x1f4) = s(4);
        std::memcpy(gp<void>(pv), m.data(), std::min<u32>(size ? size : 0x1f8, 0x1f8));
        return 1;
    }
    case 0x1f:  // SPI_GETICONTITLELOGFONT
        if (pv) logfont(pv, -s(12), 400);
        return 1;
    case 0x2d:  // SPI_GETICONMETRICS: cbSize, horizontal and vertical spacing, wrap, LOGFONT
        if (!pv || *gp<u32>(pv) < 0x6c) return 0;
        *gp<i32>(pv + 0x04) = s(75);
        *gp<i32>(pv + 0x08) = s(75);
        *gp<i32>(pv + 0x0c) = 1;
        logfont(pv + 0x10, -s(12), 400);
        return 1;
    case 0x42:  // SPI_GETHIGHCONTRAST: cbSize, flags, default scheme
        if (!pv) return 0;
        *gp<u32>(pv + 0x04) = person_number(u"Accessibility\\HighContrast", u"Flags", 0x7e);  // available, but not on
        *gp<u64>(pv + 0x08) = 0;
        return 1;
    case 0x30: {  // SPI_GETWORKAREA
        if (pv) *gp<Rect>(pv) = work_area();
        return 1;
    }
    case 0x2f: {  // SPI_SETWORKAREA: without a rectangle, all of the screen
        Rect all{0, 0, screen_w(), screen_h()};
        Rect r = pv ? intersect(*gp<Rect>(pv), all) : all;
        if (r.empty()) return 0;
        work_area() = r;
        if (c.arg32(3) & 2)  // SPIF_SENDCHANGE
            for (Window* w = desktop()->first_child(); w; w = w->next()) {
                if (w->server_proc) continue;
                if (w->style() & WS_MAXIMIZE) fit_later(w);
                send_notify(w, 0x1A /*WM_SETTINGCHANGE*/, action, 0);
            }
        return 1;
    }
    case 0x14: {  // SPI_SETDESKWALLPAPER: a UNICODE_STRING; none or an empty one is no picture. Our shell paints it (shell/wallpaper.cpp).
        std::shared_ptr<RegNode> key;
        if (!nt_success(reg_open(kDesktopKey, false, key)) || !key) return 0;
        std::u16string file = pv ? read_ustr(pv) : u"";
        file.push_back(0);
        reg_set_value(*key, u"WallPaper", reg::REG_SZ, reinterpret_cast<const u8*>(file.data()), file.size() * 2);
        for (Window* w = desktop()->first_child(); w; w = w->next())
            if (!w->server_proc) send_notify(w, 0x1A /*WM_SETTINGCHANGE*/, action, 0);
        return 1;
    }
    case 0x57:  // SPI_SETCURSORS: read again what the person has set
        reload_system_cursors();
        if (c.arg32(3) & 2)  // SPIF_SENDCHANGE
            for (Window* w = desktop()->first_child(); w; w = w->next())
                if (!w->server_proc) send_notify(w, 0x1A /*WM_SETTINGCHANGE*/, action, 0);
        return 1;
    case 0x73: {  // SPI_GETDESKWALLPAPER: into a buffer of ui characters
        std::shared_ptr<RegNode> key;
        if (!pv || !ui) return 0;
        const RegValue* v = nt_success(reg_open(kDesktopKey, false, key)) && key ? reg_value(*key, u"WallPaper") : nullptr;
        const u64 n = v ? std::min<u64>(v->data.size() / 2, ui - 1) : 0;
        if (n) std::memcpy(gp<void>(pv), v->data.data(), n * 2);
        gp<char16_t>(pv)[n] = 0;
        return 1;
    }
    case 0x0d: case 0x18:  // SPI_ICONHORIZONTALSPACING, SPI_ICONVERTICALSPACING
        if (pv) *gp<i32>(pv) = s(75);
        return 1;
    case 0x69:    // SPI_SETWHEELSCROLLLINES
    case 0x6d: {  // SPI_SETWHEELSCROLLCHARS
        std::shared_ptr<RegNode> key;
        if (!nt_success(reg_open(kDesktopKey, false, key)) || !key) return 0;
        std::u16string text;
        for (char d : std::to_string(static_cast<i32>(ui))) text += static_cast<char16_t>(d);  // -1: a page
        text.push_back(0);
        reg_set_value(*key, action == 0x69 ? u"WheelScrollLines" : u"WheelScrollChars", reg::REG_SZ, reinterpret_cast<const u8*>(text.data()), text.size() * 2);
        if (c.arg32(3) & 2)  // SPIF_SENDCHANGE
            for (Window* w = desktop()->first_child(); w; w = w->next())
                if (!w->server_proc) send_notify(w, 0x1A /*WM_SETTINGCHANGE*/, action, 0);
        return 1;
    }
    case 0x03:  // SPI_GETMOUSE
        if (pv) {
            gp<u32>(pv)[0] = person_number(u"Mouse", u"MouseThreshold1", 6);
            gp<u32>(pv)[1] = person_number(u"Mouse", u"MouseThreshold2", 10);
            gp<u32>(pv)[2] = person_number(u"Mouse", u"MouseSpeed", 1);
        }
        return 1;
    case 0x59:  // SPI_GETDEFAULTINPUTLANG
        if (pv) *gp<u64>(pv) = layout_handle_of(layout_default());
        return 1;
    case 0x2b:  // SPI_GETMINIMIZEDMETRICS: cbSize, width, horizontal and vertical gap, how they are arranged
        if (!pv || *gp<u32>(pv) != 20) return 0;
        gp<i32>(pv)[1] = s(77);
        gp<i32>(pv)[2] = gp<i32>(pv)[3] = 0;
        gp<i32>(pv)[4] = 8;  // ARW_HIDE
        return 1;
    case 0x32: case 0x34: case 0x36: case 0x3a: case 0x3c: case 0x40: case 0x48: case 0x74: return structure(action, ui, pv);
    case 0x9c:  // SPI_GETTOUCHPREDICTIONPARAMETERS: cbSize, latency, sample time, whether the hardware has times
        if (!pv || ui != 16) {  // the size in the structure does not matter
            set_last_error(c, 87);
            return 0;
        }
        gp<u32>(pv)[1] = gp<u32>(pv)[2] = 8;
        gp<u32>(pv)[3] = 1;
        return 1;
    case 0xa2:  // SPI_GETMENURECT
        if (pv) *gp<Rect>(pv) = Rect{0, 0, screen_w(), screen_h()};
        return 1;
    case 0x12:  // SPI_GETGRIDGRANULARITY
        if (pv) *gp<u32>(pv) = 0;
        set_last_error(c, 1439);  // ERROR_INVALID_SPI_VALUE
        return 0;
    case 0x3e:  // SPI_GETSERIALKEYS
    case 0x5c:  // SPI_GETWINDOWSEXTENSION
        set_last_error(c, 87);
        return 0;
    default:
        break;
    }
    for (const Setting& k : kSettings) {
        if (k.action != action) continue;
        const u32 v = k.key ? person_number(k.key, k.name, k.without) : k.without;
        if (pv) *gp<u32>(pv) = k.yes_or_no ? v != 0 : v;
        return 1;
    }
    if (action >= 0x3000) {
        set_last_error(c, 87);
        return 0;
    }
    if (action >= 0x1000 && action < 0x2000 && !(action & 1)) {
        if (pv) *gp<u32>(pv) = preference((action - 0x1000) / 2);
        return 1;
    }
    // Setters are accepted and not kept.
    return 1;
}

NTSYS(NtUserSystemParametersInfo) { return parameters(c, system_dpi()); }

// NtUserSystemParametersInfoForDpi(action, uiParam, pvParam, fWinIni, dpi)
NTSYS(NtUserSystemParametersInfoForDpi) {
    const u32 dpi = c.arg32(4);
    return parameters(c, dpi >= 48 && dpi <= 960 ? dpi : system_dpi());
}

}  // namespace pn::win32k
