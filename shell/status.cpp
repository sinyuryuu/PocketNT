#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include "status.hpp"

#include "taskbar.hpp"
#include "texts.hpp"

#include "../driver/common/sound.hpp"
#include "../driver/common/status.hpp"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using ui::px;

namespace status {

namespace {

enum class NetKind { Offline, Wifi, Cellular, Ethernet, VpnOnly };

struct Snapshot {
    bool host_valid = false;      // Android, Linux, or macOS host pushed live status
    bool android_valid = false;   // Android phone/tablet host specifically
    bool has_brightness = false;  // host supports brightness slider
    bool has_battery_saver = false;
    NetKind net = NetKind::Offline;
    int net_bars = 4;   // 0..4
    bool vpn = false;
    std::wstring net_name;
    std::wstring net_detail;  // who the mobile network is of
    std::wstring ip;

    bool bt_present = false;
    bool bt_on = false;
    bool bt_connected = false;
    std::wstring bt_detail;

    bool nfc_present = false;
    bool nfc_on = false;

    bool battery_saver = false;
    bool external_connected = false;
    bool external_active = false;
    bool mouse_mode = false;
    bool awake = false;
    bool own_brightness = false;  // not Android's
    int brightness = 50;  // 1..100

    bool has_sound = false;
    int volume = 100;   // 0..100
    bool muted = false;

    int battery = -1;   // 0..100, -1 if none
    bool ac = false;
    bool charging = false;

    bool bar_same(const Snapshot &o) const {
        return host_valid == o.host_valid && android_valid == o.android_valid && mouse_mode == o.mouse_mode
               && net == o.net && net_bars == o.net_bars && vpn == o.vpn && has_sound == o.has_sound && volume == o.volume
               && muted == o.muted && battery == o.battery && charging == o.charging && ac == o.ac
               && battery_saver == o.battery_saver;
    }
    bool all_same(const Snapshot &o) const {
        return bar_same(o) && has_brightness == o.has_brightness && has_battery_saver == o.has_battery_saver && net_name == o.net_name
               && net_detail == o.net_detail && ip == o.ip && bt_present == o.bt_present && bt_on == o.bt_on
               && bt_connected == o.bt_connected && bt_detail == o.bt_detail && nfc_present == o.nfc_present
               && nfc_on == o.nfc_on && external_connected == o.external_connected
               && external_active == o.external_active && mouse_mode == o.mouse_mode && awake == o.awake
               && own_brightness == o.own_brightness && brightness == o.brightness;
    }
};

struct AppAudio {
    DWORD pid = 0;
    int volume = 100;  // 0..100
    bool running = false;
    float peak = 0.0f;
    std::wstring name;
    HICON icon = nullptr;
    bool operator==(const AppAudio &o) const {
        return pid == o.pid && volume == o.volume && running == o.running && name == o.name;
    }
};

static constexpr int kMaxMixerApps = 6;

static Snapshot g_now;
static HWND g_popup;
static bool g_shown;
static bool g_mixer_view;
static int g_drag = 0;  // 0: none, 1: brightness, 2: master volume, 3: app volume
static DWORD g_drag_pid = 0;
static int g_hover = -1;
static ULONGLONG g_net_at;
static ULONGLONG g_bright_sent_at;
static ULONGLONG g_opened;
static std::vector<AppAudio> g_apps;
static std::unordered_map<DWORD, int> g_saved_app_vol;
static std::unordered_map<DWORD, HICON> g_app_icons;
static constexpr UINT_PTR kTick = 1, kSlide = 2;

enum Hit {
    kHitNone = -1,
    kHitTile0 = 0,  // Network
    kHitTile1 = 1,  // Bluetooth
    kHitTile2 = 2,  // NFC (or Keep awake if no NFC)
    kHitTile3 = 3,  // Battery saver
    kHitTile4 = 4,  // External screen
    kHitTile5 = 5,  // Virtual mouse
    kHitBrightIcon = 9,
    kHitBrightSlider = 10,
    kHitMute = 11,
    kHitVolSlider = 12,
    kHitBatFooter = 13,
    kHitKeyboard = 14,
    kHitSoundMixer = 15,
    kHitAppMenu = 16,
    kHitMixerBack = 17,
    kHitAndroidSound = 18,
    kHitAppMuteBase = 100,    // 100 .. 100 + kMaxMixerApps - 1
    kHitAppSliderBase = 200,  // 200 .. 200 + kMaxMixerApps - 1
};

// ---- UTF-8 helper -------------------------------------------------------------------------------

static std::wstring from_utf8(const char *s, size_t max_len) {
    size_t len = strnlen(s, max_len);
    if (!len) return L"";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0);
    if (need <= 0) return L"";
    std::wstring out(need, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), out.data(), need);
    while (!out.empty() && out.back() == 0xFFFD) out.pop_back();  // the kernel cuts a long name, maybe within a letter
    return out;
}

// ---- hardware / OS probes -----------------------------------------------------------------------

static HANDLE sound_device() {
    static HANDLE h = INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileW(L"\\\\.\\PntSound", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
    }
    return h;
}

static HANDLE android_device() {
    static HANDLE h = INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileW(L"\\\\.\\PntAndroid", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
    }
    return h;
}

static bool query_android(Snapshot &s) {
    HANDLE h = android_device();
    if (h == INVALID_HANDLE_VALUE) return false;
    phone_status::Info info{};
    DWORD got = 0;
    if (!DeviceIoControl(h, phone_status::kIoctlQuery, nullptr, 0, &info, sizeof info, &got, nullptr)
        || got < sizeof info || !(info.flags & phone_status::kValid)) {
        return false;
    }
    s.host_valid = true;
    const bool desktop = (info.flags & phone_status::kHostDesktop) != 0;
    s.android_valid = !desktop;
    s.has_brightness = !desktop || ((info.flags & phone_status::kBrightnessPresent) != 0);
    s.has_battery_saver = !desktop || ((info.flags & phone_status::kBatterySaverPresent) != 0);
    s.bt_present = (info.flags & phone_status::kBtPresent) != 0;
    s.bt_on = (info.flags & phone_status::kBtOn) != 0;
    s.bt_connected = (info.flags & phone_status::kBtConnected) != 0;
    s.bt_detail = from_utf8(info.bt_detail, sizeof info.bt_detail);
    s.nfc_present = !desktop && (info.flags & phone_status::kNfcPresent) != 0;
    s.nfc_on = !desktop && (info.flags & phone_status::kNfcOn) != 0;
    s.battery_saver = (info.flags & phone_status::kBatterySaver) != 0;
    s.external_connected = !desktop && (info.flags & phone_status::kExternalConnected) != 0;
    s.external_active = !desktop && (info.flags & phone_status::kExternalActive) != 0;
    s.mouse_mode = !desktop && (info.flags & phone_status::kMouseMode) != 0;
    s.awake = !desktop && (info.flags & phone_status::kAwake) != 0;
    s.own_brightness = (info.flags & phone_status::kOwnBrightness) != 0;
    s.vpn = (info.flags & phone_status::kVpn) != 0;
    if (g_drag != 1 && s.has_brightness) s.brightness = std::clamp<int>(static_cast<int>(info.brightness), 1, 100);
    s.net_bars = std::clamp<int>(static_cast<int>(info.net_bars), 0, 4);
    s.net_detail = from_utf8(info.net_detail, sizeof info.net_detail);
    switch (info.net_type) {
        case phone_status::kNetWifi: s.net = NetKind::Wifi; break;
        case phone_status::kNetCellular: s.net = NetKind::Cellular; break;
        case phone_status::kNetEthernet: s.net = NetKind::Ethernet; break;
        case phone_status::kNetVpnOnly: s.net = NetKind::VpnOnly; break;
        default: s.net = NetKind::Offline; break;
    }
    return true;
}

static bool query_sound(int &vol, bool &muted) {
    HANDLE h = sound_device();
    if (h == INVALID_HANDLE_VALUE) return false;
    sound::Request req{};
    sound::Master m{1.0f, 0, {}};
    DWORD got = 0;
    if (!DeviceIoControl(h, sound::kMaster, &req, sizeof req, &m, sizeof m, &got, nullptr) || got < sizeof m) return false;
    float g = std::clamp(m.gain, 0.0f, 1.0f);
    vol = std::clamp(static_cast<int>(std::lround(g * 100.0f)), 0, 100);
    muted = m.mute != 0;
    return true;
}

static void write_volume(int vol, bool unmute) {
    HANDLE h = sound_device();
    if (h == INVALID_HANDLE_VALUE) return;
    vol = std::clamp(vol, 0, 100);
    sound::Request req{};
    req.value = unmute ? 3 : 1;
    req.value2 = 0;
    req.gain[0] = vol / 100.0f;
    sound::Master m{};
    DWORD got = 0;
    if (DeviceIoControl(h, sound::kMaster, &req, sizeof req, &m, sizeof m, &got, nullptr)) {
        g_now.has_sound = true;
        g_now.volume = vol;
        if (unmute) g_now.muted = false;
    }
}

static void write_mute(bool mute) {
    HANDLE h = sound_device();
    if (h == INVALID_HANDLE_VALUE) return;
    sound::Request req{};
    req.value = 2;
    req.value2 = mute ? 1 : 0;
    sound::Master m{};
    DWORD got = 0;
    if (DeviceIoControl(h, sound::kMaster, &req, sizeof req, &m, sizeof m, &got, nullptr)) {
        g_now.has_sound = true;
        g_now.muted = mute;
    }
}

static HWND find_window_for_pid(DWORD pid) {
    struct Find { DWORD pid; HWND best; HWND fallback; } f{pid, nullptr, nullptr};
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        auto &f = *reinterpret_cast<Find *>(lp);
        DWORD wp = 0;
        GetWindowThreadProcessId(w, &wp);
        if (wp != f.pid || !IsWindowVisible(w)) return TRUE;
        if (taskbar::on_taskbar(w)) {
            f.best = w;
            return FALSE;
        }
        wchar_t t[64] = L"";
        if (!f.fallback && InternalGetWindowText(w, t, 64) > 0) f.fallback = w;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&f));
    return f.best ? f.best : f.fallback;
}

static void describe_app(DWORD pid, std::wstring &name, HICON &icon) {
    name.clear();
    icon = nullptr;
    if (HWND w = find_window_for_pid(pid)) {
        wchar_t title[128] = L"";
        if (InternalGetWindowText(w, title, 128) > 0) name = title;
        icon = taskbar::icon_of(w);
    }
    if (name.empty() || !icon) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (p) {
            wchar_t path[MAX_PATH] = L"";
            DWORD len = MAX_PATH;
            if (QueryFullProcessImageNameW(p, 0, path, &len) && len > 0) {
                if (name.empty()) {
                    const wchar_t *base = wcsrchr(path, L'\\');
                    base = base ? base + 1 : path;
                    name = base;
                    if (name.size() > 4 && lstrcmpiW(name.c_str() + name.size() - 4, L".exe") == 0) {
                        name.resize(name.size() - 4);
                    }
                }
                if (!icon) {
                    auto it = g_app_icons.find(pid);
                    if (it != g_app_icons.end()) {
                        icon = it->second;
                    } else {
                        HICON small_ic = nullptr;
                        if (ExtractIconExW(path, 0, nullptr, &small_ic, 1) > 0 && small_ic) {
                            g_app_icons[pid] = small_ic;
                            icon = small_ic;
                        }
                    }
                }
            }
            CloseHandle(p);
        }
    }
    if (name.empty()) {
        wchar_t buf[32];
        wsprintfW(buf, L"App #%lu", pid);
        name = buf;
    }
    if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
}

static bool query_app_audio() {
    HANDLE h = sound_device();
    if (h == INVALID_HANDLE_VALUE) {
        bool had = !g_apps.empty();
        g_apps.clear();
        return had;
    }
    sound::Request req{};
    req.value = 0;
    sound::AppLevel raw[sound::kStreams]{};
    DWORD got = 0;
    if (!DeviceIoControl(h, sound::kAppVolume, &req, sizeof req, raw, sizeof raw, &got, nullptr)) {
        return false;
    }
    const size_t n = std::min<size_t>(got / sizeof(sound::AppLevel), sound::kStreams);
    std::vector<AppAudio> next;
    next.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        AppAudio a;
        a.pid = raw[i].pid;
        a.running = raw[i].running != 0;
        a.peak = raw[i].peak;
        a.volume = std::clamp(static_cast<int>(std::lround(std::clamp(raw[i].gain, 0.0f, 1.0f) * 100.0f)), 0, 100);
        if (g_drag == 3 && a.pid == g_drag_pid) {
            for (const auto &cur : g_apps) {
                if (cur.pid == a.pid) {
                    a.volume = cur.volume;
                    break;
                }
            }
        }
        describe_app(a.pid, a.name, a.icon);
        next.push_back(std::move(a));
    }
    // Prune cached extracted icons for exited PIDs.
    for (auto it = g_app_icons.begin(); it != g_app_icons.end();) {
        bool alive = std::any_of(next.begin(), next.end(), [&](const AppAudio &a) { return a.pid == it->first; });
        if (!alive) {
            DestroyIcon(it->second);
            it = g_app_icons.erase(it);
        } else {
            ++it;
        }
    }
    bool changed = next != g_apps;
    g_apps = std::move(next);
    return changed;
}

static void write_app_volume(DWORD pid, int vol) {
    HANDLE h = sound_device();
    if (h == INVALID_HANDLE_VALUE || !pid) return;
    vol = std::clamp(vol, 0, 100);
    sound::Request req{};
    req.value = 1;
    req.value2 = pid;
    req.gain[0] = vol / 100.0f;
    DWORD got = 0;
    if (DeviceIoControl(h, sound::kAppVolume, &req, sizeof req, nullptr, 0, &got, nullptr)) {
        for (auto &a : g_apps) {
            if (a.pid == pid) {
                a.volume = vol;
                break;
            }
        }
        if (vol > 0) g_saved_app_vol[pid] = vol;
    }
}

static void toggle_app_mute(DWORD pid) {
    int cur = 100;
    for (const auto &a : g_apps) {
        if (a.pid == pid) {
            cur = a.volume;
            break;
        }
    }
    if (cur > 0) {
        g_saved_app_vol[pid] = cur;
        write_app_volume(pid, 0);
    } else {
        auto it = g_saved_app_vol.find(pid);
        int restore = (it != g_saved_app_vol.end() && it->second > 0) ? it->second : 100;
        write_app_volume(pid, restore);
    }
}

// For our windows. 0 leaves it to Android again.
static void write_brightness(int pct, bool force) {
    pct = std::clamp(pct, 0, 100);
    if (pct) g_now.brightness = pct;
    g_now.own_brightness = pct != 0;
    const ULONGLONG now = GetTickCount64();
    if (!force && now - g_bright_sent_at < 35) return;
    g_bright_sent_at = now;
    wchar_t buf[16];
    wsprintfW(buf, L"%d", pct);
    ui::to_android(L"brightness", buf);
}

static std::wstring first_ip(const IP_ADAPTER_ADDRESSES *a) {
    for (auto *u = a->FirstUnicastAddress; u; u = u->Next) {
        if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
        auto *in = reinterpret_cast<const sockaddr_in *>(u->Address.lpSockaddr);
        const BYTE *b = reinterpret_cast<const BYTE *>(&in->sin_addr);
        wchar_t buf[32];
        wsprintfW(buf, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        return buf;
    }
    return L"";
}

static NetKind kind_of_if(DWORD type) {
    if (type == IF_TYPE_IEEE80211) return NetKind::Wifi;
    if (type == IF_TYPE_WWANPP || type == IF_TYPE_WWANPP2) return NetKind::Cellular;
    if (type == IF_TYPE_PROP_VIRTUAL || type == IF_TYPE_TUNNEL) return NetKind::VpnOnly;
    return NetKind::Ethernet;
}

static int priority_of(NetKind k) {
    switch (k) {
        case NetKind::Wifi: return 4;
        case NetKind::Ethernet: return 3;
        case NetKind::Cellular: return 2;
        case NetKind::VpnOnly: return 1;
        default: return 0;
    }
}

static void query_network_iphlp(Snapshot &s, bool keep_android_kind) {
    if (!keep_android_kind) {
        s.net = NetKind::Offline;
        s.net_bars = 4;
        s.vpn = false;
    }
    s.net_name.clear();
    s.ip.clear();

    ULONG size = 16384;
    std::vector<BYTE> buf(size);
    ULONG r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, nullptr,
                                   reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &size);
    if (r == ERROR_BUFFER_OVERFLOW && size <= 1024 * 1024) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, nullptr,
                                 reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &size);
    }
    if (r != NO_ERROR) return;

    int best_score = -1;
    for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()); a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->OperStatus != IfOperStatusUp) continue;
        NetKind k = kind_of_if(a->IfType);
        if (k == NetKind::VpnOnly) s.vpn = true;
        std::wstring ip = first_ip(a);
        const bool has_gw = a->FirstGatewayAddress != nullptr;
        if (ip.empty() && !has_gw) continue;
        int score = (k != NetKind::VpnOnly ? 100 : 0) + (has_gw ? 20 : 0) + priority_of(k);
        if (keep_android_kind && k == s.net) score += 200;
        if (score > best_score) {
            best_score = score;
            if (!keep_android_kind) s.net = k;
            s.net_name = a->FriendlyName ? a->FriendlyName : L"";
            s.ip = ip;
        }
    }
}

// Windows asks its services for that, and waits for them while they start: 6 seconds on a phone that was busy. The taskbar hears nothing meanwhile, and
// the icons of programs that start with Windows were lost. So a thread of its own asks, and the taskbar takes the answer when it looks the next time.
static SRWLOCK g_net_lock = SRWLOCK_INIT;
static Snapshot g_net_answer;  // only its parts about the network
static bool g_net_asks;

static void ask_network() {
    AcquireSRWLockExclusive(&g_net_lock);
    const bool asks = g_net_asks;
    g_net_asks = true;
    ReleaseSRWLockExclusive(&g_net_lock);
    if (asks) return;
    HANDLE thread = CreateThread(nullptr, 0, [](void *) -> DWORD {
        Snapshot answer;
        query_network_iphlp(answer, false);
        AcquireSRWLockExclusive(&g_net_lock);
        g_net_answer = std::move(answer);
        g_net_asks = false;
        ReleaseSRWLockExclusive(&g_net_lock);
        return 0;
    }, nullptr, 0, nullptr);
    if (thread) {
        CloseHandle(thread);
        return;
    }
    AcquireSRWLockExclusive(&g_net_lock);
    g_net_asks = false;
    ReleaseSRWLockExclusive(&g_net_lock);
}

static void take_network(Snapshot &s) {
    AcquireSRWLockShared(&g_net_lock);
    s.net = g_net_answer.net;
    s.net_bars = g_net_answer.net_bars;
    s.vpn = g_net_answer.vpn;
    s.net_name = g_net_answer.net_name;
    s.ip = g_net_answer.ip;
    ReleaseSRWLockShared(&g_net_lock);
}

static void query_battery(Snapshot &s) {
    SYSTEM_POWER_STATUS p{};
    const bool there = GetSystemPowerStatus(&p) && !(p.BatteryFlag & 128) && p.BatteryLifePercent <= 100;
    s.battery = there ? p.BatteryLifePercent : -1;
    s.ac = there && p.ACLineStatus == 1;
    s.charging = there && ((p.BatteryFlag & 8) != 0 || (s.ac && s.battery < 100));
}

// ---- icons & labels -----------------------------------------------------------------------------

static wchar_t net_glyph(NetKind k, int bars) {
    switch (k) {
        case NetKind::Wifi:
            if (bars <= 1) return 0xE872;
            if (bars == 2) return 0xE873;
            if (bars == 3) return 0xE874;
            return 0xE701;
        case NetKind::Cellular:
            return static_cast<wchar_t>(0xEC37 + std::clamp(bars, 0, 4));
        case NetKind::Ethernet: return 0xE839;
        case NetKind::VpnOnly: return 0xE705;
        default: return 0xF384;
    }
}

static void draw_net_icon(Canvas &c, RECT r, NetKind k, int bars, int size) {
    if (k == NetKind::Wifi) {
        // Windows 11 dual-tone Wi-Fi: dim full arcs behind the active signal arcs
        c.symbol(0xE701, r, ui::kBorder, size);
        c.symbol(net_glyph(k, bars), r, ui::kText, size);
    } else if (k == NetKind::Cellular) {
        // Windows 11 dual-tone Cellular: dim 4-bar outline behind the active signal bars
        c.symbol(0xEC3B, r, ui::kBorder, size);
        if (bars > 0) c.symbol(net_glyph(k, bars), r, ui::kText, size);
    } else {
        c.symbol(net_glyph(k, bars), r, k == NetKind::Offline ? ui::kFaint : ui::kText, size);
    }
}

static wchar_t volume_glyph(int vol, bool muted) {
    if (muted || vol <= 0) return 0xE74F;
    if (vol <= 33) return 0xE993;
    if (vol <= 66) return 0xE994;
    return 0xE995;
}

static void draw_battery_icon(Canvas &c, RECT box, int pct, bool charging, bool saver, COLORREF cutout) {
    const bool dark = GetRValue(ui::kText) > 128;
    const int bw = px(17), bh = px(10), nub_w = std::max(1, px(2)), nub_h = px(4);
    const int total_w = bw + nub_w;
    const int x0 = (box.left + box.right - total_w) / 2;
    const int y0 = (box.top + box.bottom - bh) / 2;
    const int st = std::max(1, px(12) / 10);
    const COLORREF outline = pct < 0 ? ui::kFaint : ui::kText;

    // Outer rounded battery shell + positive terminal nub on the right
    c.round({x0, y0, x0 + bw, y0 + bh}, px(2), outline);
    c.round({x0 + st, y0 + st, x0 + bw - st, y0 + bh - st}, std::max(1, px(1)), cutout);
    const int ny = y0 + (bh - nub_h) / 2;
    c.round({x0 + bw, ny, x0 + bw + nub_w, ny + nub_h}, std::max(1, px(1)), outline);

    // Interior charge bar (Windows 11 colored status: green charging, amber saver, red low, neutral normal)
    if (pct > 0) {
        const int pad = st + 1;
        const int fx0 = x0 + pad, fy0 = y0 + pad;
        const int max_fw = std::max(1, bw - 2 * pad);
        const int fw = std::max(std::max(1, px(2)), MulDiv(max_fw, std::clamp(pct, 0, 100), 100));
        COLORREF fill = ui::kText;
        if (charging) fill = dark ? RGB(152, 232, 160) : RGB(16, 137, 62);
        else if (saver) fill = dark ? RGB(247, 178, 54) : RGB(157, 93, 0);
        else if (pct <= 20) fill = dark ? RGB(255, 110, 110) : RGB(196, 43, 28);
        c.round({fx0, fy0, fx0 + fw, y0 + bh - pad}, std::max(1, px(1)), fill);
    }

    auto mx = [&](int x) { return Canvas::from_right ? (c.width - 1 - x) : x; };
    const int cx = x0 + bw / 2, cy = y0 + bh / 2;

    if (pct < 0) {
        // No battery detected: Windows 11 empty battery + small crisp X badge with cutout outline
        const int d = std::max(2, px(25) / 10);
        const COLORREF xcol = dark ? RGB(255, 110, 110) : RGB(196, 43, 28);
        auto cross = [&](COLORREF col, int width) {
            HPEN pen = CreatePen(PS_SOLID, width, col);
            HGDIOBJ op = SelectObject(c.dc, pen);
            MoveToEx(c.dc, mx(cx - d), cy - d, nullptr); LineTo(c.dc, mx(cx + d + 1), cy + d + 1);
            MoveToEx(c.dc, mx(cx + d), cy - d, nullptr); LineTo(c.dc, mx(cx - d - 1), cy + d + 1);
            SelectObject(c.dc, op);
            DeleteObject(pen);
        };
        cross(cutout, std::max(3, px(25) / 10));
        cross(xcol, std::max(1, px(12) / 10));
    } else if (charging) {
        // Balanced Windows 11 charging bolt perched cleanly on the upper-center edge
        const int bx = cx, by = y0 + px(25) / 10;
        const int dx1 = std::max(1, px(9) / 10), dx2 = std::max(2, px(23) / 10);
        const int dy1 = std::max(1, px(8) / 10), dy2 = std::max(3, px(36) / 10);
        POINT pts[6] = {
            {mx(bx + dx1), by - dy2},
            {mx(bx - dx2), by + dy1},
            {mx(bx),       by + dy1},
            {mx(bx - dx1), by + dy2},
            {mx(bx + dx2), by - dy1},
            {mx(bx),       by - dy1},
        };
        HPEN cut_pen = CreatePen(PS_SOLID, std::max(2, px(18) / 10), cutout);
        HBRUSH cut_br = CreateSolidBrush(cutout);
        HGDIOBJ op = SelectObject(c.dc, cut_pen), ob = SelectObject(c.dc, cut_br);
        Polygon(c.dc, pts, 6);
        SelectObject(c.dc, op); SelectObject(c.dc, ob);
        DeleteObject(cut_pen); DeleteObject(cut_br);

        HPEN fg_pen = CreatePen(PS_SOLID, 1, ui::kText);
        HBRUSH fg_br = CreateSolidBrush(ui::kText);
        op = SelectObject(c.dc, fg_pen); ob = SelectObject(c.dc, fg_br);
        Polygon(c.dc, pts, 6);
        SelectObject(c.dc, op); SelectObject(c.dc, ob);
        DeleteObject(fg_pen); DeleteObject(fg_br);
    } else if (saver) {
        // Compact Windows 11 energy saver leaf badge over upper-center with cutout halo
        RECT lr{cx - px(5), y0 - px(3), cx + px(5), y0 + px(7)};
        c.symbol(0xE8BE, {lr.left - 1, lr.top, lr.right - 1, lr.bottom}, cutout, 8);
        c.symbol(0xE8BE, {lr.left + 1, lr.top, lr.right + 1, lr.bottom}, cutout, 8);
        c.symbol(0xE8BE, {lr.left, lr.top - 1, lr.right, lr.bottom - 1}, cutout, 8);
        c.symbol(0xE8BE, {lr.left, lr.top + 1, lr.right, lr.bottom + 1}, cutout, 8);
        c.symbol(0xE8BE, lr, dark ? RGB(152, 232, 160) : RGB(16, 137, 62), 8);
    }
}

static std::wstring net_label(const Snapshot &s) {
    std::wstring base;
    switch (s.net) {
        case NetKind::Wifi: base = L"Wi-Fi"; break;
        case NetKind::Cellular: base = text_of(Text::Network); break;
        case NetKind::Ethernet: base = L"LAN"; break;
        case NetKind::VpnOnly: return L"VPN";
        default: return text_of(Text::Offline);
    }
    if (s.vpn) base += L" \u00B7 VPN";
    return base;
}

static const wchar_t *battery_state_text(const Snapshot &s) {
    if (s.battery < 0) return text_of(Text::NoBattery);
    if (s.charging) return text_of(Text::Charging);
    if (s.battery_saver) return text_of(Text::BatterySaver);
    if (s.ac) return text_of(Text::PluggedIn);
    return text_of(Text::OnBattery);
}

static COLORREF contrast_ink(COLORREF bg) {
    int lum = GetRValue(bg) * 299 + GetGValue(bg) * 587 + GetBValue(bg) * 114;
    return lum > 140000 ? RGB(16, 16, 16) : RGB(255, 255, 255);
}

// ---- Windows 11 Quick Settings flyout layout & drawing ------------------------------------------

static constexpr int kPopupW = 364;

struct AppRowLayout {
    RECT icon{}, title{}, mute_btn{}, slider{}, hit{}, text{};
};

struct Layout {
    int w, h;
    bool mixer = false;
    RECT tile[6]{};
    RECT bright_icon{}, bright_slider{}, bright_hit{}, bright_text{};
    RECT mute_btn{}, vol_slider{}, vol_hit{}, vol_text{};
    RECT footer{}, bat_footer{}, kb_btn{}, sound_btn{}, menu_btn{};
    // Volume mixer sub-view
    RECT back_btn{}, header_title{}, android_sound_btn{};
    int sep_y = 0, app_sep_y = 0;
    int app_count = 0;
    AppRowLayout app[kMaxMixerApps]{};
    RECT empty_apps{};
};

static Layout layout_of(const Snapshot &s) {
    Layout l{};
    const RECT screen = ui::work_area();
    l.w = std::min<int>(px(kPopupW), screen.right - screen.left - 2 * px(12));
    l.mixer = g_mixer_view;
    const int pad = px(14), gap = px(8);
    const int row_h = px(34);

    if (g_mixer_view) {
        // Header row: Back button + "Volume mixer" + optional Android Volume Panel button
        const int hdr_h = px(44), btn_s = px(32), by = (hdr_h - btn_s) / 2;
        l.back_btn = {pad - px(4), by, pad - px(4) + btn_s, by + btn_s};
        if (s.android_valid) {
            l.android_sound_btn = {l.w - pad - btn_s, by, l.w - pad, by + btn_s};
        }
        l.header_title = {l.back_btn.right + px(6), 0,
                          s.android_valid ? l.android_sound_btn.left - px(6) : l.w - pad, hdr_h};
        l.sep_y = hdr_h;
        int y = hdr_h + px(10);

        // Master volume row
        l.mute_btn = {pad, y, pad + px(34), y + row_h};
        l.vol_text = {l.w - pad - px(40), y, l.w - pad, y + row_h};
        l.vol_slider = {l.mute_btn.right + px(8), y, l.vol_text.left - px(8), y + row_h};
        l.vol_hit = {l.vol_slider.left - px(6), y, l.vol_slider.right + px(6), y + row_h};
        y += row_h + px(10);

        l.app_sep_y = y;
        y += px(10);

        // Per-app volume rows
        const RECT work = ui::work_area();
        const int room = (work.bottom - work.top - 2 * px(12) - y - px(8)) / px(60);
        l.app_count = std::min<int>(static_cast<int>(g_apps.size()), std::clamp(room, 1, kMaxMixerApps));
        if (l.app_count == 0) {
            l.empty_apps = {pad, y, l.w - pad, y + px(54)};
            y += px(54) + pad;
        } else {
            const int app_h = px(56);
            for (int i = 0; i < l.app_count; ++i) {
                auto &r = l.app[i];
                r.icon = {pad + px(4), y + px(3), pad + px(20), y + px(19)};
                r.title = {r.icon.right + px(8), y, l.w - pad, y + px(22)};
                int sy = y + px(22);
                r.mute_btn = {pad, sy, pad + px(34), sy + px(30)};
                r.text = {l.w - pad - px(40), sy, l.w - pad, sy + px(30)};
                r.slider = {r.mute_btn.right + px(8), sy, r.text.left - px(8), sy + px(30)};
                r.hit = {r.slider.left - px(6), sy, r.slider.right + px(6), sy + px(30)};
                y += app_h + px(4);
            }
            y += px(8);
        }
        l.h = y;
        return l;
    }

    int y = pad;

    // 3x2 Quick Settings tile grid (Windows 11 style)
    const int cols = 3, rows = 2;
    const int tw = (l.w - 2 * pad - (cols - 1) * gap) / cols;
    const int th = px(68);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            int x = pad + c * (tw + gap);
            l.tile[r * cols + c] = {x, y + r * (th + gap), x + tw, y + r * (th + gap) + th};
        }
    }
    if (s.android_valid) {
        y += rows * th + (rows - 1) * gap + px(14);
    } else {
        // Desktop host (Linux/macOS): show only tiles whose capability is actually present.
        for (RECT &r : l.tile) r = {};
        int active_ids[3] = {0, -1, -1};
        int cnt = 1;
        if (s.bt_present) active_ids[cnt++] = 1;
        if (s.has_battery_saver || s.battery >= 0) active_ids[cnt++] = 3;
        const int dw = (l.w - 2 * pad - (cnt - 1) * gap) / cnt;
        for (int i = 0; i < cnt; ++i) {
            int x = pad + i * (dw + gap);
            l.tile[active_ids[i]] = {x, y, x + dw, y + th};
        }
        y += th + px(14);
    }

    // Brightness slider (Android always; Linux/macOS only when a real backlight/brightness sensor is available)
    if (s.has_brightness) {
        l.bright_icon = {pad, y, pad + px(34), y + row_h};
        l.bright_text = {l.w - pad - px(40), y, l.w - pad, y + row_h};
        l.bright_slider = {l.bright_icon.right + px(8), y, l.bright_text.left - px(8), y + row_h};
        l.bright_hit = {l.bright_slider.left - px(6), y, l.bright_slider.right + px(6), y + row_h};
        y += row_h + px(6);
    }

    // Volume slider
    l.mute_btn = {pad, y, pad + px(34), y + row_h};
    l.vol_text = {l.w - pad - px(40), y, l.w - pad, y + row_h};
    l.vol_slider = {l.mute_btn.right + px(8), y, l.vol_text.left - px(8), y + row_h};
    l.vol_hit = {l.vol_slider.left - px(6), y, l.vol_slider.right + px(6), y + row_h};
    y += row_h + px(12);

    // Bottom footer: Battery icon + % on left, quick icon buttons on right
    const int foot_h = px(44);
    l.footer = {0, y, l.w, y + foot_h};
    const int btn_s = px(32), by = y + (foot_h - btn_s) / 2;
    l.menu_btn = {l.w - pad - btn_s, by, l.w - pad, by + btn_s};
    l.sound_btn = {l.menu_btn.left - px(4) - btn_s, by, l.menu_btn.left - px(4), by + btn_s};
    int right_edge = l.sound_btn.left;
    if (s.android_valid) {
        l.kb_btn = {right_edge - px(4) - btn_s, by, right_edge - px(4), by + btn_s};
        right_edge = l.kb_btn.left;
    }
    l.bat_footer = {pad - px(4), by, right_edge - px(8), by + btn_s};
    l.h = y + foot_h;
    return l;
}

static int hit_test(const Layout &l, POINT p) {
    if (l.mixer) {
        if (PtInRect(&l.back_btn, p)) return kHitMixerBack;
        if (g_now.android_valid && PtInRect(&l.android_sound_btn, p)) return kHitAndroidSound;
        if (PtInRect(&l.mute_btn, p)) return kHitMute;
        if (PtInRect(&l.vol_hit, p)) return kHitVolSlider;
        for (int i = 0; i < l.app_count; ++i) {
            if (PtInRect(&l.app[i].mute_btn, p)) return kHitAppMuteBase + i;
            if (PtInRect(&l.app[i].hit, p)) return kHitAppSliderBase + i;
        }
        return kHitNone;
    }
    for (int i = 0; i < 6; ++i) {
        if (PtInRect(&l.tile[i], p)) return kHitTile0 + i;
    }
    if (g_now.has_brightness && PtInRect(&l.bright_icon, p)) return kHitBrightIcon;
    if (g_now.has_brightness && PtInRect(&l.bright_hit, p)) return kHitBrightSlider;
    if (PtInRect(&l.mute_btn, p)) return kHitMute;
    if (PtInRect(&l.vol_hit, p)) return kHitVolSlider;
    if (g_now.battery >= 0 && PtInRect(&l.bat_footer, p)) return kHitBatFooter;
    if (g_now.android_valid && PtInRect(&l.kb_btn, p)) return kHitKeyboard;
    if (PtInRect(&l.sound_btn, p)) return kHitSoundMixer;
    if (PtInRect(&l.menu_btn, p)) return kHitAppMenu;
    return kHitNone;
}

static int pct_from_x(const RECT &slider, int x, int min_v) {
    const int span = std::max(1, static_cast<int>(slider.right - slider.left));
    int pct = MulDiv(x - slider.left, 100, span);
    return std::clamp(pct, min_v, 100);
}

static void draw_tile(Canvas &c, const RECT &r, wchar_t glyph, const wchar_t *title, const wchar_t *sub,
                      bool active, bool hover, int glyph_size = 16) {
    // Top pill button (Windows 11 Quick Settings aesthetic) + 2-line caption underneath
    const int pill_h = px(38);
    RECT pill{r.left, r.top, r.right, r.top + pill_h};
    COLORREF bg = active ? ui::kAccent : (hover ? ui::kActive : ui::kHover);
    COLORREF fg = active ? contrast_ink(ui::kAccent) : ui::kText;
    c.round(pill, px(6), bg);
    c.symbol(glyph, pill, fg, glyph_size);

    RECT cap{r.left, pill.bottom + px(3), r.right, r.bottom};
    if (sub && sub[0]) {
        c.text(title, {cap.left, cap.top, cap.right, cap.top + px(14)}, ui::kText, ui::font(11), DT_CENTER);
        c.text(sub, {cap.left, cap.top + px(13), cap.right, cap.bottom}, ui::kFaint, ui::font(10), DT_CENTER);
    } else {
        c.text(title, cap, ui::kText, ui::font(11), DT_CENTER);
    }
}

static void draw_slider(Canvas &c, const RECT &r, int value, bool dimmed, bool hot) {
    const int cy = (r.top + r.bottom) / 2;
    const int track_h = std::max(2, px(4));
    RECT track{r.left, cy - track_h / 2, r.right, cy + (track_h + 1) / 2};
    c.round(track, track_h / 2, ui::kBorder);

    const int fill_w = MulDiv(track.right - track.left, std::clamp(value, 0, 100), 100);
    if (fill_w > 0) {
        RECT filled{track.left, track.top, track.left + fill_w, track.bottom};
        c.round(filled, track_h / 2, dimmed ? ui::kFaint : ui::kAccent);
    }

    const int thumb_r = hot ? px(8) : px(7);
    const int tx = std::clamp<int>(track.left + fill_w, track.left + thumb_r, track.right - thumb_r);
    c.round({tx - thumb_r, cy - thumb_r, tx + thumb_r, cy + thumb_r}, thumb_r, ui::kBorder);
    const int inner_r = std::max(2, thumb_r - px(2));
    c.round({tx - inner_r, cy - inner_r, tx + inner_r, cy + inner_r}, inner_r, dimmed ? ui::kFaint : ui::kAccent);
}

static POINT popup_anchor(int pw, int ph) {
    RECT work = ui::work_area();
    const int gap = px(12);
    int x = work.right - gap - pw;
    int y = work.bottom - gap - ph;
    x = std::clamp<int>(x, work.left + px(4), std::max<int>(work.left + px(4), work.right - pw - px(4)));
    y = std::clamp<int>(y, work.top + px(4), std::max<int>(work.top + px(4), work.bottom - ph - px(4)));
    return {x, y};
}

static void draw_popup() {
    if (!g_shown || !g_popup) return;
    const Layout l = layout_of(g_now);
    Canvas c(l.w, l.h);
    c.fill({0, 0, l.w, l.h}, ui::kPanel);

    if (l.mixer) {
        // Header: Back arrow + "Volume mixer" + optional Android Volume Panel shortcut
        if (g_hover == kHitMixerBack) c.round(l.back_btn, px(6), ui::kHover);
        c.symbol(Canvas::from_right ? 0xE72A : 0xE72B, l.back_btn, ui::kText, 14);
        c.text(text_of(Text::VolumeMixer), l.header_title, ui::kText, ui::font(13, true));
        if (g_now.android_valid) {
            if (g_hover == kHitAndroidSound) c.round(l.android_sound_btn, px(6), ui::kHover);
            c.symbol(0xE713, l.android_sound_btn, ui::kText, 14);
        }
        c.fill({0, l.sep_y, l.w, l.sep_y + 1}, ui::kBorder);

        // Master volume slider
        if (g_hover == kHitMute) c.round(l.mute_btn, px(6), ui::kHover);
        c.symbol(volume_glyph(g_now.volume, g_now.muted), l.mute_btn, g_now.muted ? ui::kFaint : ui::kText, 16);
        draw_slider(c, l.vol_slider, g_now.muted ? 0 : g_now.volume, g_now.muted, g_drag == 2 || g_hover == kHitVolSlider);
        wchar_t vbuf[16];
        wsprintfW(vbuf, L"%d%%", g_now.muted ? 0 : g_now.volume);
        c.text(vbuf, l.vol_text, g_now.muted ? ui::kFaint : ui::kText, ui::font(12), DT_RIGHT);

        c.fill({0, l.app_sep_y, l.w, l.app_sep_y + 1}, ui::kBorder);

        // Per-app volume list
        if (l.app_count == 0) {
            c.text(text_of(Text::NoAudioApps), l.empty_apps, ui::kFaint, ui::font(12), DT_CENTER);
        } else {
            for (int i = 0; i < l.app_count; ++i) {
                const AppAudio &a = g_apps[i];
                const auto &r = l.app[i];
                c.icon(a.icon, r.icon.left, r.icon.top, px(16));
                c.text(a.name.c_str(), r.title, ui::kText, ui::font(12));
                const bool muted = a.volume == 0;
                if (g_hover == kHitAppMuteBase + i) c.round(r.mute_btn, px(6), ui::kHover);
                c.symbol(volume_glyph(a.volume, muted), r.mute_btn, muted ? ui::kFaint : ui::kText, 15);
                const bool hot = (g_drag == 3 && g_drag_pid == a.pid) || g_hover == kHitAppSliderBase + i;
                draw_slider(c, r.slider, a.volume, muted, hot);
                wchar_t abuf[16];
                wsprintfW(abuf, L"%d%%", a.volume);
                c.text(abuf, r.text, muted ? ui::kFaint : ui::kText, ui::font(12), DT_RIGHT);
            }
        }

        c.panel(px(8), ui::kBorder);
        POINT pt = popup_anchor(l.w, l.h);
        c.show(g_popup, pt.x, pt.y);
        return;
    }

    // Tile 0: Network (Wi-Fi / 5G / 4G / SIM / Ethernet / Offline)
    std::wstring net_title = net_label(g_now);
    std::wstring net_sub = g_now.net == NetKind::Offline
        ? text_of(Text::Off)
        : (!g_now.net_detail.empty() ? g_now.net_detail : (!g_now.ip.empty() ? g_now.ip : text_of(Text::On)));
    draw_tile(c, l.tile[0], net_glyph(g_now.net, g_now.net_bars), net_title.c_str(), net_sub.c_str(),
              g_now.net != NetKind::Offline, g_hover == kHitTile0);

    // Tile 1: Bluetooth (Android or desktop host with Bluetooth detected)
    if (!IsRectEmpty(&l.tile[1])) {
        const wchar_t *bt_sub = !g_now.bt_on ? text_of(Text::Off)
            : (!g_now.bt_detail.empty() ? g_now.bt_detail.c_str() : text_of(Text::On));
        draw_tile(c, l.tile[1], 0xE702, L"Bluetooth", bt_sub, g_now.bt_on, g_hover == kHitTile1);
    }

    // Tile 3: Battery Saver (Android or desktop host with battery / low-power mode)
    if (!IsRectEmpty(&l.tile[3])) {
        draw_tile(c, l.tile[3], 0xEBC0, text_of(Text::BatterySaver),
                  g_now.battery_saver ? text_of(Text::On) : text_of(Text::Off),
                  g_now.battery_saver, g_hover == kHitTile3, 18);
    }

    if (g_now.android_valid) {
        // Tile 2: NFC (or Keep Awake if device has no NFC)
        if (g_now.nfc_present) {
            draw_tile(c, l.tile[2], 0xE9A1, L"NFC", g_now.nfc_on ? text_of(Text::On) : text_of(Text::Off),
                      g_now.nfc_on, g_hover == kHitTile2);
        } else {
            draw_tile(c, l.tile[2], 0xE706, text_of(Text::KeepAwake), g_now.awake ? text_of(Text::On) : text_of(Text::Off),
                      g_now.awake, g_hover == kHitTile2);
        }

        // Tile 4: External Display toggle
        const wchar_t *ext_sub = g_now.external_active ? text_of(Text::On)
            : (g_now.external_connected ? text_of(Text::Ready) : text_of(Text::Off));
        draw_tile(c, l.tile[4], 0xE7F4, text_of(Text::ExternalDisplay), ext_sub,
                  g_now.external_active, g_hover == kHitTile4);

        // Tile 5: Virtual Mouse toggle
        draw_tile(c, l.tile[5], 0xE962, text_of(Text::Mouse),
                  g_now.mouse_mode ? text_of(Text::On) : text_of(Text::Off),
                  g_now.mouse_mode, g_hover == kHitTile5);
    }

    // Brightness slider (Android always; desktop host only when backlight was detected)
    if (g_now.has_brightness) {
        if (g_hover == kHitBrightIcon) c.round(l.bright_icon, px(6), ui::kHover);
        c.symbol(0xE706, l.bright_icon, g_now.own_brightness ? ui::kText : ui::kAccent, 16);
        draw_slider(c, l.bright_slider, g_now.brightness, false, g_drag == 1 || g_hover == kHitBrightSlider);
        wchar_t bbuf[16];
        wsprintfW(bbuf, L"%d%%", g_now.brightness);
        c.text(bbuf, l.bright_text, ui::kText, ui::font(12), DT_RIGHT);
    }

    // Volume slider
    if (g_hover == kHitMute) c.round(l.mute_btn, px(6), ui::kHover);
    c.symbol(volume_glyph(g_now.volume, g_now.muted), l.mute_btn, g_now.muted ? ui::kFaint : ui::kText, 16);
    draw_slider(c, l.vol_slider, g_now.muted ? 0 : g_now.volume, g_now.muted, g_drag == 2 || g_hover == kHitVolSlider);
    wchar_t vbuf[16];
    wsprintfW(vbuf, L"%d%%", g_now.muted ? 0 : g_now.volume);
    c.text(vbuf, l.vol_text, g_now.muted ? ui::kFaint : ui::kText, ui::font(12), DT_RIGHT);

    // Footer separator
    c.fill({0, l.footer.top, l.w, l.footer.top + 1}, ui::kBorder);

    // Bottom-left: clickable Battery icon + percentage & status (Windows 11 style!)
    if (g_now.battery >= 0) {
        if (g_hover == kHitBatFooter) c.round(l.bat_footer, px(6), ui::kHover);
        RECT bi{l.bat_footer.left + px(4), l.bat_footer.top, l.bat_footer.left + px(30), l.bat_footer.bottom};
        draw_battery_icon(c, bi, g_now.battery, g_now.charging, g_now.battery_saver, g_hover == kHitBatFooter ? ui::kHover : ui::kPanel);
        wchar_t foot[64];
        wsprintfW(foot, L"%d%% \u00B7 %s", std::max(0, g_now.battery), battery_state_text(g_now));
        c.text(foot, {bi.right + px(4), l.bat_footer.top, l.bat_footer.right - px(4), l.bat_footer.bottom},
               ui::kText, ui::font(12));
    }

    // Bottom-right quick action icons: Keyboard (Android), Volume Mixer (all platforms), PocketNT menu
    if (g_now.android_valid) {
        if (g_hover == kHitKeyboard) c.round(l.kb_btn, px(6), ui::kHover);
        c.symbol(0xE765, l.kb_btn, ui::kText, 14);
    }
    if (g_hover == kHitSoundMixer) c.round(l.sound_btn, px(6), ui::kHover);
    c.symbol(0xE9E9, l.sound_btn, ui::kText, 14);
    if (g_hover == kHitAppMenu) c.round(l.menu_btn, px(6), ui::kHover);
    c.symbol(0xE700, l.menu_btn, ui::kText, 14);

    c.panel(px(8), ui::kBorder);
    POINT pt = popup_anchor(l.w, l.h);
    if (GetTickCount64() - g_opened < ui::kSlideTime) {
        ui::slide_panel(c, g_popup, pt.x, pt.y + l.h, g_opened);
    } else {
        KillTimer(g_popup, kSlide);
        c.show(g_popup, pt.x, pt.y);
    }
}

static LRESULT CALLBACK popup_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p = Canvas::pointer(w, lp);
    const Layout l = layout_of(g_now);
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && g_shown) {
                if (lp) PostMessageW(w, WM_APP, 0, 0);  // hide after activate() finishes updating the new active window
                else hide();
            }
            return 0;
        case WM_APP:
            if (g_shown && GetActiveWindow() != w) hide();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                if (g_mixer_view) {
                    g_mixer_view = false;
                    g_hover = kHitNone;
                    draw_popup();
                } else {
                    hide();
                }
            }
            return 0;
        case WM_TIMER:
            if (wp == kSlide && g_shown) {
                draw_popup();
                return 0;
            }
            if (wp == kTick && g_shown) {
                SetTimer(w, kTick, 400, nullptr);
                static ULONGLONG last_ask = 0;
                const ULONGLONG now = GetTickCount64();
                if (g_now.host_valid && now - last_ask >= 1000) {
                    last_ask = now;
                    ui::to_android(L"status", L"");
                }
                const bool bar_changed = refresh();
                const bool apps_changed = g_mixer_view && query_app_audio();
                if (apps_changed) draw_popup();
                if (bar_changed) taskbar::changed();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            int hit = hit_test(l, p);
            if (hit == kHitBrightSlider) {
                g_drag = 1;
                SetCapture(w);
                write_brightness(pct_from_x(l.bright_slider, p.x, 1), true);
                draw_popup();
            } else if (hit == kHitVolSlider) {
                g_drag = 2;
                SetCapture(w);
                write_volume(pct_from_x(l.vol_slider, p.x, 0), true);
                draw_popup();
                taskbar::changed();
            } else if (hit >= kHitAppSliderBase && hit < kHitAppSliderBase + l.app_count) {
                int idx = hit - kHitAppSliderBase;
                g_drag = 3;
                g_drag_pid = g_apps[idx].pid;
                SetCapture(w);
                write_app_volume(g_drag_pid, pct_from_x(l.app[idx].slider, p.x, 0));
                draw_popup();
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (g_drag == 1) {
                int b = pct_from_x(l.bright_slider, p.x, 1);
                if (b != g_now.brightness) {
                    write_brightness(b, false);
                    draw_popup();
                }
                return 0;
            }
            if (g_drag == 2) {
                int v = pct_from_x(l.vol_slider, p.x, 0);
                if (v != g_now.volume || g_now.muted) {
                    write_volume(v, true);
                    draw_popup();
                    taskbar::changed();
                }
                return 0;
            }
            if (g_drag == 3 && g_drag_pid != 0) {
                for (int i = 0; i < l.app_count; ++i) {
                    if (g_apps[i].pid == g_drag_pid) {
                        int v = pct_from_x(l.app[i].slider, p.x, 0);
                        if (v != g_apps[i].volume) {
                            write_app_volume(g_drag_pid, v);
                            draw_popup();
                        }
                        break;
                    }
                }
                return 0;
            }
            int hit = hit_test(l, p);
            if (hit != g_hover) {
                g_hover = hit;
                draw_popup();
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
                TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_drag != 0) {
                if (g_drag == 1) write_brightness(g_now.brightness, true);
                g_drag = 0;
                g_drag_pid = 0;
                ReleaseCapture();
                draw_popup();
                return 0;
            }
            int hit = hit_test(l, p);
            if (hit >= kHitAppMuteBase && hit < kHitAppMuteBase + l.app_count) {
                toggle_app_mute(g_apps[hit - kHitAppMuteBase].pid);
                draw_popup();
                return 0;
            }
            switch (hit) {
                case kHitMixerBack:
                    g_mixer_view = false;
                    g_hover = kHitNone;
                    draw_popup();
                    break;
                case kHitAndroidSound:
                    if (g_now.android_valid) {
                        hide();
                        ui::to_android(L"settings", L"sound");
                    }
                    break;
                case kHitTile0:
                    hide();
                    if (g_now.android_valid) ui::to_android(L"settings", L"internet");
                    else ui::open(L"control.exe", L"ncpa.cpl");
                    break;
                case kHitTile1:
                    if (g_now.android_valid) {
                        hide();
                        ui::to_android(L"settings", L"bluetooth");
                    }
                    break;
                case kHitTile2:
                    if (!g_now.nfc_present) {
                        g_now.awake = !g_now.awake;
                        ui::to_android(L"awake", L"");
                        draw_popup();
                    } else {
                        hide();
                        ui::to_android(L"settings", L"nfc");
                    }
                    break;
                case kHitTile3:
                    hide();
                    if (g_now.android_valid) ui::to_android(L"settings", L"battery_saver");
                    else ui::open(L"control.exe", L"powercfg.cpl");
                    break;
                case kHitBatFooter:
                    hide();
                    ui::open(L"control.exe", L"powercfg.cpl");
                    break;
                case kHitBrightIcon:
                    write_brightness(0, true);
                    draw_popup();
                    break;
                case kHitTile4:
                    hide();
                    ui::to_android(L"external", L"");
                    break;
                case kHitTile5:
                    g_now.mouse_mode = !g_now.mouse_mode;
                    ui::to_android(L"mouse", L"");
                    draw_popup();
                    break;
                case kHitMute:
                    write_mute(!g_now.muted);
                    draw_popup();
                    taskbar::changed();
                    break;
                case kHitKeyboard:
                    hide();
                    ui::to_android(L"keyboard", L"");
                    break;
                case kHitSoundMixer:
                    g_mixer_view = true;
                    g_hover = kHitNone;
                    query_app_audio();
                    draw_popup();
                    break;
                case kHitAppMenu:
                    hide();
                    ui::to_android(L"menu", L"");
                    break;
                default:
                    break;
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (g_drag != 0) {
                g_drag = 0;
                g_drag_pid = 0;
                draw_popup();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT wp_pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(w, &wp_pt);
            if (Canvas::from_right) {
                RECT cr;
                if (GetClientRect(w, &cr)) wp_pt.x = cr.right - 1 - wp_pt.x;
            }
            int steps = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            if (steps == 0) steps = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
            if (l.mixer) {
                for (int i = 0; i < l.app_count; ++i) {
                    RECT row_r{0, l.app[i].title.top, l.w, l.app[i].hit.bottom};
                    if (PtInRect(&row_r, wp_pt)) {
                        write_app_volume(g_apps[i].pid, g_apps[i].volume + steps * 5);
                        draw_popup();
                        return 0;
                    }
                }
            }
            if (!l.mixer && g_now.has_brightness && PtInRect(&l.bright_hit, wp_pt)) {
                write_brightness(std::max(1, g_now.brightness + steps * 5), true);
                draw_popup();
            } else {
                wheel(GET_WHEEL_DELTA_WPARAM(wp));
                draw_popup();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_hover != kHitNone) {
                g_hover = kHitNone;
                draw_popup();
            }
            return 0;
        case WM_CLOSE:
            hide();
            return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

}  // namespace

// ---- public API ---------------------------------------------------------------------------------

void init() {
    g_popup = ui::popup(L"PntQuickStatus", popup_proc);
    g_net_at = 0;
    refresh();
}

bool refresh() {
    Snapshot next = g_now;
    query_battery(next);
    const bool got_android = query_android(next);
    const ULONGLONG now = GetTickCount64();
    if (g_drag == 1 || (g_bright_sent_at != 0 && now - g_bright_sent_at < 350)) {
        next.brightness = g_now.brightness;
        next.own_brightness = g_now.own_brightness;
    }
    int v = next.volume;
    bool m = next.muted;
    if (query_sound(v, m)) {
        next.has_sound = true;
        if (g_drag != 2) {
            next.volume = v;
            next.muted = m;
        }
    }
    if (!got_android) {
        if (g_net_at == 0 || now - g_net_at >= 10000) {
            ask_network();
            g_net_at = now;
        }
        take_network(next);
    }
    const bool bar_changed = !g_now.bar_same(next);
    const bool any_changed = bar_changed || !g_now.all_same(next);
    g_now = std::move(next);
    if (g_shown && any_changed) draw_popup();
    return bar_changed;
}

int width(Room room) {
    if (room == Room::Little) return px(10) + px(24);
    int w = px(10) + px(25) + px(25);  // the network and the volume
    if (g_now.battery >= 0) w += px(25) + (room == Room::Much ? px(34) : 0);
    return w;
}

int height_vertical() {
    return px(8) + px(24) + px(24) + (g_now.battery >= 0 ? px(26) : 0);
}

int height_vertical_wide() { return px(44); }

bool has_android() { return g_now.android_valid; }
bool mouse_mode() { return g_now.host_valid && (!g_now.android_valid || g_now.mouse_mode); }

void draw_vertical_wide(Canvas &c, const RECT &r, bool hover) {
    const COLORREF bg = (g_shown || hover) ? (g_shown ? ui::kActive : ui::kHover) : ui::kBar;
    if (g_shown || hover) {
        c.round({r.left + px(4), r.top + px(2), r.right - px(4), r.bottom - px(2)}, px(6), bg);
    }
    const bool has_battery = g_now.battery >= 0;
    const int cw = std::max<int>(1, (r.right - r.left - px(12)) / (has_battery ? 3 : 2));
    const int x0 = r.left + px(6);
    draw_net_icon(c, {x0, r.top, x0 + cw, r.bottom}, g_now.net, g_now.net_bars, 15);
    c.symbol(volume_glyph(g_now.volume, g_now.muted), {x0 + cw, r.top, x0 + 2 * cw, r.bottom},
             g_now.muted ? ui::kFaint : ui::kText, 15);
    if (!has_battery) return;
    RECT br{x0 + 2 * cw, r.top, x0 + 3 * cw, r.bottom};
    const int mid = r.top + (r.bottom - r.top) * 58 / 100;
    draw_battery_icon(c, {br.left, br.top + px(3), br.right, mid}, g_now.battery, g_now.charging, g_now.battery_saver, bg);
    wchar_t pct[12];
    wsprintfW(pct, L"%d%%", std::max(0, g_now.battery));
    c.text(pct, {br.left, mid - px(2), br.right, br.bottom - px(2)}, ui::kText, ui::font(10), DT_CENTER);
}

void draw_vertical(Canvas &c, const RECT &r, bool hover) {
    const COLORREF bg = (g_shown || hover) ? (g_shown ? ui::kActive : ui::kHover) : ui::kBar;
    if (g_shown || hover) {
        c.round({r.left + px(3), r.top + px(2), r.right - px(3), r.bottom - px(2)}, px(4), bg);
    }
    int y = r.top + px(4);
    draw_net_icon(c, {r.left, y, r.right, y + px(24)}, g_now.net, g_now.net_bars, 14);
    y += px(24);
    c.symbol(volume_glyph(g_now.volume, g_now.muted), {r.left, y, r.right, y + px(24)},
             g_now.muted ? ui::kFaint : ui::kText, 14);
    if (g_now.battery < 0) return;
    y += px(24);
    draw_battery_icon(c, {r.left, y, r.right, y + px(24)}, g_now.battery, g_now.charging, g_now.battery_saver, bg);
}

void draw(Canvas &c, const RECT &r, bool hover, Room room) {
    const COLORREF bg = (g_shown || hover) ? (g_shown ? ui::kActive : ui::kHover) : ui::kBar;
    if (g_shown || hover) {
        c.round({r.left + px(2), r.top + px(3), r.right - px(2), r.bottom - px(3)}, px(4), bg);
    }
    int x = r.left + px(5);
    const auto battery = [&] {
        draw_battery_icon(c, {x, r.top, x + px(24), r.bottom}, g_now.battery, g_now.charging, g_now.battery_saver, bg);
    };
    if (room == Room::Little && g_now.battery >= 0) return battery();
    draw_net_icon(c, {x, r.top, x + px(24), r.bottom}, g_now.net, g_now.net_bars, 15);
    if (room == Room::Little) return;
    x += px(25);

    c.symbol(volume_glyph(g_now.volume, g_now.muted), {x, r.top, x + px(24), r.bottom},
             g_now.muted ? ui::kFaint : ui::kText, 15);
    x += px(25);

    if (g_now.battery < 0) return;  // a computer without one, as in Windows
    battery();
    if (room != Room::Much) return;
    x += px(26);
    wchar_t pct[12];
    wsprintfW(pct, L"%d%%", std::max(0, g_now.battery));
    c.text(pct, {x, r.top, r.right - px(3), r.bottom}, ui::kText, ui::font(11), DT_LEFT);
}

void tip(wchar_t *out, int cap) {
    std::wstring s = net_label(g_now);
    if (g_now.net != NetKind::Offline) {
        if (!g_now.net_detail.empty()) {
            s += L" (";
            s += g_now.net_detail;
            s += L")";
        } else if (!g_now.ip.empty()) {
            s += L" (";
            s += g_now.ip;
            s += L")";
        }
    }
    s += L"\n";
    s += text_of(Text::Volume);
    s += L": ";
    if (g_now.muted) {
        s += text_of(Text::Muted);
    } else {
        wchar_t v[16];
        wsprintfW(v, L"%d%%", g_now.volume);
        s += v;
    }
    {
        wchar_t b[64];
        wsprintfW(b, L"\n%d%% \u00B7 %s", std::max(0, g_now.battery), battery_state_text(g_now));
        s += b;
    }
    lstrcpynW(out, s.c_str(), cap);
}

bool shown() { return g_shown; }

void toggle() {
    if (g_shown) return hide();
    g_mixer_view = false;
    refresh();
    g_shown = true;
    g_opened = GetTickCount64();
    g_hover = kHitNone;
    draw_popup();
    ShowWindow(g_popup, SW_SHOW);
    SetForegroundWindow(g_popup);
    // Ask the host (Android, Linux, or macOS) for a fresh status snapshot when opened.
    if (g_now.host_valid) ui::to_android(L"status", L"");
    SetTimer(g_popup, kSlide, ui::kSlideTick, nullptr);
    SetTimer(g_popup, kTick, 200, nullptr);
    taskbar::changed();
}

void open_mixer() {
    g_mixer_view = true;
    refresh();
    query_app_audio();
    g_shown = true;
    g_opened = GetTickCount64();
    g_hover = kHitNone;
    draw_popup();
    ShowWindow(g_popup, SW_SHOW);
    SetForegroundWindow(g_popup);
    SetTimer(g_popup, kSlide, ui::kSlideTick, nullptr);
    SetTimer(g_popup, kTick, 200, nullptr);
    taskbar::changed();
}

void hide() {
    if (!g_shown) return;
    g_shown = false;
    g_mixer_view = false;
    g_drag = 0;
    g_drag_pid = 0;
    g_hover = kHitNone;
    KillTimer(g_popup, kSlide);
    KillTimer(g_popup, kTick);
    ShowWindow(g_popup, SW_HIDE);
    taskbar::changed();
}

void fit() { draw_popup(); }

void wheel(int delta) {
    if (delta == 0) return;
    int steps = delta / WHEEL_DELTA;
    if (steps == 0) steps = delta > 0 ? 1 : -1;
    int next = std::clamp(g_now.volume + steps * 5, 0, 100);
    write_volume(next, true);
    taskbar::changed();
}

}  // namespace status
