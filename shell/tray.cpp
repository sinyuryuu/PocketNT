#include "tray.hpp"

#include "taskbar.hpp"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using ui::px;

namespace tray {

// What Shell_NotifyIcon sends, whatever the size of the program's own structure: handles and all in
// 32 bits each.
struct Wire {
    DWORD signature, message;
    struct {
        DWORD size, window, id, flags, callback, icon;
        wchar_t tip[128];
        DWORD state, state_mask;
        wchar_t info[256];
        DWORD version;
        wchar_t title[64];
        DWORD info_flags;
        GUID guid;
        DWORD balloon_icon;
    } data;
};
static constexpr DWORD kSignature = 0x34753423;

// And Shell_NotifyIconGetRect, which asks for the size (2), then for the place (1).
struct Where {
    DWORD signature, what, size, unused, window, id;
    GUID guid;
};

struct Icon {
    HWND window;
    UINT id, callback, version;
    GUID guid;
    HICON icon;
    std::wstring tip;
    bool hidden;
};
static std::vector<Icon> g_icons;

struct Note {
    std::wstring title, text;
    SYSTEMTIME at;
    HICON icon;
    HWND window;
    UINT id;
    GUID guid;
};
static std::vector<Note> g_notes;  // the newest last
static int g_unread;

static HWND g_toast, g_list, g_overflow;
static bool g_list_shown, g_overflow_shown;
static int g_shown_ms;
static ULONGLONG g_toast_opened;
static bool g_toast_there, g_toast_sliding;  // drawn at its place; the timer is the fast one
static constexpr UINT_PTR kTick = 1;

static std::vector<int> visible() {
    std::vector<int> out;
    for (size_t i = 0; i < g_icons.size(); i++)
        if (!g_icons[i].hidden && g_icons[i].icon) out.push_back(static_cast<int>(i));
    return out;
}

static bool same(const Icon &i, HWND window, UINT id, const GUID &guid) {
    if (!IsEqualGUID(guid, GUID{})) return IsEqualGUID(i.guid, guid);
    return i.window == window && i.id == id && IsEqualGUID(i.guid, GUID{});
}

// To the program, in the form its version of the interface wants.
static void tell(const Icon &i, UINT msg, POINT at) {
    if (i.version >= NOTIFYICON_VERSION_4) SendNotifyMessageW(i.window, i.callback, MAKEWPARAM(at.x, at.y), MAKELPARAM(msg, i.id));
    else SendNotifyMessageW(i.window, i.callback, i.id, msg);
}

static void tell_about(const Note &n, UINT msg) {
    for (const Icon &i : g_icons)
        if (same(i, n.window, n.id, n.guid)) tell(i, msg, {0, 0});
}

// ---- notifications ------------------------------------------------------------------------------

static int text_height(const wchar_t *text, int width) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ui::font(12));
    RECT r{0, 0, width, 0};
    DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return std::min<int>(r.bottom, px(80));
}

static int note_height(const Note &n, int width) { return px(44) + text_height(n.text.c_str(), width - px(64)) + px(12); }

static void draw_note(Canvas &c, const Note &n, const RECT &r) {
    c.icon(n.icon, r.left + px(16), r.top + px(16), px(24));
    c.text(n.title.c_str(), {r.left + px(52), r.top + px(12), r.right - px(60), r.top + px(36)}, ui::kText, ui::font(13, true));
    c.text(n.text.c_str(), {r.left + px(52), r.top + px(40), r.right - px(12), r.bottom - px(8)}, ui::kFaint, ui::font(12), DT_WORDBREAK);
}

// How far a notification still is from its place, in steps: by the time, not by the ticks, so that it does not stop half way while the taskbar has other work.
static constexpr int kToastSteps = 4, kToastStep = 15;
static int toast_step() {
    return std::max(0, kToastSteps - static_cast<int>(std::min<ULONGLONG>((GetTickCount64() - g_toast_opened) / kToastStep, kToastSteps)));
}

static void draw_toast() {
    if (g_notes.empty()) return;
    const Note &n = g_notes.back();
    int w = px(360), h = std::max(note_height(n, w), px(64));
    Canvas c(w, h);
    c.fill({0, 0, w, h}, ui::kPanel);
    draw_note(c, n, {0, 0, w, h});
    c.symbol(0xE711, {w - px(36), px(8), w - px(8), px(36)}, ui::kFaint, 10);
    c.panel(px(8), ui::kBorder);
    RECT work = ui::work_area();
    const int step = toast_step();
    c.show(g_toast, work.right - px(12) - w + step * px(24), work.bottom - px(12) - h, 255 - step * 50);
    g_toast_there = !step;
}

static void end_toast() {
    KillTimer(g_toast, kTick);
    ShowWindow(g_toast, SW_HIDE);
}

static LRESULT CALLBACK toast_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (!g_toast_there) draw_toast();  // it comes in from the side
            if (!g_toast_there) return 0;
            if (g_toast_sliding) {
                g_toast_sliding = false;
                SetTimer(w, kTick, 250, nullptr);
            } else if ((g_shown_ms += 250) >= 6000) {
                end_toast();
                if (!g_notes.empty()) tell_about(g_notes.back(), NIN_BALLOONTIMEOUT);
            }
            return 0;
        case WM_MOUSEMOVE: g_shown_ms = 0; return 0;
        case WM_LBUTTONUP: {
            RECT r;
            GetClientRect(w, &r);
            const POINT p = Canvas::pointer(w, lp);
            bool closed = p.x > r.right - px(40) && p.y < px(40);
            end_toast();
            if (!g_notes.empty()) tell_about(g_notes.back(), closed ? NIN_BALLOONTIMEOUT : NIN_BALLOONUSERCLICK);
            if (!closed) g_unread = 0, taskbar::changed();
            return 0;
        }
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_CLOSE: return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void notify(const Icon &i, const wchar_t *title, const wchar_t *text, DWORD flags, HICON balloon) {
    if (g_notes.size() >= 20) {
        DestroyIcon(g_notes.front().icon);
        g_notes.erase(g_notes.begin());
    }
    static const PCWSTR kinds[] = {nullptr, IDI_INFORMATION, IDI_WARNING, IDI_ERROR};
    UINT kind = flags & NIIF_ICON_MASK;
    HICON icon = kind == NIIF_USER && balloon ? balloon : kind >= 1 && kind <= 3 ? LoadIconW(nullptr, kinds[kind]) : i.icon;
    Note n{title, text, {}, CopyIcon(icon ? icon : i.icon), i.window, i.id, i.guid};
    GetLocalTime(&n.at);
    g_notes.push_back(n);
    g_unread++;
    g_toast_opened = GetTickCount64();
    g_toast_sliding = true;
    g_shown_ms = 0;
    draw_toast();
    ShowWindow(g_toast, SW_SHOWNOACTIVATE);
    SetTimer(g_toast, kTick, kToastStep, nullptr);
    tell(i, NIN_BALLOONSHOW, {0, 0});
    taskbar::changed();
}

// ---- the list of them + Windows 11 Calendar -----------------------------------------------------

static int g_cal_year, g_cal_month;  // displayed month (1..12)
static int g_cal_hover;              // 0: none, 1: prev month, 2: next month, 3: clear notifications, 4: today header
static RECT g_clear_rect, g_prev_rect, g_next_rect, g_today_rect;

static int days_in_month(int y, int m) {
    static const int kDays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return kDays[m];
}

// Of the first of a month: 0 = Sunday .. 6 = Saturday.
static int first_weekday(int y, int m) {
    static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    const int past = m < 3 ? y - 1 : y;  // the leap day of this year counts from March on
    return ((y - 1) * 365 + past / 4 - past / 100 + past / 400 + before[m - 1] + 1) % 7;
}

// The day that the user's weeks begin with, the same way.
static int week_start() {
    DWORD day = 6;  // the registry counts from Monday
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t *>(&day), sizeof day / sizeof(wchar_t));
    return static_cast<int>((day + 1) % 7);
}

static COLORREF accent_ink() {
    int lum = GetRValue(ui::kAccent) * 299 + GetGValue(ui::kAccent) * 587 + GetBValue(ui::kAccent) * 114;
    return lum > 140000 ? RGB(16, 16, 16) : RGB(255, 255, 255);
}

static std::unique_ptr<Canvas> g_list_frame;
static ULONGLONG g_list_opened;

static void place_list() {
    if (!g_list_shown || !g_list_frame) return;
    const RECT work = ui::work_area();
    ui::slide_panel(*g_list_frame, g_list, work.right - px(12) - g_list_frame->width, work.bottom, g_list_opened);
}

static void draw_list() {
    SYSTEMTIME today{};
    GetLocalTime(&today);
    if (g_cal_year == 0) {
        g_cal_year = today.wYear;
        g_cal_month = today.wMonth;
    }

    // The calendar is under the notifications. A phone that lies on its side has no room for that: it is beside them then.
    const RECT work = ui::work_area();
    const int wide = std::min<int>(px(360), work.right - work.left - px(24)), most = work.bottom - work.top - px(24), cal_h = px(286);
    const bool beside = most < cal_h + px(140) && work.right - work.left >= 2 * wide + px(24);
    const int w = beside ? 2 * wide : wide, notif_max = beside ? most : std::max(px(96), most - cal_h);

    int notif_h = px(48);
    size_t first = g_notes.size();
    while (first > 0 && notif_h + note_height(g_notes[first - 1], wide - px(16)) + px(8) <= notif_max) {
        notif_h += note_height(g_notes[--first], wide - px(16)) + px(8);
    }
    if (g_notes.empty()) notif_h += px(46);

    const int total_h = std::min(most, beside ? std::max(notif_h, cal_h) : notif_h + cal_h);
    const int cal_top = beside ? 0 : total_h - cal_h, cal_left = w - wide, notif_end = beside ? total_h : cal_top;

    g_list_frame = std::make_unique<Canvas>(w, total_h);
    Canvas &c = *g_list_frame;
    c.fill({0, 0, w, total_h}, ui::kPanel);

    c.text(ui::word(ui::Word::Notifications), {px(18), px(8), wide - px(58), px(42)}, ui::kText, ui::font(13, true));
    g_clear_rect = g_notes.empty() ? RECT{} : RECT{wide - px(46), px(10), wide - px(12), px(40)};
    if (g_notes.empty()) {
        c.text(ui::word(ui::Word::NoNotifications), {0, px(44), wide, notif_end - px(8)}, ui::kFaint, ui::font(12), DT_CENTER);
    } else {
        if (g_cal_hover == 3) c.round(g_clear_rect, px(6), ui::kHover);
        c.symbol(0xE74D, g_clear_rect, ui::kText, 14);
        int y = px(46);
        for (size_t i = g_notes.size(); i-- > first;) {
            const Note &n = g_notes[i];
            int nh = note_height(n, wide - px(16));
            if (y + nh > notif_end - px(2)) break;
            RECT r{px(8), y, wide - px(8), y + nh};
            c.round(r, px(6), ui::kHover);
            draw_note(c, n, r);
            wchar_t time[20];
            GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &n.at, nullptr, time, 20);
            c.text(time, {r.right - px(64), r.top + px(12), r.right - px(12), r.top + px(36)}, ui::kFaint, ui::font(11), DT_RIGHT);
            y = r.bottom + px(8);
        }
    }

    if (beside) c.fill({wide, 0, wide + 1, total_h}, ui::kBorder);
    else c.fill({0, cal_top, w, cal_top + 1}, ui::kBorder);

    // Calendar header: full date ("Friday, January 1") — click returns to today's month
    wchar_t full_date[96] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &today, nullptr, full_date, 96, nullptr);
    g_today_rect = {cal_left + px(10), cal_top + px(6), w - px(10), cal_top + px(38)};
    if (g_cal_hover == 4) c.round(g_today_rect, px(6), ui::kHover);
    c.text(full_date, {cal_left + px(18), cal_top + px(10), w - px(18), cal_top + px(36)}, ui::kText, ui::font(13));
    c.fill({cal_left, cal_top + px(42), w, cal_top + px(42) + 1}, ui::kBorder);

    // Month & Year row + Prev/Next month arrows
    SYSTEMTIME shown_month = today;
    shown_month.wYear = static_cast<WORD>(g_cal_year);
    shown_month.wMonth = static_cast<WORD>(g_cal_month);
    shown_month.wDay = 1;
    wchar_t month_title[64] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_YEARMONTH, &shown_month, nullptr, month_title, 64, nullptr);
    if (!month_title[0]) wsprintfW(month_title, L"%04d-%02d", g_cal_year, g_cal_month);
    c.text(month_title, {cal_left + px(18), cal_top + px(48), w - px(92), cal_top + px(80)}, ui::kText, ui::font(13, true));

    g_prev_rect = {w - px(82), cal_top + px(50), w - px(50), cal_top + px(78)};
    g_next_rect = {w - px(46), cal_top + px(50), w - px(14), cal_top + px(78)};
    if (g_cal_hover == 1) c.round(g_prev_rect, px(6), ui::kHover);
    if (g_cal_hover == 2) c.round(g_next_rect, px(6), ui::kHover);
    c.symbol(0xE70E, g_prev_rect, ui::kText, 11);  // ChevronUp (prev month)
    c.symbol(0xE70D, g_next_rect, ui::kText, 11);  // ChevronDown (next month)

    // The days of the week, from the one that the user's weeks begin with
    const int grid_x = cal_left + px(14), cell_w = (wide - 2 * px(14)) / 7, begins = week_start();
    const int wd_y = cal_top + px(84), wd_h = px(24);
    static const LCTYPE kDayNames[7] = {
        LOCALE_SSHORTESTDAYNAME7, LOCALE_SSHORTESTDAYNAME1, LOCALE_SSHORTESTDAYNAME2,
        LOCALE_SSHORTESTDAYNAME3, LOCALE_SSHORTESTDAYNAME4, LOCALE_SSHORTESTDAYNAME5,
        LOCALE_SSHORTESTDAYNAME6,
    };
    static const wchar_t *kFallbackDays[7] = {L"Su", L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa"};
    for (int col = 0; col < 7; ++col) {
        wchar_t dn[16] = L"";
        if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, kDayNames[(begins + col) % 7], dn, 16)) lstrcpynW(dn, kFallbackDays[(begins + col) % 7], 16);
        c.text(dn, {grid_x + col * cell_w, wd_y, grid_x + (col + 1) * cell_w, wd_y + wd_h},
               ui::kText, ui::font(11, true), DT_CENTER);
    }

    // 6-row x 7-col day matrix
    const int first_dow = (first_weekday(g_cal_year, g_cal_month) - begins + 7) % 7;
    const int cur_days = days_in_month(g_cal_year, g_cal_month);
    const int prev_m = g_cal_month == 1 ? 12 : g_cal_month - 1;
    const int prev_y = g_cal_month == 1 ? g_cal_year - 1 : g_cal_year;
    const int prev_days = days_in_month(prev_y, prev_m);
    const int grid_y = wd_y + wd_h + px(2), cell_h = px(28);
    const COLORREF today_fg = accent_ink();

    for (int idx = 0; idx < 42; ++idx) {
        int row = idx / 7, col = idx % 7;
        int day_num = idx - first_dow + 1;
        bool in_month = true;
        if (day_num < 1) {
            day_num += prev_days;
            in_month = false;
        } else if (day_num > cur_days) {
            day_num -= cur_days;
            in_month = false;
        }
        RECT cell{grid_x + col * cell_w, grid_y + row * cell_h, grid_x + (col + 1) * cell_w, grid_y + (row + 1) * cell_h};
        const bool is_today = in_month && g_cal_year == today.wYear && g_cal_month == today.wMonth && day_num == today.wDay;
        if (is_today) {
            int r = px(13), cx = (cell.left + cell.right) / 2, cy = (cell.top + cell.bottom) / 2;
            c.round({cx - r, cy - r, cx + r, cy + r}, r, ui::kAccent);
        }
        wchar_t dstr[8];
        wsprintfW(dstr, L"%d", day_num);
        c.text(dstr, cell, is_today ? today_fg : (in_month ? ui::kText : ui::kFaint),
               ui::font(12, is_today), DT_CENTER);
    }

    c.panel(px(8), ui::kBorder);
    place_list();
}

static void step_month(int delta) {
    if ((delta < 0 && g_cal_year <= 1601) || (delta > 0 && g_cal_year >= 9999)) return;  // Windows has no names for the months beyond
    g_cal_month += delta;
    if (g_cal_month < 1) {
        g_cal_month = 12;
        g_cal_year--;
    } else if (g_cal_month > 12) {
        g_cal_month = 1;
        g_cal_year++;
    }
    draw_list();
}

static void hide_list() {
    g_list_shown = false;
    KillTimer(g_list, kTick);
    g_list_frame.reset();
    g_cal_hover = 0;
    ShowWindow(g_list, SW_HIDE);
}

static LRESULT CALLBACK list_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_TIMER:
            if (wp == kTick) {
                if (GetTickCount64() - g_list_opened >= ui::kSlideTime) KillTimer(w, kTick);
                place_list();
            }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) hide_list();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) hide_list();
            return 0;
        case WM_MOUSEMOVE: {
            int h = PtInRect(&g_prev_rect, p) ? 1
                  : PtInRect(&g_next_rect, p) ? 2
                  : PtInRect(&g_clear_rect, p) ? 3
                  : PtInRect(&g_today_rect, p) ? 4 : 0;
            if (h != g_cal_hover) {
                g_cal_hover = h;
                draw_list();
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
                TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_cal_hover != 0) {
                g_cal_hover = 0;
                draw_list();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            step_month(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (PtInRect(&g_prev_rect, p)) {
                step_month(-1);
            } else if (PtInRect(&g_next_rect, p)) {
                step_month(1);
            } else if (PtInRect(&g_today_rect, p)) {
                SYSTEMTIME today{};
                GetLocalTime(&today);
                if (g_cal_year != today.wYear || g_cal_month != today.wMonth) {
                    g_cal_year = today.wYear;
                    g_cal_month = today.wMonth;
                    draw_list();
                }
            } else if (PtInRect(&g_clear_rect, p)) {
                for (Note &n : g_notes) DestroyIcon(n.icon);
                g_notes.clear();
                draw_list();
            }
            return 0;
        }
        case WM_CLOSE: hide_list(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void toggle_list() {
    if (g_list_shown) return hide_list();
    SYSTEMTIME today{};
    GetLocalTime(&today);
    g_cal_year = today.wYear;
    g_cal_month = today.wMonth;
    g_cal_hover = 0;
    g_list_shown = true;
    g_unread = 0;
    end_toast();
    g_list_opened = GetTickCount64();
    draw_list();
    ShowWindow(g_list, SW_SHOW);
    SetForegroundWindow(g_list);
    if (g_list_shown) SetTimer(g_list, kTick, ui::kSlideTick, nullptr);
    taskbar::changed();
}

int unread() { return g_unread; }

// ---- the icons behind the arrow -----------------------------------------------------------------

static constexpr int kOnBar = 2, kColumns = 5;
static POINT g_corner;    // of the window
static int g_hover = -1;  // among all icons
static bool g_clicked;    // as on the taskbar: no tip then

int on_bar() { return std::min(count(), kOnBar); }
bool overflow_shown() { return g_overflow_shown; }

static RECT cell(int i) {
    i -= on_bar();
    int side = px(40), x = px(8) + i % kColumns * side, y = px(8) + i / kColumns * side;
    return {x, y, x + side, y + side};
}

static int cell_at(POINT p) {
    for (int i = on_bar(); i < count(); i++) {
        RECT r = cell(i);
        if (PtInRect(&r, p)) return i;
    }
    return -1;
}

static void hide_overflow() {
    g_overflow_shown = false;
    g_hover = -1;
    taskbar::hide_tip();
    ShowWindow(g_overflow, SW_HIDE);
    taskbar::changed();
}

static void draw_overflow() {
    const int all = count(), n = all - on_bar();
    if (n <= 0) return hide_overflow();
    RECT work = ui::work_area();
    int w = px(16) + std::min(n, kColumns) * px(40), h = cell(all - 1).bottom + px(8), side = px(16);
    Canvas c(w, h);
    c.fill({0, 0, w, h}, ui::kPanel);
    for (int i = on_bar(); i < all; i++) {
        RECT r = cell(i);
        if (i == g_hover) c.round({r.left + px(2), r.top + px(2), r.right - px(2), r.bottom - px(2)}, px(4), ui::kHover);
        c.icon(icon(i), (r.left + r.right - side) / 2, (r.top + r.bottom - side) / 2, side);
    }
    c.panel(px(8), ui::kBorder);
    g_corner = {std::clamp<int>(taskbar::arrow() - w / 2, work.left + px(12), work.right - px(12) - w), work.bottom - px(12) - h};
    c.show(g_overflow, g_corner.x, g_corner.y);
}

static LRESULT CALLBACK overflow_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && g_overflow_shown) hide_overflow();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) hide_overflow();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
            taskbar::hide_tip();
            g_clicked = true;
            [[fallthrough]];
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: mouse(cell_at(p), msg, Canvas::on_screen(w, p)); return 0;
        case WM_MOUSEMOVE: {
            const int at = cell_at(p);
            mouse(at, msg, Canvas::on_screen(w, p));
            if (at != g_hover) {
                g_hover = at;
                g_clicked = false;
                taskbar::hide_tip();
                draw_overflow();
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_HOVER, w, 500};
                TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_MOUSEHOVER:
            if (!g_clicked && g_hover >= on_bar() && g_hover < count()) {
                const RECT r = cell(g_hover);
                taskbar::show_tip(tip(g_hover), g_corner.x + (r.left + r.right) / 2, g_corner.y + r.top);
            }
            return 0;
        case WM_MOUSELEAVE:
            g_hover = -1;
            taskbar::hide_tip();
            if (g_overflow_shown) draw_overflow();
            return 0;
        case WM_CLOSE: hide_overflow(); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void toggle_overflow() {
    if (g_overflow_shown) return hide_overflow();
    g_overflow_shown = true;
    draw_overflow();
    ShowWindow(g_overflow, SW_SHOW);
    SetForegroundWindow(g_overflow);
}

// On the screen; behind the arrow only while they are shown there.
static RECT place_of(int i) {
    if (!g_overflow_shown || i < on_bar()) return taskbar::tray_rect(i);
    RECT r = cell(i), all;
    GetClientRect(g_overflow, &all);
    if (Canvas::from_right) r = {all.right - r.right, r.top, all.right - r.left, r.bottom};
    MapWindowPoints(g_overflow, nullptr, reinterpret_cast<POINT *>(&r), 2);
    return r;
}

// ---- icons --------------------------------------------------------------------------------------

static HWND wide(DWORD h) { return reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(h))); }
static HICON wide_icon(DWORD h) { return reinterpret_cast<HICON>(static_cast<LONG_PTR>(static_cast<LONG>(h))); }

static LRESULT change(const Wire &m) {
    const auto &d = m.data;
    GUID guid = d.flags & NIF_GUID ? d.guid : GUID{};
    auto it = std::find_if(g_icons.begin(), g_icons.end(), [&](const Icon &i) { return same(i, wide(d.window), d.id, guid); });
    if (m.message == NIM_ADD) {
        if (it != g_icons.end()) return FALSE;
        g_icons.push_back({wide(d.window), d.id, 0, 0, guid, nullptr, L"", false});
        it = g_icons.end() - 1;
    } else if (it == g_icons.end()) {
        return FALSE;
    }
    switch (m.message) {
        case NIM_DELETE:
            if (!g_notes.empty() && g_notes.back().window == it->window) end_toast();
            if (it->icon) DestroyIcon(it->icon);
            g_icons.erase(it);
            break;
        case NIM_SETVERSION: it->version = d.version; return TRUE;
        case NIM_ADD:
        case NIM_MODIFY:
            if (d.flags & NIF_MESSAGE) it->callback = d.callback;
            if (d.flags & NIF_ICON) {
                HICON src = wide_icon(d.icon);
                HICON copied = src ? CopyIcon(src) : nullptr;
                if (copied) {
                    if (it->icon) DestroyIcon(it->icon);
                    it->icon = copied;
                } else if (!it->icon) {
                    it->icon = CopyIcon(taskbar::icon_of(it->window));
                }
            }
            if (d.flags & NIF_TIP) it->tip.assign(d.tip, wcsnlen(d.tip, 128));
            if ((d.flags & NIF_STATE) && (d.state_mask & NIS_HIDDEN)) it->hidden = d.state & NIS_HIDDEN;
            if (d.flags & NIF_INFO) {
                std::wstring title(d.title, wcsnlen(d.title, 64)), text(d.info, wcsnlen(d.info, 256));
                if (!text.empty()) notify(*it, title.c_str(), text.c_str(), d.info_flags, wide_icon(d.balloon_icon));
                else if (!g_notes.empty() && g_notes.back().window == it->window) end_toast();
            }
            break;
        case NIM_SETFOCUS: return TRUE;
        default: return FALSE;
    }
    if (g_overflow_shown) draw_overflow();
    taskbar::changed();
    return TRUE;
}

LRESULT message(const COPYDATASTRUCT &data) {
    if (data.dwData == 1 && data.cbData >= sizeof(DWORD) * 8) {
        Wire m{};
        memcpy(&m, data.lpData, std::min<size_t>(data.cbData, sizeof m));
        return m.signature == kSignature ? change(m) : FALSE;
    }
    if (data.dwData == 3 && data.cbData >= sizeof(Where)) {
        const auto &q = *static_cast<const Where *>(data.lpData);
        std::vector<int> all = visible();
        for (size_t i = 0; i < all.size(); i++)
            if (same(g_icons[all[i]], wide(q.window), q.id, q.guid)) {
                RECT r = place_of(static_cast<int>(i));
                return q.what == 1 ? MAKELPARAM(r.left, r.top) : MAKELPARAM(r.right - r.left, r.bottom - r.top);
            }
    }
    return FALSE;
}

bool tidy() {
    size_t before = g_icons.size();
    std::erase_if(g_icons, [](const Icon &i) {
        if (IsWindow(i.window)) return false;
        if (i.icon) DestroyIcon(i.icon);
        return true;
    });
    if (g_icons.size() == before) return false;
    if (g_overflow_shown) draw_overflow();
    return true;
}

int count() { return static_cast<int>(visible().size()); }
HICON icon(int i) { return g_icons[visible()[i]].icon; }
const wchar_t *tip(int i) { return g_icons[visible()[i]].tip.c_str(); }

void mouse(int n, UINT msg, POINT at) {
    std::vector<int> all = visible();
    if (n < 0 || n >= static_cast<int>(all.size())) return;
    const Icon i = g_icons[all[n]];
    // Its menu may only come to the front if it is allowed to.
    if (msg == WM_RBUTTONUP || msg == WM_LBUTTONUP) AllowSetForegroundWindow(ASFW_ANY);
    tell(i, msg, at);
    if (i.version >= NOTIFYICON_VERSION) {
        if (msg == WM_LBUTTONUP) tell(i, NIN_SELECT, at);
        if (msg == WM_RBUTTONUP) tell(i, WM_CONTEXTMENU, at);
    }
}

void fit() {
    if (IsWindowVisible(g_toast)) draw_toast();
    if (g_list_shown) draw_list();
    if (g_overflow_shown) draw_overflow();
}

void init() {
    g_toast = ui::popup(L"PntToast", toast_proc, WS_EX_NOACTIVATE);
    g_list = ui::popup(L"PntNotifications", list_proc);
    g_overflow = ui::popup(L"PntHiddenIcons", overflow_proc);
    SetClassLongPtrW(g_overflow, GCL_STYLE, CS_DBLCLKS);  // many programs open at a double click
}

}
