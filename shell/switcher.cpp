#include "switcher.hpp"

#include "taskbar.hpp"
#include "texts.hpp"
#include "wallpaper.hpp"

#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

using ui::px;

namespace switcher {

struct Entry {
    HWND window;
    std::wstring title;
    HICON icon;
    Canvas *picture;  // null for a minimized one
};

struct SavedWindow {
    HWND window;
    bool taskbar_item;
    bool gone;  // seen hidden since: a program that is busy does it later
    ULONGLONG back;  // since when it is seen again after that
};

struct Desktop {
    int number;
    std::vector<SavedWindow> hidden;
    Canvas *thumb = nullptr;  // per-desktop preview (pure wallpaper + this desktop's windows only)
};

static constexpr int kMaxDesktops = 6;  // as many as fit side by side on a phone that is held upright
static std::vector<Desktop> g_desktops;
static int g_current = 0;
static int g_next_number = 2;

static std::vector<Entry> g_all;
static HWND g_window, g_deskbar;
static Canvas *g_wall_thumb;
static int g_selected;
static bool g_shown, g_held;  // held: until Alt is let go
static bool g_in_menu, g_switching;
static int g_columns;
static int g_desk_hover = -1, g_desk_close_hover = -1;
static constexpr UINT_PTR kWatch = 1;

static int g_tile;  // the width, see fit_tiles()
static int tile_width() { return g_tile; }
static int tile_height() { return px(52) + MulDiv(g_tile - px(24), 112, 192); }
static int deskbar_height() { return px(134); }

static RECT tile(int i) {
    int x = px(12) + i % g_columns * tile_width(), y = px(12) + i / g_columns * tile_height();
    return {x, y, x + tile_width(), y + tile_height()};
}
static RECT close_button(int i) {
    RECT r = tile(i);
    return {r.right - px(36), r.top + px(6), r.right - px(8), r.top + px(34)};
}

// ---- Virtual desktop helpers --------------------------------------------------------------------

// What another desktop has is hidden, and has this property. So it is found again when the shell itself was started anew and knows of no desktops,
// and by the process that ends the session.
static constexpr wchar_t kAway[] = L"PocketNT.OtherDesktop";

bool away(HWND w) { return GetPropW(w, kAway) != nullptr; }

// Forgets what is closed, and what its program has shown again by itself: that is on this desktop now. A program that hung does all at once what it was
// asked for meanwhile, to hide its window, to show it and to hide it again: what is seen for a moment only was not shown by itself. Forgotten then, the
// window would be hidden for good.
static void prune_desktops() {
    static constexpr ULONGLONG kStays = 500;
    for (Desktop &d : g_desktops)
        std::erase_if(d.hidden, [](SavedWindow &s) {
            if (!away(s.window)) return true;
            if (!IsWindowVisible(s.window)) s.gone = true, s.back = 0;
            else if (s.gone && !s.back) s.back = GetTickCount64();
            else if (s.gone && GetTickCount64() - s.back >= kStays) return RemovePropW(s.window, kAway), true;
            return false;
        });
}

void tidy() {
    if (g_desktops.size() > 1) prune_desktops();
}

static bool is_shell_window(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

static std::vector<SavedWindow> collect_current_desktop_windows() {
    std::vector<HWND> roots;
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        if (taskbar::on_taskbar(w)) reinterpret_cast<std::vector<HWND> *>(p)->push_back(w);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&roots));

    struct Gather {
        const std::vector<HWND> *roots;
        std::vector<SavedWindow> out;
    } g{&roots, {}};

    // Capture owned visible dialogs/popups of those taskbar windows as well.
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto &g = *reinterpret_cast<Gather *>(p);
        if (!IsWindowVisible(w) || is_shell_window(w)) return TRUE;
        if (std::find(g.roots->begin(), g.roots->end(), w) != g.roots->end()) {
            g.out.push_back({w, true, false, 0});
            return TRUE;
        }
        HWND root = GetAncestor(w, GA_ROOTOWNER);
        if (root && root != w && std::find(g.roots->begin(), g.roots->end(), root) != g.roots->end()) {
            g.out.push_back({w, false, false, 0});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&g));
    return g.out;
}

// A program that hangs must not hold up the taskbar, so nobody waits for the windows one by one. Most of them are done in a moment.
static void settle(const std::vector<SavedWindow> &list, bool visible) {
    for (int tries = 0; tries < 20; ++tries) {
        if (std::none_of(list.begin(), list.end(), [&](const SavedWindow &s) { return IsWindow(s.window) && !IsWindowVisible(s.window) == visible; })) return;
        Sleep(10);
    }
}

static void hide_saved_list(const std::vector<SavedWindow> &list) {
    // The front goes to the desktop before: it would go from one of them to the next otherwise.
    const HWND front = GetForegroundWindow();
    if (taskbar::desktop() && std::any_of(list.begin(), list.end(), [&](const SavedWindow &s) { return s.window == front; }))
        SetForegroundWindow(taskbar::desktop());
    // Owned dialogs first, then their main windows.
    for (const bool main : {false, true})
        for (const SavedWindow &s : list)
            if (s.taskbar_item == main && SetPropW(s.window, kAway, reinterpret_cast<HANDLE>(1))) ShowWindowAsync(s.window, SW_HIDE);
    settle(list, false);
}

// SW_SHOWNA leaves them minimized or maximized, and in their order. The one to come to the front is returned.
static HWND restore_saved_list(const std::vector<SavedWindow> &list) {
    HWND front = nullptr;
    for (const bool main : {true, false})
        for (const SavedWindow &s : list) {
            if (s.taskbar_item != main || !RemovePropW(s.window, kAway)) continue;
            ShowWindowAsync(s.window, SW_SHOWNA);
            if (main && !front && !IsIconic(s.window)) front = s.window;
        }
    settle(list, true);
    return front;
}

int desktop_count() { return static_cast<int>(g_desktops.size()); }
int current_desktop() { return g_current; }
int desktop_number(int index) {
    return (index >= 0 && index < static_cast<int>(g_desktops.size())) ? g_desktops[index].number : (index + 1);
}

static void draw_all();
static void collect();
static void ensure_wall_thumb();
static void snapshot_current_desktop(bool use_existing_entries);

void switch_desktop(int index) {
    if (index < 0 || index >= static_cast<int>(g_desktops.size()) || index == g_current) return;
    prune_desktops();
    const bool prev_switching = g_switching;
    g_switching = true;

    // Save this desktop's distinct visual snapshot before hiding its windows.
    snapshot_current_desktop(g_shown && !g_held);

    std::vector<SavedWindow> leaving = collect_current_desktop_windows();
    hide_saved_list(leaving);
    g_desktops[g_current].hidden = std::move(leaving);

    g_current = index;
    std::vector<SavedWindow> entering = std::move(g_desktops[g_current].hidden);
    g_desktops[g_current].hidden.clear();
    HWND focus = restore_saved_list(entering);
    if (!g_shown) {
        if (focus && IsWindow(focus)) SetForegroundWindow(focus);
    }

    g_switching = prev_switching;
    taskbar::refresh_now();
}

void add_desktop(bool enter) {
    if (static_cast<int>(g_desktops.size()) >= kMaxDesktops) return;
    g_desktops.push_back({g_next_number++, {}, nullptr});
    if (enter) switch_desktop(static_cast<int>(g_desktops.size()) - 1);
}

void close_desktop(int index) {
    if (static_cast<int>(g_desktops.size()) <= 1 || index < 0 || index >= static_cast<int>(g_desktops.size())) return;
    prune_desktops();
    const int dst = index > 0 ? index - 1 : 1;
    const bool prev_switching = g_switching;
    g_switching = true;

    delete g_desktops[index].thumb;
    g_desktops[index].thumb = nullptr;
    delete g_desktops[dst].thumb;
    g_desktops[dst].thumb = nullptr;

    if (index == g_current) {
        // Keep current windows visible and merge destination desktop's windows onto them.
        std::vector<SavedWindow> incoming = std::move(g_desktops[dst].hidden);
        g_desktops[dst].hidden.clear();
        restore_saved_list(incoming);
        g_desktops.erase(g_desktops.begin() + index);
        g_current = index < dst ? dst - 1 : dst;
    } else {
        std::vector<SavedWindow> moving = std::move(g_desktops[index].hidden);
        if (dst == g_current) {
            restore_saved_list(moving);
        } else {
            auto &target = g_desktops[dst].hidden;
            target.insert(target.end(), moving.begin(), moving.end());
        }
        g_desktops.erase(g_desktops.begin() + index);
        if (index < g_current) --g_current;
    }

    g_switching = prev_switching;
    taskbar::refresh_now();
}

void move_window_to_desktop(HWND w, int target_index) {
    if (!w || !IsWindow(w) || target_index < 0 || target_index >= static_cast<int>(g_desktops.size()) || target_index == g_current)
        return;
    prune_desktops();
    struct Pack {
        HWND root;
        std::vector<SavedWindow> list;
    } pk{w, {}};
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        auto &pk = *reinterpret_cast<Pack *>(p);
        if (!IsWindowVisible(h) || is_shell_window(h)) return TRUE;
        if (h == pk.root) {
            pk.list.push_back({h, true, false});
        } else if (GetAncestor(h, GA_ROOTOWNER) == pk.root) {
            pk.list.push_back({h, false, false});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&pk));
    if (pk.list.empty()) return;  // it is hidden, for a reason of its own
    hide_saved_list(pk.list);
    auto &dst = g_desktops[target_index].hidden;
    dst.insert(dst.end(), pk.list.begin(), pk.list.end());
    delete g_desktops[target_index].thumb;
    g_desktops[target_index].thumb = nullptr;
    taskbar::refresh_now();
}

void restore_all_desktops() {
    std::vector<SavedWindow> all;
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        if (away(w)) reinterpret_cast<std::vector<SavedWindow> *>(p)->push_back({w, true, false, 0});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&all));
    restore_saved_list(all);
}

void follow(HWND w) {
    if (g_switching || g_shown || !w || IsWindowVisible(w) || !away(w)) return;
    // As the windows of a desktop are hidden, each gives the front to the next one, and is there for a moment. One that stays there has asked for it.
    for (int i = 0; i < 10; ++i, Sleep(10))
        if (GetForegroundWindow() != w || IsWindowVisible(w)) return;
    for (int i = 0; i < static_cast<int>(g_desktops.size()); ++i) {
        if (i == g_current || std::none_of(g_desktops[i].hidden.begin(), g_desktops[i].hidden.end(), [&](const SavedWindow &s) { return s.window == w; })) continue;
        switch_desktop(i);
        SetForegroundWindow(w);
        return;
    }
}

// ---- Window & wallpaper capture -----------------------------------------------------------------

// PrintWindow has the program paint the window again, and waits for it however long that takes. The taskbar must not: this is done by a thread of
// its own, which is left alone when it is late.
struct Print {
    Print(HWND w, int width, int height) : window(w), picture(width, height) { ++running; }
    ~Print() {
        CloseHandle(done);
        --running;
    }
    HWND window;
    Canvas picture;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    static std::atomic<int> running;
};
std::atomic<int> Print::running;

static std::shared_ptr<Print> print(HWND w, int width, int height, DWORD wait) {
    if (Print::running >= 4) return nullptr;  // programs that hang: each has one of them
    auto job = std::make_shared<Print>(w, width, height);
    auto *theirs = new std::shared_ptr<Print>(job);
    HANDLE t = CreateThread(nullptr, 0, [](void *p) -> DWORD {
        std::unique_ptr<std::shared_ptr<Print>> job(static_cast<std::shared_ptr<Print> *>(p));
        (*job)->ok = PrintWindow((*job)->window, (*job)->picture.dc, PW_RENDERFULLCONTENT);
        GdiFlush();
        SetEvent((*job)->done);
        return 0;
    }, theirs, 0, nullptr);
    if (!t) return delete theirs, nullptr;
    CloseHandle(t);
    return WaitForSingleObject(job->done, wait) == WAIT_OBJECT_0 && job->ok ? job : nullptr;
}

// What the window looks like, small. What Direct3D and DirectComposition show is only in the picture that PrintWindow makes; the window's own, which
// is there at once, does for a program that is busy, and for all after `until`.
Canvas *capture(HWND w, int max_w, int max_h, ULONGLONG until) {
    RECT r;
    // Some programs have an empty window on the taskbar, and the one to look at belongs to it.
    if (GetWindowRect(w, &r) && (r.right <= r.left || r.bottom <= r.top)) w = GetLastActivePopup(w);
    if (!w || IsIconic(w) || !GetWindowRect(w, &r) || r.right <= r.left || r.bottom <= r.top) return nullptr;
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    if (max_w <= 0 || max_h <= 0) return nullptr;
    int cw = max_w, ch = MulDiv(wh, max_w, ww);
    if (ch > max_h) ch = max_h, cw = std::max(1, MulDiv(ww, max_h, wh));
    auto *c = new Canvas(cw, std::max(1, ch));

    DWORD_PTR alive = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < until && SendMessageTimeoutW(w, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 40, &alive))
        if (auto full = print(w, ww, wh, static_cast<DWORD>(std::min<ULONGLONG>(until - now, 150)))) {
            StretchBlt(c->dc, 0, 0, cw, c->height, full->picture.dc, 0, 0, ww, wh, SRCCOPY);
            return c;
        }
    if (HDC from = GetWindowDC(w)) {
        StretchBlt(c->dc, 0, 0, cw, c->height, from, 0, 0, ww, wh, SRCCOPY);
        ReleaseDC(w, from);
    }
    return c;
}

// The wallpaper is read and made small only when it is another one: that takes a while.
void forget_wallpaper() {
    delete g_wall_thumb;
    g_wall_thumb = nullptr;
}

static void ensure_wall_thumb() {
    const int tw = px(152), th = px(86);
    if (g_wall_thumb && g_wall_thumb->width == tw && g_wall_thumb->height == th) return;
    delete g_wall_thumb;
    g_wall_thumb = wallpaper::thumbnail(tw, th);
}

static Canvas *compose_desktop_thumb(const std::vector<Entry> &entries) {
    ensure_wall_thumb();
    if (!g_wall_thumb) return nullptr;
    const int tw = g_wall_thumb->width, th = g_wall_thumb->height;
    auto *c = new Canvas(tw, th);
    BitBlt(c->dc, 0, 0, tw, th, g_wall_thumb->dc, 0, 0, SRCCOPY);
    RECT work = ui::work_area();
    const int sw = std::max<int>(1, work.right - work.left);
    const int sh = std::max<int>(1, work.bottom - work.top);
    SetStretchBltMode(c->dc, HALFTONE);
    SetBrushOrgEx(c->dc, 0, 0, nullptr);
    // EnumWindows yields top-to-bottom z-order; paint in reverse (back-to-front).
    for (size_t i = entries.size(); i-- > 0;) {
        const Entry &e = entries[i];
        if (!e.picture || !IsWindow(e.window) || IsIconic(e.window)) continue;
        RECT wr{};
        if (!GetWindowRect(e.window, &wr) || wr.right <= wr.left || wr.bottom <= wr.top) continue;
        int dx = MulDiv(wr.left - work.left, tw, sw);
        int dy = MulDiv(wr.top - work.top, th, sh);
        int dw = std::max(4, MulDiv(wr.right - wr.left, tw, sw));
        int dh = std::max(4, MulDiv(wr.bottom - wr.top, th, sh));
        StretchBlt(c->dc, dx, dy, dw, dh, e.picture->dc, 0, 0, e.picture->width, e.picture->height, SRCCOPY);
    }
    return c;
}

static void snapshot_current_desktop(bool use_existing_entries) {
    if (g_current < 0 || g_current >= static_cast<int>(g_desktops.size())) return;
    delete g_desktops[g_current].thumb;
    g_desktops[g_current].thumb = nullptr;
    if (use_existing_entries) {
        if (!g_all.empty()) g_desktops[g_current].thumb = compose_desktop_thumb(g_all);
        return;
    }
    // Hotkey desktop switch (Task View not open): capture visible non-minimized windows on this desktop.
    struct Some {
        std::vector<Entry> list;
        ULONGLONG until;
    } some{{}, GetTickCount64() + 200};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        if (!taskbar::on_taskbar(w) || IsIconic(w)) return TRUE;
        auto &some = *reinterpret_cast<Some *>(p);
        some.list.push_back({w, L"", nullptr, capture(w, px(152), px(86), some.until)});
        return some.list.size() < 12;
    }, reinterpret_cast<LPARAM>(&some));
    std::vector<Entry> &temp = some.list;
    if (!temp.empty()) g_desktops[g_current].thumb = compose_desktop_thumb(temp);
    for (Entry &e : temp) delete e.picture;
}

// The largest size with which all windows are on the screen, above the desktops: a phone on its side has room for one row of large ones.
static void fit_tiles(int n) {
    const RECT work = ui::work_area();
    const int room_w = work.right - work.left - px(48), room_h = work.bottom - work.top - px(24) - px(16) - (g_held ? 0 : deskbar_height());
    for (g_tile = px(216); ; g_tile -= px(8)) {
        g_columns = std::clamp(room_w / g_tile, 1, std::max(1, std::min(n, g_tile == px(216) ? 6 : 8)));
        if ((n + g_columns - 1) / g_columns * tile_height() <= room_h || g_tile <= px(112)) return;
    }
}

static void collect() {
    for (Entry &e : g_all) delete e.picture;
    g_all.clear();
    EnumWindows([](HWND w, LPARAM) -> BOOL {
        if (!taskbar::on_taskbar(w)) return TRUE;
        wchar_t title[128] = L"";
        InternalGetWindowText(w, title, 128);
        g_all.push_back({w, title, taskbar::icon_of(w), nullptr});
        return g_all.size() < 24;
    }, 0);
    fit_tiles(static_cast<int>(g_all.size()));
    const ULONGLONG until = GetTickCount64() + (g_held ? 150 : 400);  // Alt+Tab is for a moment only
    for (Entry &e : g_all) e.picture = capture(e.window, tile_width() - px(24), tile_height() - px(52), until);
}

// ---- Desktop strip layout & rendering -----------------------------------------------------------

struct DeskLayout {
    int bar_w, bar_h;
    int card_w, card_h, gap, label_h, top_pad;
    int slots;
    bool has_add;
    int start_x;
};

static DeskLayout desk_layout() {
    RECT work = ui::work_area();
    DeskLayout l{};
    l.bar_w = work.right - work.left;
    l.bar_h = deskbar_height();
    l.has_add = static_cast<int>(g_desktops.size()) < kMaxDesktops;
    l.slots = static_cast<int>(g_desktops.size()) + (l.has_add ? 1 : 0);
    l.gap = l.bar_w < px(600) ? px(8) : px(16);
    l.label_h = px(20);
    l.top_pad = px(8);
    int max_cw = (l.bar_w - px(24) - (l.slots - 1) * l.gap) / std::max(1, l.slots);
    l.card_w = std::clamp(max_cw, px(40), px(152));
    l.card_h = std::min(px(86), std::max(px(40), MulDiv(l.card_w, 9, 16)));
    int total_w = l.slots * l.card_w + (l.slots - 1) * l.gap;
    l.start_x = (l.bar_w - total_w) / 2;
    return l;
}

static RECT desk_card_rect(const DeskLayout &l, int slot) {
    int x = l.start_x + slot * (l.card_w + l.gap);
    int y = l.top_pad + l.label_h + px(2);
    return {x, y, x + l.card_w, y + l.card_h};
}

static RECT desk_close_rect(const DeskLayout &l, int slot) {
    if (l.card_w < px(80) && slot != g_current) return {};  // a finger that wants to go there would close it
    RECT r = desk_card_rect(l, slot);
    return {r.right - px(24), r.top + px(4), r.right - px(4), r.top + px(24)};
}

static std::vector<HICON> desktop_icons(int d) {
    std::vector<HICON> icons;
    if (d == g_current) {
        for (const Entry &e : g_all) {
            if (e.icon) icons.push_back(e.icon);
            if (icons.size() >= 4) break;
        }
    } else if (d >= 0 && d < static_cast<int>(g_desktops.size())) {
        for (const SavedWindow &s : g_desktops[d].hidden) {
            if (!s.taskbar_item || !IsWindow(s.window)) continue;
            icons.push_back(taskbar::icon_of(s.window));
            if (icons.size() >= 4) break;
        }
    }
    return icons;
}

static bool desktop_has_windows(int d) {
    if (d == g_current) return !g_all.empty();
    if (d < 0 || d >= static_cast<int>(g_desktops.size())) return false;
    for (const SavedWindow &s : g_desktops[d].hidden)
        if (s.taskbar_item && IsWindow(s.window)) return true;
    return false;
}

static void draw_deskbar() {
    if (!g_deskbar || g_held) return;
    prune_desktops();
    ensure_wall_thumb();
    snapshot_current_desktop(true);
    const DeskLayout l = desk_layout();
    const COLORREF bg = ui::kPanel, card_bg = ui::kHover, card_hot = ui::kActive;

    Canvas c(l.bar_w, l.bar_h);
    c.fill({0, 0, l.bar_w, l.bar_h}, bg);
    c.fill({0, 0, l.bar_w, 1}, ui::kBorder);

    const int n_desks = static_cast<int>(g_desktops.size());
    for (int i = 0; i < l.slots; ++i) {
        RECT cr = desk_card_rect(l, i);
        RECT lr{cr.left, l.top_pad, cr.right, l.top_pad + l.label_h};
        const bool is_add = i >= n_desks;
        const bool active = !is_add && i == g_current;
        const bool hot = i == g_desk_hover;

        if (!is_add) {
            wchar_t label[64];
            if (l.card_w < px(80)) wsprintfW(label, L"%d", g_desktops[i].number);
            else wsprintfW(label, L"%s %d", text_of(Text::Desktop), g_desktops[i].number);
            c.text(label, lr, ui::kText, ui::font(12, active));

            if (active) {
                c.round({cr.left - px(2), cr.top - px(2), cr.right + px(2), cr.bottom + px(2)}, px(7), ui::kAccent);
            } else if (hot) {
                c.round({cr.left - px(1), cr.top - px(1), cr.right + px(1), cr.bottom + px(1)}, px(6), ui::kFaint);
            }
            c.round(cr, px(5), card_bg);

            // Distinct preview per desktop: empty desktop always shows pure wallpaper; occupied desktop shows its own snapshot.
            const bool has_wins = desktop_has_windows(i);
            Canvas *src_thumb = (has_wins && g_desktops[i].thumb) ? g_desktops[i].thumb : g_wall_thumb;
            if (src_thumb) {
                int iw = cr.right - cr.left - px(4), ih = cr.bottom - cr.top - px(4);
                SetStretchBltMode(c.dc, HALFTONE);
                SetBrushOrgEx(c.dc, 0, 0, nullptr);
                StretchBlt(c.dc, Canvas::from_right ? l.bar_w - (cr.left + px(2)) - iw : cr.left + px(2),
                           cr.top + px(2), iw, ih, src_thumb->dc, 0, 0, src_thumb->width, src_thumb->height, SRCCOPY);
            }

            // Show mini icons of open apps belonging to this desktop.
            std::vector<HICON> icons = desktop_icons(i);
            const size_t room = static_cast<size_t>(std::max(0, static_cast<int>(cr.right - cr.left) - px(20)) / px(17));
            if (icons.size() > room) icons.resize(room);
            if (!icons.empty()) {
                int side = px(14), pad = px(4), gap = px(3);
                int pill_w = pad * 2 + static_cast<int>(icons.size()) * side + static_cast<int>(icons.size() - 1) * gap;
                int pill_h = side + pad * 2;
                RECT pill{cr.left + px(6), cr.bottom - px(6) - pill_h, cr.left + px(6) + pill_w, cr.bottom - px(6)};
                c.round(pill, px(4), bg, 210);
                for (size_t k = 0; k < icons.size(); ++k)
                    c.icon(icons[k], pill.left + pad + static_cast<int>(k) * (side + gap), pill.top + pad, side);
            }

            if (n_desks > 1) {
                RECT xr = desk_close_rect(l, i);
                if (xr.right <= xr.left) {
                    // it has none
                } else if (i == g_desk_close_hover) {
                    c.round(xr, px(4), RGB(196, 43, 28));
                    c.symbol(0xE711, xr, RGB(255, 255, 255), 9);
                } else if (hot) {
                    c.round(xr, px(4), bg, 200);
                    c.symbol(0xE711, xr, ui::kText, 9);
                } else {
                    c.round(xr, px(4), bg, 140);
                    c.symbol(0xE711, xr, ui::kFaint, 9);
                }
            }

            if (active) {
                int mid = (cr.left + cr.right) / 2, pw = px(28);
                c.round({mid - pw / 2, cr.bottom + px(6), mid + pw / 2, cr.bottom + px(9)}, px(2), ui::kAccent);
            }
        } else {
            c.text(text_of(Text::NewDesktop), lr, ui::kText, ui::font(12));
            c.round(cr, px(6), hot ? card_hot : card_bg, hot ? 235 : 195);
            c.symbol(0xE710, cr, ui::kText, 16);
        }
    }

    c.opaque({0, 0, l.bar_w, l.bar_h});
    RECT work = ui::work_area();
    c.show(g_deskbar, work.left, work.bottom - l.bar_h, 232);
}

static void draw_windows() {
    if (g_all.empty()) {
        ShowWindow(g_window, SW_HIDE);
        return;
    }
    RECT work = ui::work_area();
    const int n = static_cast<int>(g_all.size()), avail_h = work.bottom - work.top - (g_held ? 0 : deskbar_height());
    fit_tiles(n);
    int w = px(24) + g_columns * tile_width(), h = px(24) + (n + g_columns - 1) / g_columns * tile_height();
    Canvas c(w, h);
    c.fill({0, 0, w, h}, ui::kPanel);
    for (int i = 0; i < n; i++) {
        const Entry &e = g_all[i];
        RECT r = tile(i);
        RECT card{r.left + px(4), r.top + px(4), r.right - px(4), r.bottom - px(4)};
        if (i == g_selected) {
            c.round({r.left + px(2), r.top + px(2), r.right - px(2), r.bottom - px(2)}, px(8), ui::kAccent);
            c.round(card, px(6), ui::kHover);
        } else {
            c.round(card, px(6), ui::kHover, 140);
        }
        c.icon(e.icon, r.left + px(12), r.top + px(12), px(16));
        c.text(e.title.c_str(), {r.left + px(36), r.top + px(8), r.right - px(g_held ? 12 : 40), r.top + px(32)}, ui::kText, ui::font(12));
        if (!g_held) c.symbol(0xE711, close_button(i), ui::kFaint, 10);
        int top = r.top + px(38), room = r.bottom - px(12) - top;
        if (e.picture) {  // it was made for tiles of another size, if the screen has turned since
            int pw = e.picture->width, ph = e.picture->height;
            const int most = tile_width() - px(24);
            if (pw > most) ph = std::max(1, MulDiv(ph, most, pw)), pw = most;
            if (ph > room) pw = std::max(1, MulDiv(pw, room, ph)), ph = room;
            const int x = r.left + (tile_width() - pw) / 2;
            StretchBlt(c.dc, Canvas::from_right ? w - x - pw : x, top + (room - ph) / 2, pw, ph, e.picture->dc, 0, 0, e.picture->width, e.picture->height, SRCCOPY);
        } else
            c.icon(e.icon, r.left + (tile_width() - px(32)) / 2, top + (room - px(32)) / 2, px(32));
    }
    c.panel(px(8), ui::kBorder);
    int top_y = std::max<int>(work.top + px(8), work.top + (avail_h - h) / 2);
    c.show(g_window, (work.left + work.right - w) / 2, top_y);
}

static void draw_all() {
    draw_windows();
    if (!g_held) draw_deskbar();
}

void hide() {
    if (!g_shown) return;
    KillTimer(g_window, kWatch);
    g_shown = false;
    g_desk_hover = -1;
    g_desk_close_hover = -1;
    ShowWindow(g_window, SW_HIDE);
    if (g_deskbar) ShowWindow(g_deskbar, SW_HIDE);
    for (Entry &e : g_all) delete e.picture;
    g_all.clear();
}

static void choose(int i) {
    HWND w = i >= 0 && i < static_cast<int>(g_all.size()) ? g_all[i].window : nullptr;
    hide();
    if (w) taskbar::bring(w);
}

static bool show(bool held) {
    g_held = held;
    collect();
    if (held && g_all.empty()) return false;
    g_shown = true;
    g_selected = 0;
    return true;
}

void step(bool back) {
    if (!g_shown) {
        if (!show(true)) return;
        // From a program's window to the one before it; from the desktop to the first.
        if (GetForegroundWindow() != g_all[0].window) g_selected = back ? 0 : -1;
        SetTimer(g_window, kWatch, 30, nullptr);
    }
    int n = static_cast<int>(g_all.size());
    if (!n) return;
    g_selected = (g_selected + (back ? n - 1 : 1)) % n;
    draw_windows();
    ShowWindow(g_window, SW_SHOWNOACTIVATE);
}

static void present_task_view() {
    draw_all();
    if (!g_all.empty()) {
        ShowWindow(g_window, SW_SHOW);
        ShowWindow(g_deskbar, SW_SHOWNOACTIVATE);
        SetForegroundWindow(g_window);
    } else {
        ShowWindow(g_window, SW_HIDE);
        ShowWindow(g_deskbar, SW_SHOW);
        SetForegroundWindow(g_deskbar);
    }
}

void toggle() {
    if (g_shown) return hide();
    if (!show(false)) return;
    present_task_view();
}

static void window_context_menu(int i, POINT screen_pt) {
    if (i < 0 || i >= static_cast<int>(g_all.size()) || static_cast<int>(g_desktops.size()) <= 1) return;
    HWND target = g_all[i].window;
    HMENU m = ui::popup_menu();
    for (int d = 0; d < static_cast<int>(g_desktops.size()); ++d) {
        if (d == g_current) continue;
        wchar_t label[64];
        wsprintfW(label, L"%s %d", text_of(Text::MoveToDesktop), g_desktops[d].number);
        AppendMenuW(m, MF_STRING, static_cast<UINT>(d + 1), label);
    }
    g_in_menu = true;
    SetForegroundWindow(g_window);
    UINT cmd = TrackPopupMenu(m, Canvas::menu(TPM_RETURNCMD), screen_pt.x, screen_pt.y, 0, g_window, nullptr);
    DestroyMenu(m);
    g_in_menu = false;
    if (cmd >= 1 && cmd <= static_cast<UINT>(g_desktops.size())) {
        move_window_to_desktop(target, static_cast<int>(cmd - 1));
        collect();
        g_selected = 0;
        present_task_view();
    }
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (g_shown && g_held && !(GetAsyncKeyState(VK_MENU) & 0x8000)) choose(g_selected);
            return 0;
        case WM_ACTIVATE: {
            HWND other = reinterpret_cast<HWND>(lp);
            if (LOWORD(wp) == WA_INACTIVE && g_shown && !g_held && !g_in_menu && !g_switching && other != g_deskbar) hide();
            return 0;
        }
        case WM_LBUTTONUP: {
            const POINT p = Canvas::pointer(w, lp);
            for (int i = 0; i < static_cast<int>(g_all.size()); i++) {
                RECT r = tile(i), x = close_button(i);
                if (!PtInRect(&r, p)) continue;
                if (g_held || !PtInRect(&x, p)) {
                    choose(i);
                    return 0;
                }
                PostMessageW(g_all[i].window, WM_SYSCOMMAND, SC_CLOSE, 0);
                delete g_all[i].picture;
                g_all.erase(g_all.begin() + i);
                g_selected = 0;
                if (g_all.empty() && g_held) hide();
                else present_task_view();
                return 0;
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (g_held) return 0;
            const POINT p = Canvas::pointer(w, lp);
            for (int i = 0; i < static_cast<int>(g_all.size()); i++) {
                RECT r = tile(i);
                if (PtInRect(&r, p)) {
                    window_context_menu(i, Canvas::on_screen(w, p));
                    return 0;
                }
            }
            return 0;
        }
        case WM_KEYDOWN: {
            int n = static_cast<int>(g_all.size()), by = 0;
            if (wp == VK_ESCAPE) return hide(), 0;
            if (wp == VK_RETURN || wp == VK_SPACE) return n ? choose(g_selected) : hide(), 0;
            if (wp == VK_LEFT) by = Canvas::from_right ? 1 : -1;
            if (wp == VK_RIGHT) by = Canvas::from_right ? -1 : 1;
            if (wp == VK_TAB) by = 1;
            if (wp == VK_UP) by = -g_columns;
            if (wp == VK_DOWN) by = g_columns;
            if (by && n) {
                g_selected = std::clamp(g_selected + by, 0, n - 1);
                draw_windows();
            }
            return 0;
        }
        case WM_CLOSE: hide(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void fit() {
    if (g_shown) draw_all();
}

static LRESULT CALLBACK deskbar_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_ACTIVATE: {
            HWND other = reinterpret_cast<HWND>(lp);
            if (LOWORD(wp) == WA_INACTIVE && g_shown && !g_held && !g_in_menu && !g_switching && other != g_window) hide();
            return 0;
        }
        case WM_MOUSEMOVE: {
            const DeskLayout l = desk_layout();
            const int n_desks = static_cast<int>(g_desktops.size());
            int hov = -1, chov = -1;
            for (int i = 0; i < l.slots; ++i) {
                RECT cr = desk_card_rect(l, i);
                if (!PtInRect(&cr, p)) continue;
                hov = i;
                if (i < n_desks && n_desks > 1) {
                    RECT xr = desk_close_rect(l, i);
                    if (PtInRect(&xr, p)) chov = i;
                }
                break;
            }
            if (hov != g_desk_hover || chov != g_desk_close_hover) {
                g_desk_hover = hov;
                g_desk_close_hover = chov;
                draw_deskbar();
            }
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_desk_hover != -1 || g_desk_close_hover != -1) {
                g_desk_hover = -1;
                g_desk_close_hover = -1;
                draw_deskbar();
            }
            return 0;
        case WM_LBUTTONUP: {
            const DeskLayout l = desk_layout();
            const int n_desks = static_cast<int>(g_desktops.size());
            for (int i = 0; i < l.slots; ++i) {
                RECT cr = desk_card_rect(l, i);
                if (!PtInRect(&cr, p)) continue;
                if (i >= n_desks) {
                    add_desktop(true);
                    collect();
                    g_selected = 0;
                    present_task_view();
                    return 0;
                }
                if (n_desks > 1) {
                    RECT xr = desk_close_rect(l, i);
                    if (PtInRect(&xr, p)) {
                        close_desktop(i);
                        collect();
                        g_selected = 0;
                        present_task_view();
                        return 0;
                    }
                }
                if (i != g_current) switch_desktop(i);
                hide();
                return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) return hide(), 0;
            return 0;
        case WM_CLOSE: hide(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void init() {
    g_desktops = {{1, {}, nullptr}};
    g_current = 0;
    g_next_number = 2;
    g_window = ui::popup(L"PntSwitcher", proc);
    g_deskbar = ui::popup(L"PntDesktops", deskbar_proc);
    restore_all_desktops();  // of a shell before this one, which has ended unexpectedly
}

}
