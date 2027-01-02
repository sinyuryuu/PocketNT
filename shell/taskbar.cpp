// The taskbar: Start, the task switcher, the app's menu, a button for each window, the notification area, and the
// clock. It also has the shell's keys.
#include "taskbar.hpp"
#include "files.hpp"
#include "programs.hpp"
#include "start.hpp"
#include "status.hpp"
#include "switcher.hpp"
#include "texts.hpp"
#include "tray.hpp"
#include "wallpaper.hpp"

#include <objbase.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

using ui::px;

namespace taskbar {

static constexpr UINT_PTR kClock = 1, kPreviewHide = 2;

struct Button {
    HWND window;
    bool alert;  // it wants to be looked at
    std::wstring exe;
    ULONG_PTR anchor = 0;
};
static HWND g_window, g_desktop, g_active, g_tip, g_preview, g_settings;
static std::vector<Button> g_buttons;
struct PutAway {
    HWND window;
    bool gone;  // seen minimized since: a program that hangs does it later, or never
};
static std::vector<PutAway> g_put_away;  // by Show desktop, to come back
static HANDLE g_ready;
static UINT g_shell_hook;
static int g_edge;  // left free at both sides

struct PinnedApp {
    std::wstring path;    // .lnk or .exe saved in registry
    std::wstring target;  // resolved .exe target (for matching running windows)
    std::wstring name;    // tooltip / menu label
    HICON icon = nullptr;
};
static std::vector<PinnedApp> g_pinned;
static std::vector<PutAway> g_peeked;  // for as long as the pointer is in the corner
static HWND g_peek_active;

// Taskbar hover thumbnail preview card (Windows 11 style, supports grouped pinned windows).
struct PreviewItem {
    HWND window = nullptr;
    Canvas *pic = nullptr;
};
static std::vector<PreviewItem> g_preview_items;
static bool g_preview_shown, g_preview_over;
static int g_preview_close_hot = -1, g_preview_card_hot = -1;
static int g_preview_anchor_x;

// What is where, from the left; the last ones from the right.
enum class Part { None, Start, Search, Tasks, Menu, App, Overflow, Tray, Status, Lang, Clock, Desktop };
struct Place {
    Part part = Part::None;
    int index = 0;
    bool operator==(const Place &o) const { return part == o.part && index == o.index; }
};
static Place g_hover, g_rdown;

static RECT bar() {
    RECT r;
    GetClientRect(g_window, &r);
    return r;
}

// Taskbar configuration persisted in Windows' standard registry values.
static constexpr wchar_t kAdvanced[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
static constexpr wchar_t kSearchKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Search";
static constexpr wchar_t kAlign[] = L"TaskbarAl", kSmall[] = L"TaskbarSmallIcons", kNoPeek[] = L"DisablePreviewDesktop";
static constexpr wchar_t kGlom[] = L"TaskbarGlomLevel", kSearchMode[] = L"SearchboxTaskbarMode";
static constexpr wchar_t kTaskbarPins[] = L"TaskbarPinned", kStartOnBar[] = L"StartMenuOnTaskbar";
enum class Combine { Always = 0, WhenFull = 1, Never = 2 };
static bool g_middle, g_small, g_peek_enabled, g_search_box = false, g_start_on_bar;
static Combine g_combine = Combine::WhenFull;

bool in_the_middle() { return g_middle; }
bool start_on_bar() { return g_start_on_bar; }

static void read_align() {
    DWORD v = 0, size = sizeof v;
    g_middle = !RegGetValueW(HKEY_CURRENT_USER, kAdvanced, kAlign, RRF_RT_REG_DWORD, nullptr, &v, &size) && v == 1;
    v = 0, size = sizeof v;
    g_start_on_bar = !RegGetValueW(HKEY_CURRENT_USER, ui::kKey, kStartOnBar, RRF_RT_REG_DWORD, nullptr, &v, &size) && v == 1;
    v = 0;
    size = sizeof v;
    g_small = !RegGetValueW(HKEY_CURRENT_USER, kAdvanced, kSmall, RRF_RT_REG_DWORD, nullptr, &v, &size) && v == 1;
    v = 0;
    size = sizeof v;
    g_peek_enabled = !RegGetValueW(HKEY_CURRENT_USER, kAdvanced, kNoPeek, RRF_RT_REG_DWORD, nullptr, &v, &size) && v == 0;  // off unless told otherwise, as on Windows 11
    v = 1;
    size = sizeof v;
    if (!RegGetValueW(HKEY_CURRENT_USER, kAdvanced, kGlom, RRF_RT_REG_DWORD, nullptr, &v, &size) && v <= 2)
        g_combine = static_cast<Combine>(v);
    else
        g_combine = Combine::WhenFull;
    v = 0;
    size = sizeof v;
    g_search_box = !RegGetValueW(HKEY_CURRENT_USER, kSearchKey, kSearchMode, RRF_RT_REG_DWORD, nullptr, &v, &size) && v >= 1;
}

static std::wstring norm_path(const std::wstring &s) {
    std::wstring out = s;
    if (out.rfind(L"\\\\?\\", 0) == 0) out.erase(0, 4);
    for (wchar_t &ch : out)
        if (ch == L'/') ch = L'\\';
    return out;
}

static bool same_path(const std::wstring &a, const std::wstring &b) {
    if (a.empty() || b.empty()) return false;
    std::wstring na = norm_path(a), nb = norm_path(b);
    if (lstrcmpiW(na.c_str(), nb.c_str()) == 0) return true;
    // Treat System32 and SysWOW64 copies of the same Windows executable as the same app.
    auto sys_stem = [](const std::wstring &p) -> const wchar_t * {
        static const wchar_t *kDirs[] = {L"\\Windows\\System32\\", L"\\Windows\\SysWOW64\\"};
        for (const wchar_t *d : kDirs) {
            if (p.size() > 2 && p[1] == L':' && lstrlenW(d) < static_cast<int>(p.size() - 2) &&
                CompareStringOrdinal(p.c_str() + 2, lstrlenW(d), d, lstrlenW(d), TRUE) == CSTR_EQUAL)
                return p.c_str() + 2 + lstrlenW(d);
        }
        return nullptr;
    };
    const wchar_t *sa = sys_stem(na), *sb = sys_stem(nb);
    return sa && sb && lstrcmpiW(sa, sb) == 0;
}

static std::wstring exe_of_window(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid) return L"";
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return L"";
    wchar_t buf[MAX_PATH] = L"";
    DWORD len = MAX_PATH;
    std::wstring out = (QueryFullProcessImageNameW(p, 0, buf, &len) && len > 0) ? std::wstring(buf, len) : L"";
    CloseHandle(p);
    return out;
}

static std::wstring resolve_link_target(const std::wstring &path) {
    if (path.size() < 4 || lstrcmpiW(path.c_str() + path.size() - 4, L".lnk") != 0) return path;
    std::wstring out;
    IShellLinkW *link = nullptr;
    IPersistFile *file = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link)))) {
        wchar_t raw[MAX_PATH] = L"", full[MAX_PATH] = L"";
        if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file))) &&
            SUCCEEDED(file->Load(path.c_str(), STGM_READ)) &&
            link->GetPath(raw, MAX_PATH, nullptr, SLGP_RAWPATH) == S_OK && raw[0]) {
            ExpandEnvironmentStringsW(raw, full, MAX_PATH);
            out = full;
        }
        if (file) file->Release();
        link->Release();
    }
    return out.empty() ? path : out;
}

static HICON icon_of_path(const std::wstring &path) {
    SHFILEINFOW info{};
    auto list = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(path.c_str(), 0, &info, sizeof info, SHGFI_SYSICONINDEX | SHGFI_LARGEICON));
    if (list) {
        if (HICON ic = ImageList_GetIcon(list, info.iIcon, ILD_NORMAL)) return ic;
    }
    HICON small_ic = nullptr;
    if (ExtractIconExW(path.c_str(), 0, nullptr, &small_ic, 1) > 0 && small_ic) return small_ic;
    return CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
}

static std::wstring label_of_path(const std::wstring &path, const std::wstring &target) {
    const wchar_t *fn = PathFindFileNameW(path.c_str());
    std::wstring stem = fn ? fn : path;
    if (size_t dot = stem.rfind(L'.'); dot != std::wstring::npos && dot > 0) stem.resize(dot);
    if (!target.empty() && lstrcmpiW(path.c_str(), target.c_str()) == 0) {
        std::wstring desc = programs::description(target);
        if (!desc.empty()) return desc;
    }
    return stem;
}

static PinnedApp make_pinned(const std::wstring &path, const std::wstring &name_hint = L"", const std::wstring &target_hint = L"") {
    PinnedApp a;
    a.path = path;
    a.target = !target_hint.empty() ? target_hint : resolve_link_target(path);
    a.name = !name_hint.empty() ? name_hint : label_of_path(a.path, a.target);
    a.icon = icon_of_path(a.path);
    return a;
}

static void save_pins() {
    std::wstring all;
    for (const PinnedApp &a : g_pinned) all += a.path + L'\0';
    all += L'\0';
    RegSetKeyValueW(HKEY_CURRENT_USER, ui::kKey, kTaskbarPins, REG_MULTI_SZ, all.data(), static_cast<DWORD>(all.size() * 2));
}

static void load_pins() {
    for (PinnedApp &a : g_pinned)
        if (a.icon) DestroyIcon(a.icon);
    g_pinned.clear();
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, ui::kKey, kTaskbarPins, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size < 4)
        return;
    std::vector<wchar_t> data(size / 2 + 2);
    if (RegGetValueW(HKEY_CURRENT_USER, ui::kKey, kTaskbarPins, RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t *p = data.data(); *p; p += lstrlenW(p) + 1) {
        if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) continue;
        g_pinned.push_back(make_pinned(p));
    }
}

static int find_pin(const std::wstring &path, const std::wstring &target = L"") {
    for (size_t i = 0; i < g_pinned.size(); ++i) {
        if (same_path(g_pinned[i].path, path) || same_path(g_pinned[i].target, path)) return static_cast<int>(i);
        if (!target.empty() && (same_path(g_pinned[i].path, target) || same_path(g_pinned[i].target, target)))
            return static_cast<int>(i);
    }
    return -1;
}

static bool pin_matches(const PinnedApp &pin, const std::wstring &exe) {
    return same_path(exe, pin.target) || same_path(exe, pin.path);
}

static int pin_index_for(const Button &b) {
    if (b.exe.empty()) return -1;
    for (size_t i = 0; i < g_pinned.size(); ++i)
        if (pin_matches(g_pinned[i], b.exe)) return static_cast<int>(i);
    return -1;
}

static std::vector<HWND> running_windows_for(const PinnedApp &pin, bool *has_alert = nullptr) {
    std::vector<HWND> out;
    if (has_alert) *has_alert = false;
    for (const Button &b : g_buttons) {
        if (pin_matches(pin, b.exe)) {
            out.push_back(b.window);
            if (has_alert && b.alert) *has_alert = true;
        }
    }
    return out;
}

bool is_pinned(const std::wstring &path, const std::wstring &target) {
    return find_pin(path, target) >= 0;
}

static void hide_preview();

void toggle_pin(const std::wstring &path, const std::wstring &name, const std::wstring &target) {
    if (path.empty()) return;
    hide_preview();
    int idx = find_pin(path, target);
    if (idx >= 0) {
        if (g_pinned[idx].icon) DestroyIcon(g_pinned[idx].icon);
        g_pinned.erase(g_pinned.begin() + idx);
    } else {
        g_pinned.push_back(make_pinned(path, name, target));
    }
    save_pins();
    changed();
}

// Measured once for a drawing, see measure(): everything on the taskbar asks where it is.
static int g_clock_width;
static wchar_t g_lang[8];  // the input language of the window in front, as the two letters Windows' language indicator shows
static int g_lang_width;

static void measure() {
    wchar_t time[40] = L"", date[40] = L"";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, 40);
    if (!g_small) GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, 40, nullptr);
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ui::font(12));
    auto width = [&](const wchar_t *text) {
        SIZE s{};
        GetTextExtentPoint32W(dc, text, lstrlenW(text), &s);
        return static_cast<int>(s.cx);
    };
    g_clock_width = std::max(px(g_small ? 52 : 64), std::max(width(time), width(date)) + px(16));
    g_lang_width = g_lang[0] ? width(g_lang) + px(16) : 0;
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
}

// Unified taskbar app slot: either a compact pinned icon, an expanded labeled button (for a
// running pinned or unpinned window), or a combined icon-only app group.
struct Slot {
    int pin_index = -1;
    std::vector<HWND> windows;
    bool expanded = false;
    bool alert = false;
    int x = 0, w = 0;
};

struct BarLayout {
    int first = 0, right = 0;
    int button = 0, search_w = 0, pin_w = 0, end = 0, clock = 0, icon = 0, status_w = 0, lang_w = 0, tray = 0, arrow = 0;
    status::Room status = status::Room::Some;
    std::vector<Slot> slots;
};

static BarLayout compute_layout() {
    RECT all = bar();
    BarLayout l{};
    l.button = px(g_small ? 36 : 46);
    l.search_w = g_search_box ? px(g_small ? 132 : 168) : 0;
    l.pin_w = px(g_small ? 34 : 42);
    l.end = px(10);
    if (!g_clock_width) measure();
    l.clock = g_clock_width;
    l.icon = px(g_small ? 26 : 30);
    l.tray = tray::on_bar() * l.icon;
    l.lang_w = g_lang_width;
    // On a phone that is held upright the windows need the room more than the numbers, and where things are shown large there is hardly any.
    const int wide = all.right - 2 * g_edge;
    if (wide >= px(600)) l.status = status::Room::Much;
    const auto left = [&] { return wide - 3 * l.button - l.search_w - l.end - l.clock - status::width(l.status) - l.lang_w - l.tray; };  // for the windows
    if (left() < px(100)) l.search_w = 0;
    if (left() < px(60)) l.status = status::Room::Little;
    if (left() < px(60)) l.button = px(36);
    l.status_w = status::width(l.status);
    all.right -= g_edge;
    l.arrow = tray::count() > tray::on_bar() ? l.icon : 0;
    l.right = all.right - l.end - l.clock - l.status_w - l.lang_w - l.tray - l.arrow - px(4);
    l.first = g_edge;

    const int left_fixed = 3 * l.button + l.search_w;
    const int gap_before_apps = px(4);
    const int avail = std::max(0, l.right - l.first - left_fixed - gap_before_apps);

    // Count idle pins and total running windows to decide Combine::WhenFull.
    int idle_pins = 0, total_running = static_cast<int>(g_buttons.size());
    for (const PinnedApp &pin : g_pinned) {
        if (running_windows_for(pin).empty()) ++idle_pins;
    }
    const bool combined = g_combine == Combine::Always ||
                          (g_combine == Combine::WhenFull && total_running > 0 &&
                           idle_pins * l.pin_w + total_running * px(108) > avail);

    if (!combined) {
        // Expanded mode: closed pins stay compact; running pins expand in-place to full labeled buttons.
        for (int p = 0; p < static_cast<int>(g_pinned.size()); ++p) {
            bool any_alert = false;
            std::vector<HWND> wins = running_windows_for(g_pinned[p], &any_alert);
            if (wins.empty()) {
                l.slots.push_back({p, {}, false, false, 0, 0});
            } else {
                for (HWND rw : wins) {
                    bool al = false;
                    for (const Button &b : g_buttons)
                        if (b.window == rw) al = b.alert;
                    l.slots.push_back({p, {rw}, true, al, 0, 0});
                }
            }
        }
        for (const Button &b : g_buttons) {
            if (pin_index_for(b) >= 0) continue;
            l.slots.push_back({-1, {b.window}, true, b.alert, 0, 0});
        }
        int compact_n = 0, exp_n = 0;
        for (const Slot &s : l.slots)
            if (s.expanded) ++exp_n;
            else ++compact_n;
        const int compact_w = compact_n * l.pin_w;
        const int exp_room = std::max(0, avail - compact_w);
        const int each_exp = exp_n ? std::min(px(172), exp_room / exp_n) : 0;
        for (Slot &s : l.slots) s.w = s.expanded ? each_exp : l.pin_w;
    } else {
        // Combined icon-only mode: every pinned app is 1 icon; unpinned windows group by executable.
        for (int p = 0; p < static_cast<int>(g_pinned.size()); ++p) {
            bool al = false;
            std::vector<HWND> wins = running_windows_for(g_pinned[p], &al);
            l.slots.push_back({p, std::move(wins), false, al, 0, 0});
        }
        for (const Button &b : g_buttons) {
            if (pin_index_for(b) >= 0) continue;
            int found = -1;
            if (!b.exe.empty()) {
                for (size_t i = 0; i < l.slots.size(); ++i) {
                    if (l.slots[i].pin_index >= 0 || l.slots[i].windows.empty()) continue;
                    // Find exe of the group's first window.
                    for (const Button &other : g_buttons) {
                        if (other.window == l.slots[i].windows[0] && same_path(other.exe, b.exe)) {
                            found = static_cast<int>(i);
                            break;
                        }
                    }
                    if (found >= 0) break;
                }
            }
            if (found >= 0) {
                l.slots[found].windows.push_back(b.window);
                l.slots[found].alert |= b.alert;
            } else {
                l.slots.push_back({-1, {b.window}, false, b.alert, 0, 0});
            }
        }
        // Programs that are only pinned are in Start as well: the last of them make room for what runs.
        for (size_t i = l.slots.size(); i-- > 0 && static_cast<int>(l.slots.size()) * px(24) > avail;)
            if (l.slots[i].windows.empty()) l.slots.erase(l.slots.begin() + static_cast<ptrdiff_t>(i));
        const int n = static_cast<int>(l.slots.size());
        const int each = n ? std::min(l.pin_w, avail / n) : l.pin_w;
        for (Slot &s : l.slots) s.w = each;
    }

    int apps_w = 0;
    for (const Slot &s : l.slots) apps_w += s.w;
    if (g_middle) {
        const int wide = left_fixed + (l.slots.empty() ? 0 : gap_before_apps + apps_w);
        l.first = std::max(l.first, std::min<int>((all.right + g_edge - wide) / 2, l.right - wide));
    }
    int cur_x = l.first + left_fixed + gap_before_apps;
    for (Slot &s : l.slots) {
        s.x = cur_x;
        cur_x += s.w;
    }
    return l;
}

// The window whose input language the indicator shows: the program in front, or the one that was until the shell took the front.
static HWND front_window() {
    HWND front = GetForegroundWindow();
    if (front && front != g_desktop && GetWindowThreadProcessId(front, nullptr) != GetCurrentThreadId()) return front;
    return g_active && IsWindow(g_active) ? g_active : nullptr;
}

static void read_language() {
    HWND front = front_window();
    const DWORD tid = front ? GetWindowThreadProcessId(front, nullptr) : 0;
    const LANGID lang = static_cast<LANGID>(LOWORD(GetKeyboardLayout(tid)));
    wchar_t code[16] = L"";
    // As on Windows it is there only where there is something to choose. The room on a phone's taskbar is small.
    if (GetKeyboardLayoutList(0, nullptr) > 1) GetLocaleInfoW(MAKELCID(lang, SORT_DEFAULT), LOCALE_SISO639LANGNAME, code, 16);
    CharUpperW(code);
    lstrcpynW(g_lang, code, 8);
}

static RECT rect_of(const BarLayout &l, Place p) {
    const RECT all = bar();
    const int right_edge = all.right - g_edge;
    const int after_start = l.first + l.button;
    const int after_search = after_start + l.search_w;
    switch (p.part) {
        case Part::Start: return {l.first, 0, after_start, all.bottom};
        case Part::Search: return l.search_w ? RECT{after_start, 0, after_search, all.bottom} : RECT{};
        case Part::Tasks: return {after_search, 0, after_search + l.button, all.bottom};
        case Part::Menu: return {after_search + l.button, 0, after_search + 2 * l.button, all.bottom};
        case Part::App:
            if (p.index >= 0 && p.index < static_cast<int>(l.slots.size()))
                return {l.slots[p.index].x, 0, l.slots[p.index].x + l.slots[p.index].w, all.bottom};
            return {};
        case Part::Desktop: return {right_edge - l.end, 0, right_edge, all.bottom};
        case Part::Clock: return {right_edge - l.end - l.clock, 0, right_edge - l.end, all.bottom};
        case Part::Status: return {right_edge - l.end - l.clock - l.status_w, 0, right_edge - l.end - l.clock, all.bottom};
        case Part::Lang: return {right_edge - l.end - l.clock - l.status_w - l.lang_w, 0, right_edge - l.end - l.clock - l.status_w, all.bottom};
        case Part::Overflow: return {right_edge - l.end - l.clock - l.status_w - l.lang_w - l.tray - l.arrow, 0, right_edge - l.end - l.clock - l.status_w - l.lang_w - l.tray, all.bottom};
        case Part::Tray: {
            int x = right_edge - l.end - l.clock - l.status_w - l.lang_w - l.tray + p.index * l.icon;
            return {x, 0, x + l.icon, all.bottom};
        }
        default: return {};
    }
}

static RECT rect_of(Place p) { return rect_of(compute_layout(), p); }

static Place place_at(int x) {
    x = std::clamp<int>(x, g_edge, std::max<int>(g_edge, bar().right - g_edge - 1));  // the very corners count too
    const BarLayout l = compute_layout();
    auto in = [&](Place p) {
        RECT r = rect_of(l, p);
        return x >= r.left && x < r.right;
    };
    for (Part p : {Part::Start, Part::Search, Part::Tasks, Part::Menu, Part::Desktop, Part::Clock, Part::Lang, Part::Status, Part::Overflow})
        if (in({p})) return {p};
    for (int i = 0; i < tray::on_bar(); i++)
        if (in({Part::Tray, i})) return {Part::Tray, i};
    for (int i = 0; i < static_cast<int>(l.slots.size()); i++)
        if (x >= l.slots[i].x && x < l.slots[i].x + l.slots[i].w) return {Part::App, i};
    return {};
}

static RECT on_screen(Place p) {
    RECT r = rect_of(p);
    if (Canvas::from_right) r = {bar().right - r.right, r.top, bar().right - r.left, r.bottom};
    MapWindowPoints(g_window, nullptr, reinterpret_cast<POINT *>(&r), 2);
    return r;
}

int arrow() {
    const RECT r = rect_of({Part::Overflow});
    return (r.left + r.right) / 2;
}

RECT tray_rect(int i) { return on_screen(i < tray::on_bar() ? Place{Part::Tray, i} : Place{Part::Overflow}); }

void changed() { InvalidateRect(g_window, nullptr, FALSE); }

static void refresh();

void refresh_now() {
    refresh();
    changed();
}

bool on_taskbar(HWND w) {
    if (!IsWindowVisible(w) || w == g_window || w == g_desktop) return false;
    LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (ex & WS_EX_APPWINDOW) return !switcher::away(w);
    return !(ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) && !GetWindow(w, GW_OWNER) && GetWindowTextLengthW(w) > 0 && !switcher::away(w);
}

// A window that covers the whole screen, as a video or a game does, has it to itself.
static bool whole_screen(HWND w) {
    if (!w || w == g_desktop || !IsWindowVisible(w) || GetWindowThreadProcessId(w, nullptr) == GetCurrentThreadId()) return false;
    RECT r;
    GetWindowRect(w, &r);
    return r.left <= 0 && r.top <= 0 && r.right >= GetSystemMetrics(SM_CXSCREEN) && r.bottom >= GetSystemMetrics(SM_CYSCREEN);
}

static void place();
static void close_popup();

// Another shell with a taskbar of its own hides this one, as it does with Explorer's. It stays hidden then: showing it again
// and again would have the two flicker. It comes back when who hid it (the kernel leaves its number) and those with a window on top,
// who may go on with its work, are gone.
static bool g_away;                    // hidden by ourselves
static std::vector<HANDLE> g_hiders;  // processes

static bool hidden_by_others() {
    static ULONGLONG since;  // when nobody was seen; one that starts gets a little time for its window
    if (g_away) return false;
    if (IsWindowVisible(g_window)) {
        since = 0;
        for (HANDLE h : g_hiders) CloseHandle(h);
        g_hiders.clear();
        const RECT work = ui::work_area();
        if (work.top || work.bottom < GetSystemMetrics(SM_CYSCREEN)) return false;
        place();  // who hid it has given back the whole screen
        return true;
    }
    if (g_hiders.empty()) {
        std::vector<DWORD> ids;
        EnumWindows([](HWND w, LPARAM p) -> BOOL {
            auto &ids = *reinterpret_cast<std::vector<DWORD> *>(p);
            DWORD id = 0;
            GetWindowThreadProcessId(w, &id);
            if (IsWindowVisible(w) && (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) && id != GetCurrentProcessId() && std::find(ids.begin(), ids.end(), id) == ids.end())
                ids.push_back(id);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ids));
        ids.push_back(static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(GetPropW(g_window, L"PocketNT.HiddenBy"))));
        for (DWORD id : ids)
            if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, id)) g_hiders.push_back(h);
    }
    if (std::any_of(g_hiders.begin(), g_hiders.end(), [](HANDLE h) { return WaitForSingleObject(h, 0) == WAIT_TIMEOUT; })) return true;
    for (HANDLE h : g_hiders) CloseHandle(h);
    g_hiders.clear();
    if (!since) since = GetTickCount64();
    if (GetTickCount64() - since < 3000) return true;
    place();
    return false;
}

// Brings the list up to date; windows keep their places and new ones go last.
static void refresh() {
    switcher::tidy();
    switcher::follow(GetForegroundWindow());  // a program may have brought its window to the front
    std::vector<HWND> now;
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        if (on_taskbar(w)) reinterpret_cast<std::vector<HWND> *>(p)->push_back(w);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&now));
    std::erase_if(g_buttons, [&](const Button &b) { return std::find(now.begin(), now.end(), b.window) == now.end(); });
    for (size_t i = now.size(); i-- > 0;)
        if (std::none_of(g_buttons.begin(), g_buttons.end(), [&](const Button &b) { return b.window == now[i]; }))
            g_buttons.push_back({now[i], false, exe_of_window(now[i]), 0});
    for (auto *list : {&g_put_away, &g_peeked})
        for (PutAway &p : *list) p.gone |= IsIconic(p.window) != 0;
    HWND front = GetForegroundWindow();
    // The window in front stays marked under the shell's own popups.
    DWORD process = 0;
    GetWindowThreadProcessId(front, &process);
    if (HWND top = front ? GetAncestor(front, GA_ROOTOWNER) : nullptr; top && on_taskbar(top)) g_active = top;
    else if (process != GetCurrentProcessId() || front == g_desktop) g_active = nullptr;
    for (Button &b : g_buttons)
        if (b.window == g_active) b.alert = false;
    const bool away = whole_screen(front ? GetAncestor(front, GA_ROOT) : nullptr);
    if (!hidden_by_others() && away != g_away) {
        g_away = away;
        ShowWindow(g_window, away ? SW_HIDE : SW_SHOWNOACTIVATE);
    }
}

// The app has a handle at the edge for the same menu as our button. It shows it only while the button cannot be reached: under a
// program with the whole screen, or another taskbar. What is told is where the button is, in thousandths of the screen's width.
static void tell_reach() {
    static int told = -1;
    int at = 0;
    if (IsWindowVisible(g_window)) {
        const RECT r = on_screen({Part::Menu});
        const POINT middle{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        DWORD process = 0;
        if (HWND there = WindowFromPoint(middle)) GetWindowThreadProcessId(there, &process);
        if (process == GetCurrentProcessId()) at = std::max(1, static_cast<int>(middle.x * 1000 / std::max(1, GetSystemMetrics(SM_CXSCREEN))));
    }
    if (at != told && ui::to_android(L"taskbar", std::to_wstring(at).c_str())) told = at;
}

HICON icon_of(HWND w) {
    DWORD_PTR icon = 0;
    static const WPARAM kinds[] = {ICON_SMALL2, ICON_SMALL, ICON_BIG};
    for (WPARAM kind : kinds)
        if (SendMessageTimeoutW(w, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG, 50, &icon) && icon)
            return reinterpret_cast<HICON>(icon);
    if (ULONG_PTR c = GetClassLongPtrW(w, GCLP_HICONSM)) return reinterpret_cast<HICON>(c);
    if (ULONG_PTR c = GetClassLongPtrW(w, GCLP_HICON)) return reinterpret_cast<HICON>(c);
    return LoadIconW(nullptr, IDI_APPLICATION);
}

static void title_of(HWND w, wchar_t (&title)[128]) {
    title[0] = 0;
    InternalGetWindowText(w, title, 128);
}

// Once a second: draws again only if something looks different. Nothing else would let the phone rest.
static void look_again() {
    static std::wstring last;
    static int count;
    static std::vector<HICON> icons;
    refresh();
    wchar_t text[128];
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, text, 128);
    std::wstring now = text;
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, text, 128, nullptr);
    now += text;
    if (count++ % 5 == 0) {  // asks the programs
        icons.clear();
        for (const Button &b : g_buttons) icons.push_back(icon_of(b.window));
    }
    for (const Button &b : g_buttons) {
        title_of(b.window, text);
        now += L'\n';
        now += text;
        wsprintfW(text, L"\t%p %d %d %d", b.window, b.alert, b.window == g_active, IsIconic(b.window));
        now += text;
    }
    for (HICON i : icons) {
        wsprintfW(text, L" %p", i);
        now += text;
    }
    if (now == last) return;
    last = now;
    changed();
}

// ---- drawing ------------------------------------------------------------------------------------

static void draw(HDC to) {
    RECT all = bar();
    if (all.right <= 0) return;
    measure();
    const BarLayout layout = compute_layout();
    Canvas c(all.right, all.bottom);
    c.fill(all, ui::kBar);
    c.fill({0, 0, all.right, 1}, ui::kBorder);
    auto back = [&](const RECT &r, COLORREF color) {
        c.round({r.left + px(2), r.top + px(3), r.right - px(2), r.bottom - px(3)}, px(4), color);
    };
    if (g_hover.part != Part::None && g_hover.part != Part::Desktop && g_hover.part != Part::App && g_hover.part != Part::Search && g_hover.part != Part::Status)
        back(rect_of(layout, g_hover), ui::kHover);

    RECT start = rect_of(layout, {Part::Start});
    if (start::shown()) back(start, ui::kActive);
    int pane = px(g_small ? 7 : 9), gap = px(1), cx = (start.left + start.right) / 2, cy = all.bottom / 2;
    for (int row = 0; row < 2; row++)
        for (int col = 0; col < 2; col++) {
            int x = col ? cx + gap : cx - gap - pane, y = row ? cy + gap : cy - gap - pane;
            c.round({x, y, x + pane, y + pane}, px(1), ui::kAccent);
        }

    if (layout.search_w) {
        RECT sr = rect_of(layout, {Part::Search});
        RECT pill{sr.left + px(4), sr.top + px(g_small ? 4 : 6), sr.right - px(4), sr.bottom - px(g_small ? 4 : 6)};
        const int rad = (pill.bottom - pill.top) / 2;
        c.round(pill, rad, g_hover.part == Part::Search ? ui::kHover : ui::kField);
        c.symbol(0xE721, {pill.left + px(6), pill.top, pill.left + px(28), pill.bottom}, ui::kFaint, g_small ? 11 : 12);
        c.text(ui::word(ui::Word::SearchHint), {pill.left + px(30), pill.top, pill.right - px(10), pill.bottom}, ui::kFaint, ui::font(g_small ? 11 : 12));
    }

    c.symbol(0xE7C4, rect_of(layout, {Part::Tasks}), ui::kText, g_small ? 14 : 16);
    c.symbol(0xE700, rect_of(layout, {Part::Menu}), ui::kText, g_small ? 14 : 16);

    for (int i = 0; i < static_cast<int>(layout.slots.size()); i++) {
        const Slot &s = layout.slots[i];
        RECT r{s.x, 0, s.x + s.w, all.bottom};
        bool active = std::any_of(s.windows.begin(), s.windows.end(), [](HWND rw) { return rw == g_active && !IsIconic(rw); });
        bool hover = g_hover == Place{Part::App, i};
        if (active || hover || s.alert) back(r, s.alert ? ui::kAlert : active ? ui::kActive : ui::kHover);

        // Publish the actual icon centre in desktop pixels, including centred and crowded layouts.
        POINT pt{s.expanded ? r.left + px(10) + px(16) / 2 : (r.left + r.right) / 2, r.bottom / 2};
        if (ClientToScreen(g_window, &pt)) {
            const ULONG_PTR anchor = MAKELONG(pt.x, pt.y);
            for (Button &b : g_buttons)
                if (anchor != b.anchor && std::find(s.windows.begin(), s.windows.end(), b.window) != s.windows.end() &&
                    SetPropW(b.window, L"PocketNT.TaskbarIcon", reinterpret_cast<HANDLE>(anchor)))
                    b.anchor = anchor;
        }

        if (s.expanded && !s.windows.empty()) {
            HWND rw = s.windows[0];
            int side = px(16), x = r.left + px(10);
            HICON ic = icon_of(rw);
            if (!ic && s.pin_index >= 0) ic = g_pinned[s.pin_index].icon;
            c.icon(ic, x, (r.bottom - side) / 2, side);
            wchar_t title[128];
            title_of(rw, title);
            c.text(title, {x + side + px(8), r.top, r.right - px(8), r.bottom - px(1)}, ui::kText, ui::font(12));
            int len = active ? px(18) : px(6), mid = (r.left + r.right) / 2;
            c.round({mid - len / 2, r.bottom - px(6), mid + len / 2, r.bottom - px(3)}, px(1), active ? ui::kAccent : ui::kFaint);
        } else {
            int side = px(g_small ? 16 : 20);
            HICON ic = (s.pin_index >= 0 && g_pinned[s.pin_index].icon) ? g_pinned[s.pin_index].icon
                       : (!s.windows.empty() ? icon_of(s.windows[0]) : nullptr);
            c.icon(ic, (r.left + r.right - side) / 2, (r.bottom - side) / 2, side);
            if (!s.windows.empty()) {
                int len = active ? px(16) : px(6), mid = (r.left + r.right) / 2;
                c.round({mid - len / 2, r.bottom - px(5), mid + len / 2, r.bottom - px(2)}, px(1), active ? ui::kAccent : ui::kFaint);
                if (s.windows.size() > 1) {
                    c.round({r.right - px(3), r.top + px(7), r.right - px(1), r.bottom - px(7)}, px(1), ui::kBorder);
                }
            }
        }
    }

    if (tray::count() > tray::on_bar()) {
        RECT r = rect_of(layout, {Part::Overflow});
        if (tray::overflow_shown()) back(r, ui::kActive);
        c.symbol(tray::overflow_shown() ? 0xE70D : 0xE70E, r, ui::kText, 10);
    }
    for (int i = 0; i < tray::on_bar(); i++) {
        RECT r = rect_of(layout, {Part::Tray, i});
        int side = px(16);
        c.icon(tray::icon(i), (r.left + r.right - side) / 2, (r.bottom - side) / 2, side);
    }

    status::draw(c, rect_of(layout, {Part::Status}), g_hover.part == Part::Status, layout.status);
    if (g_lang[0]) c.text(g_lang, rect_of(layout, {Part::Lang}), ui::kText, ui::font(12), DT_CENTER);

    wchar_t time[40], date[40];
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, 40);
    RECT clock = rect_of(layout, {Part::Clock});
    if (g_small) {
        c.text(time, {clock.left + px(4), 0, clock.right - px(8), all.bottom}, ui::kText, ui::font(12), DT_RIGHT);
    } else {
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, 40, nullptr);
        c.text(time, {clock.left + px(4), px(4), clock.right - px(8), all.bottom / 2}, ui::kText, ui::font(12), DT_RIGHT);
        c.text(date, {clock.left + px(4), all.bottom / 2, clock.right - px(8), all.bottom - px(4)}, ui::kText, ui::font(12), DT_RIGHT);
    }
    if (tray::unread()) c.round({clock.right - px(6), px(6), clock.right - px(1), px(11)}, px(3), ui::kAccent);
    RECT edge = rect_of(layout, {Part::Desktop});
    const bool peek_hot = g_hover.part == Part::Desktop || !g_peeked.empty();
    if (peek_hot) {
        c.round({edge.left + px(2), px(3), edge.right - px(1), all.bottom - px(3)}, px(3),
                !g_peeked.empty() ? ui::kActive : ui::kHover);
    }
    c.fill({edge.left, px(8), edge.left + 1, all.bottom - px(8)}, peek_hot ? ui::kText : ui::kBorder);
    BitBlt(to, 0, 0, all.right, all.bottom, c.dc, 0, 0, SRCCOPY);
}

// ---- tips ---------------------------------------------------------------------------------------

// No tip after a click or a change of the screen until the pointer leaves the button: with touch it rests where the finger was.
static bool g_clicked;
static DWORD g_clicked_at;

// ---- taskbar hover live preview (Windows 11 thumbnail card, supports grouped pinned windows) ----

static int preview_card_w() { return px(228); }
static int preview_card_h() { return px(162); }
static int preview_gap() { return px(6); }
static int preview_pad() { return px(6); }

static RECT preview_card_rect(int i) {
    const int cw = preview_card_w(), ch = preview_card_h(), pad = preview_pad(), gap = preview_gap();
    const int x = pad + i * (cw + gap);
    return {x, pad, x + cw, pad + ch};
}

static RECT preview_close_rect(int i) {
    RECT r = preview_card_rect(i);
    return {r.right - px(30), r.top + px(4), r.right - px(4), r.top + px(28)};
}

static void hide_preview() {
    KillTimer(g_window, kPreviewHide);
    g_preview_shown = false;
    g_preview_over = false;
    g_preview_close_hot = -1;
    g_preview_card_hot = -1;
    for (PreviewItem &it : g_preview_items) delete it.pic;
    g_preview_items.clear();
    if (g_preview) ShowWindow(g_preview, SW_HIDE);
}

static void draw_preview() {
    std::erase_if(g_preview_items, [](PreviewItem &it) {
        if (!it.window || !IsWindow(it.window)) {
            delete it.pic;
            return true;
        }
        return false;
    });
    if (!g_preview_shown || !g_preview || g_preview_items.empty()) return hide_preview();
    const int n = static_cast<int>(g_preview_items.size());
    const int cw = preview_card_w(), ch = preview_card_h(), pad = preview_pad(), gap = preview_gap();
    const int pw = pad * 2 + n * cw + (n - 1) * gap;
    const int ph = pad * 2 + ch;
    Canvas c(pw, ph);
    c.fill({0, 0, pw, ph}, ui::kPanel);

    for (int i = 0; i < n; ++i) {
        const PreviewItem &it = g_preview_items[i];
        RECT card = preview_card_rect(i);
        if (i == g_preview_card_hot) c.round(card, px(6), ui::kHover, 140);

        wchar_t title[128] = L"";
        title_of(it.window, title);
        c.icon(icon_of(it.window), card.left + px(8), card.top + px(8), px(16));
        c.text(title, {card.left + px(30), card.top + px(4), card.right - px(34), card.top + px(28)}, ui::kText, ui::font(12));

        RECT xr = preview_close_rect(i);
        if (i == g_preview_close_hot) {
            c.round(xr, px(4), RGB(196, 43, 28));
            c.symbol(0xE711, xr, RGB(255, 255, 255), 10);
        } else {
            c.symbol(0xE711, xr, ui::kFaint, 10);
        }

        RECT box{card.left + px(8), card.top + px(32), card.right - px(8), card.bottom - px(8)};
        c.round(box, px(6), ui::kHover, 120);
        if (it.pic) {
            int ix = box.left + ((box.right - box.left) - it.pic->width) / 2;
            int iy = box.top + ((box.bottom - box.top) - it.pic->height) / 2;
            c.picture(*it.pic, ix, iy);
        } else {
            int side = px(36);
            c.icon(icon_of(it.window), box.left + ((box.right - box.left) - side) / 2,
                   box.top + ((box.bottom - box.top) - side) / 2, side);
        }
    }

    c.panel(px(8), ui::kBorder);
    RECT work = ui::work_area();
    int x = std::clamp<int>(g_preview_anchor_x - pw / 2, work.left + px(8), std::max<int>(work.left + px(8), work.right - pw - px(8)));
    int y = work.bottom - ph - px(8);
    c.show(g_preview, x, y);
}

static std::vector<HWND> preview_windows_of(Place p) {
    if (p.part == Part::App) {
        const BarLayout l = compute_layout();
        if (p.index >= 0 && p.index < static_cast<int>(l.slots.size()))
            return l.slots[p.index].windows;
    }
    return {};
}

static void show_preview(const std::vector<HWND> &targets, int center_x) {
    if (!g_preview || targets.empty()) return;
    hide_tip();
    KillTimer(g_window, kPreviewHide);
    for (PreviewItem &it : g_preview_items) delete it.pic;
    g_preview_items.clear();
    const int cap_w = preview_card_w() - px(16), cap_h = preview_card_h() - px(40);
    const RECT work = ui::work_area();
    const int fit = (work.right - work.left - 2 * px(8) - 2 * preview_pad() + preview_gap()) / (preview_card_w() + preview_gap());
    const size_t limit = std::min<size_t>(targets.size(), std::clamp(fit, 1, 4));
    const ULONGLONG until = GetTickCount64() + 250;
    for (size_t i = 0; i < limit; ++i) {
        if (!targets[i] || !IsWindow(targets[i])) continue;
        g_preview_items.push_back({targets[i], switcher::capture(targets[i], cap_w, cap_h, until)});
    }
    if (g_preview_items.empty()) return hide_preview();
    g_preview_anchor_x = center_x;
    g_preview_shown = true;
    g_preview_close_hot = -1;
    g_preview_card_hot = -1;
    draw_preview();
    ShowWindow(g_preview, SW_SHOWNOACTIVATE);
}

static LRESULT CALLBACK preview_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            g_preview_over = true;
            KillTimer(g_window, kPreviewHide);
            int card_hot = -1, close_hot = -1;
            for (int i = 0; i < static_cast<int>(g_preview_items.size()); ++i) {
                RECT cr = preview_card_rect(i);
                if (!PtInRect(&cr, p)) continue;
                card_hot = i;
                RECT xr = preview_close_rect(i);
                if (PtInRect(&xr, p)) close_hot = i;
                break;
            }
            if (card_hot != g_preview_card_hot || close_hot != g_preview_close_hot) {
                g_preview_card_hot = card_hot;
                g_preview_close_hot = close_hot;
                draw_preview();
            }
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            g_preview_over = false;
            g_preview_close_hot = -1;
            g_preview_card_hot = -1;
            if (preview_windows_of(g_hover).empty()) SetTimer(g_window, kPreviewHide, 220, nullptr);
            else draw_preview();
            return 0;
        case WM_LBUTTONUP: {
            for (int i = 0; i < static_cast<int>(g_preview_items.size()); ++i) {
                RECT cr = preview_card_rect(i);
                if (!PtInRect(&cr, p)) continue;
                HWND target = g_preview_items[i].window;
                RECT xr = preview_close_rect(i);
                if (PtInRect(&xr, p)) {
                    if (target && IsWindow(target)) PostMessageW(target, WM_CLOSE, 0, 0);
                    delete g_preview_items[i].pic;
                    g_preview_items.erase(g_preview_items.begin() + i);
                    g_preview_close_hot = -1;
                    g_preview_card_hot = -1;
                    if (g_preview_items.empty()) hide_preview();
                    else draw_preview();
                } else {
                    hide_preview();
                    if (target && IsWindow(target)) bring(target);
                }
                return 0;
            }
            return 0;
        }
        case WM_CLOSE: hide_preview(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void show_tip_here() {
    if (g_clicked) return;
    if (std::vector<HWND> targets = preview_windows_of(g_hover); !targets.empty()) {
        const RECT at = rect_of(g_hover);
        RECT all;
        GetWindowRect(g_window, &all);
        show_preview(targets, all.left + (at.left + at.right) / 2);
        return;
    }
    wchar_t text[128] = L"";
    switch (g_hover.part) {
        case Part::Start: lstrcpynW(text, ui::word(ui::Word::Start), 128); break;
        case Part::Search: lstrcpynW(text, ui::word(ui::Word::SearchHint), 128); break;
        case Part::Tasks: lstrcpynW(text, ui::word(ui::Word::TaskView), 128); break;
        case Part::Menu: lstrcpynW(text, ui::word(ui::Word::AppMenu), 128); break;
        case Part::App: {
            const BarLayout l = compute_layout();
            if (g_hover.index >= 0 && g_hover.index < static_cast<int>(l.slots.size())) {
                const Slot &s = l.slots[g_hover.index];
                if (s.pin_index >= 0) lstrcpynW(text, g_pinned[s.pin_index].name.c_str(), 128);
            }
            break;
        }
        case Part::Desktop: lstrcpynW(text, ui::word(ui::Word::ShowDesktop), 128); break;
        case Part::Overflow: lstrcpynW(text, ui::word(ui::Word::HiddenIcons), 128); break;
        case Part::Tray: lstrcpynW(text, tray::tip(g_hover.index), 128); break;
        case Part::Status: status::tip(text, 128); break;
        case Part::Clock: GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, nullptr, nullptr, text, 128, nullptr); break;
        default: break;
    }
    const RECT at = rect_of(g_hover);
    RECT all;
    GetWindowRect(g_window, &all);
    show_tip(text, all.left + (at.left + at.right) / 2, all.top);
}

void show_tip(const wchar_t *text, int middle, int bottom) {
    if (!text[0]) return;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ui::font(12));
    RECT size{0, 0, px(360), 0};
    DrawTextW(dc, text, -1, &size, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    int w = size.right + px(20), h = size.bottom + px(12);
    Canvas c(w, h);
    c.fill({0, 0, w, h}, ui::kPanel);
    c.text(text, {px(10), px(6), w - px(10) + 1, h}, ui::kText, ui::font(12), DT_WORDBREAK);
    c.panel(px(4), ui::kBorder);
    RECT all;
    GetWindowRect(g_window, &all);
    c.show(g_tip, std::clamp<int>(middle - w / 2, all.left + px(4), all.right - w - px(4)), bottom - h - px(6));
    ShowWindow(g_tip, SW_SHOWNOACTIVATE);
}

void hide_tip() { ShowWindow(g_tip, SW_HIDE); }

// ---- windows ------------------------------------------------------------------------------------

// Along the bottom of the screen; maximized windows stay above it, and off the round corners.
static void place() {
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN), tall = px(g_small ? 32 : 44);
    RECT work{g_edge, 0, w - g_edge, h - tall};
    const bool theirs = !g_hiders.empty();  // the work area is, too
    if (!theirs) SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, SPIF_SENDCHANGE);
    SetWindowPos(g_window, HWND_TOPMOST, 0, h - tall, w, tall, SWP_NOACTIVATE | (theirs || g_away ? 0 : SWP_SHOWWINDOW));
}

void set_edge(int edge) { g_edge = edge; }

UINT look_message() {
    static const UINT message = RegisterWindowMessageW(L"PntLook");
    return message;
}

void bring(HWND w) {
    if (IsIconic(w)) ShowWindowAsync(w, SW_RESTORE);
    SetForegroundWindow(GetLastActivePopup(w));
    g_active = w;
    for (Button &b : g_buttons)
        if (b.window == w) b.alert = false;
    changed();
}

static void begin_peek() {
    // With touch the pointer stays where the finger was: a tap there has shown the desktop, or brought the windows back.
    if (!g_peek_enabled || g_clicked || !g_peeked.empty()) return;
    refresh();
    for (const Button &b : g_buttons)
        if (!IsIconic(b.window)) g_peeked.push_back({b.window, false});
    if (g_peeked.empty()) return;
    g_peek_active = GetForegroundWindow();
    for (const PutAway &p : g_peeked) ShowWindowAsync(p.window, SW_SHOWMINNOACTIVE);
    changed();
}

static void end_peek() {
    if (g_peeked.empty()) return;
    const std::vector<PutAway> was = std::move(g_peeked);
    g_peeked.clear();
    // One that is not minimized yet will be: it is told to come back after that. One that came back by itself stays as it is.
    for (const PutAway &p : was)
        if (IsIconic(p.window) || !p.gone) ShowWindowAsync(p.window, SW_RESTORE);
    if (IsWindow(g_peek_active)) SetForegroundWindow(g_peek_active);
    g_peek_active = nullptr;
    changed();
}

static void show_desktop() {
    if (!g_peeked.empty()) {
        g_put_away = std::move(g_peeked);
        g_peeked.clear();
        g_peek_active = nullptr;
        g_active = nullptr;
        if (g_desktop) SetForegroundWindow(g_desktop);
        changed();
        return;
    }
    refresh();
    auto asked = [](HWND w) { return std::any_of(g_put_away.begin(), g_put_away.end(), [&](const PutAway &p) { return p.window == w && !p.gone; }); };
    std::vector<PutAway> open;
    for (const Button &b : g_buttons)
        if (!IsIconic(b.window) && !asked(b.window)) open.push_back({b.window, false});
    if (!open.empty()) {
        for (const PutAway &p : open) ShowWindowAsync(p.window, SW_SHOWMINNOACTIVE);  // each at its own time: none may bring the next one to the front
        g_put_away = open;
        g_active = nullptr;
        if (g_desktop) SetForegroundWindow(g_desktop);
    } else {
        for (const PutAway &p : g_put_away)
            if (IsIconic(p.window) || !p.gone) ShowWindowAsync(p.window, SW_RESTORE);
        g_put_away.clear();
    }
    changed();
}

// The window in front, to a half of the screen or all of it.
static void snap(int key) {
    HWND w = GetForegroundWindow();
    w = w ? GetAncestor(w, GA_ROOTOWNER) : nullptr;
    if (!w || !on_taskbar(w)) return;
    LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE);
    if (key == VK_DOWN) ShowWindowAsync(w, IsZoomed(w) ? SW_RESTORE : SW_MINIMIZE);
    if (key == VK_UP && (style & WS_MAXIMIZEBOX)) ShowWindowAsync(w, SW_MAXIMIZE);
    if ((key == VK_LEFT || key == VK_RIGHT) && (style & WS_THICKFRAME)) {
        if (IsZoomed(w)) ShowWindowAsync(w, SW_RESTORE);
        RECT r = ui::work_area();
        int half = (r.right - r.left) / 2, edge = 7;  // the frame's part that cannot be seen
        SetWindowPos(w, nullptr, (key == VK_LEFT ? r.left : r.left + half) - edge, r.top, half + 2 * edge, r.bottom - r.top + edge,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
}

// ---- Taskbar settings popup (Windows 11 style) --------------------------------------------------

static bool g_settings_shown;
static int g_settings_hover = -1;

static void hide_settings() {
    g_settings_shown = false;
    g_settings_hover = -1;
    if (g_settings) ShowWindow(g_settings, SW_HIDE);
}

// A phone that lies on its side has less room than the rows like to have: all of them get a little lower then.
static int settings_width() {
    const RECT work = ui::work_area();
    return std::min<int>(px(360), work.right - work.left - 2 * px(12));
}
static int settings_height() {
    const RECT work = ui::work_area();
    return std::min<int>(px(392), work.bottom - work.top - 2 * px(8));
}
static int down(int v) { return MulDiv(v, settings_height(), 392); }

static RECT settings_row_rect(int row) {
    const int w = settings_width();
    if (row == 0) return {w - px(42), down(8), w - px(12), down(40)};  // close X
    if (row >= 1 && row <= 5) return {px(12), down(48 + (row - 1) * 40), w - px(12), down(48 + (row - 1) * 40 + 36)};
    if (row >= 6 && row <= 8) return {px(12), down(284 + (row - 6) * 32), w - px(12), down(284 + (row - 6) * 32 + 30)};
    return {};
}

static void draw_toggle(Canvas &c, RECT r, bool on) {
    const int tw = px(38), th = px(20);
    RECT pill{r.right - px(10) - tw, (r.top + r.bottom - th) / 2, r.right - px(10), (r.top + r.bottom + th) / 2};
    c.round(pill, th / 2, on ? ui::kAccent : ui::kBorder);
    int ks = th - px(6);
    int kx = on ? (pill.right - px(3) - ks) : (pill.left + px(3));
    int ky = pill.top + px(3);
    c.round({kx, ky, kx + ks, ky + ks}, ks / 2, on ? RGB(255, 255, 255) : ui::kText);
}

static void draw_settings() {
    if (!g_settings_shown || !g_settings) return;
    const int w = settings_width(), h = settings_height();
    Canvas c(w, h);
    c.fill({0, 0, w, h}, ui::kPanel);

    // Header
    c.symbol(0xE713, {px(14), down(8), px(40), down(40)}, ui::kAccent, 14);
    c.text(text_of(Text::TaskbarSettings), {px(44), down(8), w - px(46), down(40)}, ui::kText, ui::font(14, true));
    RECT xr = settings_row_rect(0);
    if (g_settings_hover == 0) c.round(xr, px(6), ui::kHover);
    c.symbol(0xE711, xr, ui::kText, 11);
    c.fill({0, down(44), w, down(44) + 1}, ui::kBorder);

    // Toggle rows
    struct ToggleRow { const wchar_t *label; bool on; };
    const ToggleRow rows[5] = {
        {text_of(Text::SearchBox), g_search_box},
        {text_of(Text::Middle), g_middle},
        {text_of(Text::SmallTaskbar), g_small},
        {text_of(Text::PeekDesktop), g_peek_enabled},
        {text_of(Text::StartOnBar), g_start_on_bar},
    };
    for (int i = 0; i < 5; ++i) {
        RECT rr = settings_row_rect(i + 1);
        if (g_settings_hover == i + 1) c.round(rr, px(6), ui::kHover);
        c.text(rows[i].label, {rr.left + px(10), rr.top, rr.right - px(60), rr.bottom}, ui::kText, ui::font(12));
        draw_toggle(c, rr, rows[i].on);
    }

    // Divider + Combine taskbar buttons section
    c.fill({px(14), down(252), w - px(14), down(252) + 1}, ui::kBorder);
    c.text(text_of(Text::CombineButtons), {px(20), down(256), w - px(20), down(282)}, ui::kFaint, ui::font(11, true));

    const wchar_t *combines[3] = {
        text_of(Text::CombineAlways),
        text_of(Text::CombineWhenFull),
        text_of(Text::CombineNever),
    };
    for (int i = 0; i < 3; ++i) {
        RECT rr = settings_row_rect(6 + i);
        const bool sel = static_cast<int>(g_combine) == i;
        if (g_settings_hover == 6 + i) c.round(rr, px(6), ui::kHover);
        else if (sel) c.round(rr, px(6), ui::kActive, 140);
        int dot = px(14), dx = rr.left + px(10), dy = (rr.top + rr.bottom - dot) / 2;
        c.round({dx, dy, dx + dot, dy + dot}, dot / 2, sel ? ui::kAccent : ui::kBorder);
        if (sel) {
            int in = px(6), ix = dx + (dot - in) / 2, iy = dy + (dot - in) / 2;
            c.round({ix, iy, ix + in, iy + in}, in / 2, RGB(255, 255, 255));
        } else {
            int in = dot - px(4), ix = dx + px(2), iy = dy + px(2);
            c.round({ix, iy, ix + in, iy + in}, in / 2, ui::kPanel);
        }
        c.text(combines[i], {dx + dot + px(10), rr.top, rr.right - px(10), rr.bottom}, ui::kText, ui::font(12, sel));
    }

    c.panel(px(8), ui::kBorder);
    RECT work = ui::work_area();
    int x = (work.left + work.right - w) / 2;
    int y = std::max<int>(work.top + px(8), work.bottom - h - px(12));
    c.show(g_settings, x, y);
}

static void show_settings() {
    if (!g_settings) return;
    hide_preview();
    g_settings_shown = true;
    g_settings_hover = -1;
    draw_settings();
    ShowWindow(g_settings, SW_SHOW);
    SetForegroundWindow(g_settings);
}

static LRESULT CALLBACK settings_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && g_settings_shown) hide_settings();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) hide_settings();
            return 0;
        case WM_MOUSEMOVE: {
            int hov = -1;
            for (int r = 0; r <= 8; ++r) {
                RECT rr = settings_row_rect(r);
                if (PtInRect(&rr, p)) { hov = r; break; }
            }
            if (hov != g_settings_hover) {
                g_settings_hover = hov;
                draw_settings();
            }
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_settings_hover != -1) {
                g_settings_hover = -1;
                draw_settings();
            }
            return 0;
        case WM_LBUTTONUP: {
            for (int r = 0; r <= 8; ++r) {
                RECT rr = settings_row_rect(r);
                if (!PtInRect(&rr, p)) continue;
                if (r == 0) {
                    hide_settings();
                } else if (r == 1) {
                    const DWORD v = g_search_box ? 0 : 2;
                    RegSetKeyValueW(HKEY_CURRENT_USER, kSearchKey, kSearchMode, REG_DWORD, &v, sizeof v);
                    read_align();
                    changed();
                    tell_reach();
                    draw_settings();
                } else if (r == 2) {
                    const DWORD v = !g_middle;
                    RegSetKeyValueW(HKEY_CURRENT_USER, kAdvanced, kAlign, REG_DWORD, &v, sizeof v);
                    read_align();
                    changed();
                    tell_reach();
                    draw_settings();
                } else if (r == 3) {
                    const DWORD v = !g_small;
                    RegSetKeyValueW(HKEY_CURRENT_USER, kAdvanced, kSmall, REG_DWORD, &v, sizeof v);
                    read_align();
                    place();
                    changed();
                    tell_reach();
                    draw_settings();
                } else if (r == 4) {
                    const DWORD disable = g_peek_enabled ? 1 : 0;
                    RegSetKeyValueW(HKEY_CURRENT_USER, kAdvanced, kNoPeek, REG_DWORD, &disable, sizeof disable);
                    read_align();
                    if (!g_peek_enabled) end_peek();
                    draw_settings();
                } else if (r == 5) {
                    const DWORD v = !g_start_on_bar;
                    RegSetKeyValueW(HKEY_CURRENT_USER, ui::kKey, kStartOnBar, REG_DWORD, &v, sizeof v);
                    read_align();
                    draw_settings();
                } else if (r >= 6 && r <= 8) {
                    const DWORD v = static_cast<DWORD>(r - 6);
                    RegSetKeyValueW(HKEY_CURRENT_USER, kAdvanced, kGlom, REG_DWORD, &v, sizeof v);
                    read_align();
                    hide_preview();
                    changed();
                    draw_settings();
                }
                return 0;
            }
            return 0;
        }
        case WM_CLOSE: hide_settings(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

// ---- commands -----------------------------------------------------------------------------------

static void explorer() { ui::open(L"explorer.exe", L"C:\\"); }

static void menu(POINT at) {
    enum { kExplorer = 1, kTasks, kRun, kDesktop, kSettings };
    HMENU m = ui::popup_menu();
    AppendMenuW(m, MF_STRING, kExplorer, ui::word(ui::Word::FileExplorer));
    AppendMenuW(m, MF_STRING, kTasks, ui::word(ui::Word::TaskManager));
    AppendMenuW(m, MF_STRING, kRun, ui::word(ui::Word::Run));
    AppendMenuW(m, MF_STRING, kDesktop, ui::word(ui::Word::ShowDesktop));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kSettings, text_of(Text::TaskbarSettings));
    SetForegroundWindow(g_window);
    UINT command = TrackPopupMenu(m, Canvas::menu(TPM_RETURNCMD | TPM_BOTTOMALIGN), at.x, at.y, 0, g_window, nullptr);
    DestroyMenu(m);
    switch (command) {
        case kExplorer: explorer(); break;
        case kTasks: ui::open(L"taskmgr.exe"); break;
        case kRun: ui::run_dialog(g_window); break;
        case kDesktop: show_desktop(); break;
        case kSettings: show_settings(); break;
    }
}

static void slot_menu(int index, POINT at) {
    const BarLayout l = compute_layout();
    if (index < 0 || index >= static_cast<int>(l.slots.size())) return;
    const Slot s = l.slots[index];
    const int desks = switcher::desktop_count(), cur_desk = switcher::current_desktop();

    std::wstring path, label, exe;
    if (s.pin_index >= 0 && s.pin_index < static_cast<int>(g_pinned.size())) {
        path = g_pinned[s.pin_index].path;
        label = g_pinned[s.pin_index].name;
    } else if (!s.windows.empty()) {
        for (const Button &b : g_buttons)
            if (b.window == s.windows[0]) { exe = b.exe; break; }
        if (exe.empty()) exe = exe_of_window(s.windows[0]);
        path = exe;
        label = !exe.empty() ? label_of_path(exe, exe) : L"";
    }
    const bool pinned = s.pin_index >= 0 || (!path.empty() && is_pinned(path, path));

    enum { kOpen = 1, kPin = 2, kClose = 3, kMoveBase = 100 };
    HMENU m = ui::popup_menu();
    if (!path.empty() && !label.empty()) {
        AppendMenuW(m, MF_STRING, kOpen, label.c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    if (!path.empty()) {
        AppendMenuW(m, MF_STRING, kPin, text_of(pinned ? Text::UnpinFromTaskbar : Text::PinToTaskbar));
    }
    if (!s.windows.empty()) {
        if (desks > 1) {
            if (!path.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            for (int d = 0; d < desks; ++d) {
                if (d == cur_desk) continue;
                wchar_t mlabel[64];
                wsprintfW(mlabel, L"%s %d", text_of(Text::MoveToDesktop), switcher::desktop_number(d));
                AppendMenuW(m, MF_STRING, static_cast<UINT>(kMoveBase + d), mlabel);
            }
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, kClose, text_of(Text::CloseWindow));
    }
    SetForegroundWindow(g_window);
    UINT command = TrackPopupMenu(m, Canvas::menu(TPM_RETURNCMD | TPM_BOTTOMALIGN), at.x, at.y, 0, g_window, nullptr);
    DestroyMenu(m);
    if (command == kOpen && !path.empty()) {
        ui::open(path.c_str());
    } else if (command == kPin && !path.empty()) {
        toggle_pin(path, label, s.pin_index >= 0 ? L"" : path);
    } else if (command >= kMoveBase && command < static_cast<UINT>(kMoveBase + desks)) {
        for (HWND rw : s.windows) switcher::move_window_to_desktop(rw, static_cast<int>(command - kMoveBase));
    } else if (command == kClose) {
        for (HWND rw : s.windows)
            if (IsWindow(rw)) PostMessageW(rw, WM_CLOSE, 0, 0);
    }
}

// The languages of the session, the one in front checked; the chosen one goes to the window in front, or to the shell when there is none.
static void language_menu(POINT at) {
    const int n = GetKeyboardLayoutList(0, nullptr);
    if (n <= 0) return;
    std::vector<HKL> all(static_cast<size_t>(n)), list;
    if (GetKeyboardLayoutList(n, all.data()) != n) return;
    for (HKL h : all)  // two layouts of the same handle are one to pick
        if (std::find(list.begin(), list.end(), h) == list.end()) list.push_back(h);
    HWND target = front_window();
    const HKL cur = GetKeyboardLayout(target ? GetWindowThreadProcessId(target, nullptr) : 0);
    HMENU m = ui::popup_menu();
    for (size_t i = 0; i < list.size(); i++) {
        wchar_t name[128] = L"";
        const LCID lcid = MAKELCID(static_cast<LANGID>(LOWORD(list[i])), SORT_DEFAULT);
        if (!GetLocaleInfoW(lcid, LOCALE_SLOCALIZEDDISPLAYNAME, name, 128) && !GetLocaleInfoW(lcid, LOCALE_SLANGUAGE, name, 128)) {
            wchar_t code[8] = L"";
            if (GetLocaleInfoW(lcid, LOCALE_SISO639LANGNAME, code, 8))
                for (wchar_t *c = code; *c; ++c)
                    if (*c >= 'a' && *c <= 'z') *c -= 32;
            lstrcpynW(name, code, 128);
        }
        AppendMenuW(m, MF_STRING | (list[i] == cur ? MF_CHECKED : 0), 100 + static_cast<UINT>(i), name);
    }
    SetForegroundWindow(g_window);
    const UINT command = TrackPopupMenu(m, Canvas::menu(TPM_RETURNCMD | TPM_BOTTOMALIGN), at.x, at.y, 0, g_window, nullptr);
    DestroyMenu(m);
    if (command >= 100 && command < 100 + list.size()) {
        const HKL pick = list[command - 100];
        if (target) PostMessageW(target, 0x0050 /*WM_INPUTLANGCHANGEREQUEST*/, 0, reinterpret_cast<LPARAM>(pick));
        else ActivateKeyboardLayout(pick, 0);
        changed();
    }
}

struct Key { UINT modifiers, vk; };
static const Key kKeys[] = {
    {MOD_ALT, VK_TAB}, {MOD_ALT | MOD_SHIFT, VK_TAB}, {MOD_WIN, VK_TAB}, {MOD_WIN, 'E'}, {MOD_WIN, 'R'}, {MOD_WIN, 'D'},
    {MOD_WIN, 'M'}, {MOD_WIN, 'S'}, {MOD_WIN, 'N'}, {MOD_WIN, 'A'}, {MOD_WIN, VK_LEFT}, {MOD_WIN, VK_RIGHT}, {MOD_WIN, VK_UP},
    {MOD_WIN, VK_DOWN}, {MOD_CONTROL | MOD_SHIFT, VK_ESCAPE},
    {MOD_WIN | MOD_CONTROL, 'D'}, {MOD_WIN | MOD_CONTROL, VK_LEFT}, {MOD_WIN | MOD_CONTROL, VK_RIGHT}, {MOD_WIN | MOD_CONTROL, VK_F4},
};

static void key(const Key &k) {
    if (k.modifiers == (MOD_WIN | MOD_CONTROL)) {
        switcher::hide();  // it shows the windows of the desktop that is left
        if (k.vk == 'D') switcher::add_desktop(true);
        else if (k.vk == VK_LEFT) switcher::switch_desktop(switcher::current_desktop() - 1);
        else if (k.vk == VK_RIGHT) switcher::switch_desktop(switcher::current_desktop() + 1);
        else if (k.vk == VK_F4) switcher::close_desktop(switcher::current_desktop());
        return;
    }
    if (k.vk == VK_TAB) return k.modifiers & MOD_WIN ? switcher::toggle() : switcher::step(k.modifiers & MOD_SHIFT);
    switch (k.vk) {
        case 'E': explorer(); break;
        case 'R': ui::run_dialog(g_window); break;
        case 'D':
        case 'M': show_desktop(); break;
        case 'S': start::toggle(); break;
        case 'N': tray::toggle_list(); break;
        case 'A': status::toggle(); break;
        case VK_ESCAPE: ui::open(L"taskmgr.exe"); break;
        default: snap(k.vk);
    }
}

static void click(Place p, POINT at) {
    hide_preview();
    switch (p.part) {
        case Part::Start:
        case Part::Search: start::toggle(); break;
        case Part::Tasks: switcher::toggle(); break;
        case Part::Menu: ui::to_android(L"menu", L""); break;
        case Part::App: {
            const BarLayout l = compute_layout();
            if (p.index < 0 || p.index >= static_cast<int>(l.slots.size())) break;
            const Slot &s = l.slots[p.index];
            if (s.windows.empty()) {
                if (s.pin_index >= 0 && s.pin_index < static_cast<int>(g_pinned.size()))
                    ui::open(g_pinned[s.pin_index].path.c_str());
            } else if (s.windows.size() == 1) {
                HWND rw = s.windows[0];
                if (rw == g_active && !IsIconic(rw)) {
                    ShowWindowAsync(rw, SW_MINIMIZE);
                    g_active = nullptr;
                } else {
                    bring(rw);
                }
            } else {
                auto it = std::find(s.windows.begin(), s.windows.end(), g_active);
                if (it != s.windows.end() && !IsIconic(*it)) {
                    size_t next = (static_cast<size_t>(it - s.windows.begin()) + 1) % s.windows.size();
                    bring(s.windows[next]);
                } else {
                    bring(s.windows[0]);
                }
            }
            break;
        }
        case Part::Desktop: show_desktop(); break;
        case Part::Status: status::toggle(); break;
        case Part::Lang: language_menu(at); break;
        case Part::Clock: tray::toggle_list(); break;
        case Part::Overflow: tray::toggle_overflow(); break;
        case Part::Tray: tray::mouse(p.index, WM_LBUTTONUP, at); break;
        default: break;
    }
    changed();
}

// ---- messages -----------------------------------------------------------------------------------

// SHAppBarMessage: where the taskbar is. Docking other bars is not possible.
static LRESULT app_bar(const COPYDATASTRUCT &data) {
    struct Request {
        DWORD size, window;
        UINT callback, edge;
        RECT rect;
        LONGLONG param;
        DWORD message, above_message;  // a 32-bit program leaves what it had in memory above each of the three
        DWORD shared, above_shared;
        DWORD process, above_process;
    };
    if (data.cbData < sizeof(Request)) return FALSE;
    const auto &q = *static_cast<const Request *>(data.lpData);
    if (q.message != ABM_GETTASKBARPOS || !q.shared) return FALSE;
    // shlwapi exports these two without names.
    using Lock = void *(WINAPI *)(HANDLE, DWORD);
    using Unlock = BOOL(WINAPI *)(void *);
    HMODULE m = GetModuleHandleW(L"shlwapi.dll");
    auto lock = m ? reinterpret_cast<Lock>(reinterpret_cast<void *>(GetProcAddress(m, MAKEINTRESOURCEA(8)))) : nullptr;
    auto unlock = m ? reinterpret_cast<Unlock>(reinterpret_cast<void *>(GetProcAddress(m, MAKEINTRESOURCEA(9)))) : nullptr;
    if (!lock || !unlock) return FALSE;
    auto *out = static_cast<Request *>(lock(reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(q.shared)), q.process));
    if (!out) return FALSE;
    GetWindowRect(g_window, &out->rect);
    out->edge = ABE_BOTTOM;
    unlock(out);
    return TRUE;
}

// With another scale everything in a popup has another size. The one in front closes, as when another window comes to the front.
static void close_popup() {
    HWND front = GetForegroundWindow();
    if (GetWindowThreadProcessId(front, nullptr) == GetCurrentThreadId()) SendMessageW(front, WM_ACTIVATE, WA_INACTIVE, 0);
    start::hide();  // while the desktop starts, it would come to the front again
    status::hide();
    switcher::hide();
    hide_preview();
    hide_settings();
}

// The popups that are open go to their places on the screen as it is now. After place(): they go by the work area and the taskbar.
static void fit_popups() {
    GUITHREADINFO ours{sizeof ours};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &ours) && ours.hwndMenuOwner) EndMenu();  // a menu of ours would stay where it is; EndMenu() ends anybody's
    start::fit();
    switcher::fit();
    tray::fit();
    status::fit();
    hide_preview();
    draw_settings();
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_shell_hook && msg) {
        if (wp == HSHELL_TASKMAN) {
            start::toggle();
        } else if (wp == HSHELL_FLASH) {
            for (Button &b : g_buttons)
                if (b.window == reinterpret_cast<HWND>(lp) && b.window != g_active) b.alert = true;
        }
        refresh();
        changed();
        return 0;
    }
    if (msg == look_message()) {
        ui::load_theme();
        if (g_edge != static_cast<int>(wp)) {  // all programs hear of another work area
            g_edge = static_cast<int>(wp);
            place();
        }
        fit_popups();
        changed();
        return 0;
    }
    POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            draw(BeginPaint(w, &ps));
            EndPaint(w, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_TIMER:
            if (wp == kPreviewHide) {
                KillTimer(w, kPreviewHide);
                if (!g_preview_over && preview_windows_of(g_hover).empty()) hide_preview();
                return 0;
            }
            if (bool news = tray::tidy(); status::refresh() || news) changed();
            {
                const wchar_t before[8] = {g_lang[0], g_lang[1], g_lang[2], g_lang[3], g_lang[4], g_lang[5], g_lang[6], g_lang[7]};
                read_language();
                if (lstrcmpW(before, g_lang)) changed();
            }
            look_again();
            if (POINT at; !g_peeked.empty() && GetCursorPos(&at) && WindowFromPoint(at) != w) end_peek();  // nobody told that the pointer has left
            tell_reach();
            files::look_at_drives();
            return 0;
        case WM_DISPLAYCHANGE: {
            const int before = px(96);
            ui::refresh_dpi();
            if (px(96) != before) close_popup();
            hide_tip();
            hide_preview();
            g_clicked = true;
            g_clicked_at = GetMessagePos();  // the taskbar may come under the resting pointer
            place();
            fit_popups();
            changed();
            wallpaper::fit(lp);
            return 0;
        }
        case WM_SETTINGCHANGE:
            // Programs started from now on get the variables an installer has added.
            if (lp && !lstrcmpiW(reinterpret_cast<const wchar_t*>(lp), L"Environment")) {
                using Regenerate = BOOL(WINAPI*)(void**, BOOL);
                void* env = nullptr;
                if (auto f = reinterpret_cast<Regenerate>(GetProcAddress(GetModuleHandleW(L"shell32.dll"), "RegenerateUserEnvironment")))
                    f(&env, TRUE);
            }
            if (wp == SPI_SETDESKWALLPAPER) wallpaper::paint(), switcher::forget_wallpaper();
            return 0;
        case WM_HOTKEY:
            if (wp < ARRAYSIZE(kKeys)) key(kKeys[wp]);
            return 0;
        case WM_COPYDATA: {
            const auto &data = *reinterpret_cast<COPYDATASTRUCT *>(lp);
            if (data.dwData == kStartProgram && data.lpData) {  // from the list in Android; does not wait for it
                programs::Program chosen{};
                chosen.path.assign(static_cast<const wchar_t *>(data.lpData), data.cbData / sizeof(wchar_t));
                programs::start(chosen);
                return TRUE;
            }
            return data.dwData == 0 ? app_bar(data) : tray::message(data);
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN: {
            hide_tip();
            hide_preview();
            g_clicked = true;
            g_clicked_at = GetMessagePos();
            Place at = place_at(p.x);
            if (msg == WM_RBUTTONDOWN) g_rdown = at;
            p = Canvas::on_screen(w, p);
            if (at.part == Part::Tray) tray::mouse(at.index, msg, p);
            return 0;
        }
        case WM_LBUTTONUP: {
            Place at = place_at(p.x);
            p = Canvas::on_screen(w, p);
            click(at, p);
            return 0;
        }
        case WM_RBUTTONUP: {
            Place at = place_at(p.x);
            Place down = g_rdown;
            g_rdown = {};
            end_peek();
            hide_preview();
            p = Canvas::on_screen(w, p);
            if (at.part == Part::Tray) tray::mouse(at.index, msg, p);
            else if (at.part == Part::App) {
                if (down == at) {
                    slot_menu(at.index, p);
                } else {
                    const BarLayout l = compute_layout();
                    if (at.index >= 0 && at.index < static_cast<int>(l.slots.size()) && !l.slots[at.index].windows.empty())
                        PostMessageW(l.slots[at.index].windows[0], 0x313 /*WM_POPUPSYSTEMMENU*/, 0, MAKELPARAM(p.x, p.y));
                }
            }
            else menu(p);
            return 0;
        }
        case WM_MOUSEMOVE: {
            Place at = place_at(p.x);
            if (at.part == Part::Tray) {
                tray::mouse(at.index, msg, Canvas::on_screen(w, p));
            }
            if (!(at == g_hover)) {
                if (g_hover.part == Part::Desktop && at.part != Part::Desktop) end_peek();
                g_hover = at;
                if (GetMessagePos() != g_clicked_at) g_clicked = false;
                hide_tip();
                if (g_preview_shown) {
                    if (std::vector<HWND> targets = preview_windows_of(at); !targets.empty()) {
                        const RECT r = rect_of(at);
                        RECT all;
                        GetWindowRect(g_window, &all);
                        show_preview(targets, all.left + (r.left + r.right) / 2);
                    } else if (!g_preview_over) {
                        SetTimer(w, kPreviewHide, 220, nullptr);
                    }
                }
                changed();
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_HOVER, w, 400};
                TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT sp{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(w, &sp);
            if (Canvas::from_right) sp.x = bar().right - sp.x;
            if (place_at(sp.x).part == Part::Status) status::wheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        case WM_MOUSEHOVER:
            if (g_hover.part == Part::Desktop) begin_peek();
            show_tip_here();
            return 0;
        case WM_MOUSELEAVE:
            end_peek();
            g_hover = {};
            if (GetMessagePos() != g_clicked_at) g_clicked = false;
            hide_tip();
            if (g_preview_shown && !g_preview_over) SetTimer(w, kPreviewHide, 220, nullptr);
            changed();
            return 0;
        case WM_CLOSE: return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static DWORD WINAPI run(void *) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ui::init();
    Canvas::from_right = right_to_left();

    // Programs look for the taskbar by this class name.
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof cls;
    cls.style = CS_DBLCLKS;
    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"Shell_TrayWnd";
    RegisterClassExW(&cls);
    read_align();
    read_language();
    g_window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0,
                               0, 0, 0, nullptr, nullptr, cls.hInstance, nullptr);
    if (g_window) {
        // ITaskbarList::HrInit looks for this property, and installers with buttons on the taskbar end without it. The window takes their
        // messages and does nothing yet.
        cls.lpfnWndProc = DefWindowProcW;
        cls.lpszClassName = L"MSTaskListWClass";
        RegisterClassExW(&cls);
        SetPropW(g_window, L"TaskbandHWND", CreateWindowExW(0, cls.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, g_window, nullptr, cls.hInstance, nullptr));
        // The desktop asks on which screen the taskbar is. Without an answer Windows does not keep the places of the icons: they are lost with
        // Refresh, and go back when they are dragged.
        SetPropW(g_window, L"TaskbarMonitor", MonitorFromWindow(g_window, MONITOR_DEFAULTTOPRIMARY));
        g_tip = ui::popup(L"PntTip", DefWindowProcW, WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
        g_preview = ui::popup(L"PntPreview", preview_proc, WS_EX_NOACTIVATE);
        g_settings = ui::popup(L"PntTaskbarSettings", settings_proc);
        place();
        tray::init();
        status::init();
        switcher::init();
        start::init();
        g_shell_hook = RegisterWindowMessageW(L"SHELLHOOK");
        RegisterShellHookWindow(g_window);
        for (int i = 0; i < static_cast<int>(ARRAYSIZE(kKeys)); i++)
            RegisterHotKey(g_window, i, kKeys[i].modifiers | (kKeys[i].vk == VK_TAB ? 0 : MOD_NOREPEAT), kKeys[i].vk);
        SetTimer(g_window, kClock, 1000, nullptr);
        // Programs that run already put their icons here now.
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    }
    SetEvent(g_ready);
    load_pins();  // reads their shortcuts and icons: the desktop does not wait for that
    changed();
    MSG msg;
    while (g_window && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

bool start() {
    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE thread = CreateThread(nullptr, 0, run, nullptr, 0, nullptr);
    if (!thread) return false;
    CloseHandle(thread);
    WaitForSingleObject(g_ready, INFINITE);
    return g_window != nullptr;
}

HWND window() { return g_window; }

void set_desktop(HWND desktop) { g_desktop = desktop; }
HWND desktop() { return g_desktop; }

}
