#include "status.hpp"
#include "../../driver/common/status.hpp"

#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace host_status {
namespace {

std::string read_line(const std::string& path) {
    std::ifstream f(path);
    if (!f) return "";
    std::string s;
    std::getline(f, s);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') s.pop_back();
    return s;
}

bool dir_exists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool file_exists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string sanitize(std::string s) {
    for (char& c : s)
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > 60) s.resize(60);
    return s;
}

bool starts_with_any(const std::string& s, std::initializer_list<const char*> prefixes) {
    for (const char* p : prefixes)
        if (s.rfind(p, 0) == 0) return true;
    return false;
}

// Wireless Extensions SIOCGIWESSID (0x8B1B) without requiring <linux/wireless.h> headers.
std::string query_ssid_ioctl(const std::string& iface) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return "";
    struct IwPoint {
        void* pointer;
        uint16_t length;
        uint16_t flags;
    };
    struct IwReq {
        char name[IFNAMSIZ];
        IwPoint essid;
        char pad[16];
    } req{};
    char essid[64]{};
    std::snprintf(req.name, sizeof req.name, "%s", iface.c_str());
    req.essid.pointer = essid;
    req.essid.length = sizeof(essid) - 1;
    std::string out;
    if (ioctl(fd, 0x8B1B, &req) == 0 && req.essid.length > 0 && req.essid.length < sizeof(essid)) {
        out.assign(essid, req.essid.length);
    }
    close(fd);
    return sanitize(std::move(out));
}

uint32_t wifi_bars_from_proc(const std::string& iface) {
    std::ifstream f("/proc/net/wireless");
    if (!f) return 4;
    std::string line;
    while (std::getline(f, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = line.substr(0, colon);
        size_t start = name.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        name = name.substr(start);
        if (name != iface) continue;
        double status = 0, link = 0, level = 0;
        if (std::sscanf(line.c_str() + colon + 1, "%lf %lf %lf", &status, &link, &level) >= 3) {
            if (level < 0) {  // dBm
                if (level >= -55) return 4;
                if (level >= -65) return 3;
                if (level >= -75) return 2;
                if (level >= -85) return 1;
                return 0;
            }
            if (link > 0 && link <= 70) {
                return static_cast<uint32_t>(std::clamp(static_cast<int>(link * 4 / 70 + 0.5), 0, 4));
            }
        }
        break;
    }
    return 4;
}

std::string default_route_iface() {
    std::ifstream f("/proc/net/route");
    if (!f) return "";
    std::string line;
    std::getline(f, line);  // header
    while (std::getline(f, line)) {
        char iface[64]{};
        unsigned long dest = 1, gw = 0, flags = 0;
        if (std::sscanf(line.c_str(), "%63s %lx %lx %lx", iface, &dest, &gw, &flags) >= 4) {
            if (dest == 0 && (flags & 0x3u) == 0x3u) return iface;
        }
    }
    return "";
}

uint32_t probe_battery(bool& saver_present, bool& saver_on) {
    saver_present = false;
    saver_on = false;
    if (file_exists("/sys/firmware/acpi/platform_profile")) {
        const std::string prof = read_line("/sys/firmware/acpi/platform_profile");
        if (!prof.empty()) {
            saver_present = true;
            saver_on = (prof == "low-power");
        }
    }
    DIR* dir = opendir("/sys/class/power_supply");
    if (!dir) return 0;
    bool has_bat = false, ac_online = false, charging = false, discharging = false;
    int pct = -1;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string base = std::string("/sys/class/power_supply/") + e->d_name;
        const std::string type = read_line(base + "/type");
        if (type == "Mains") {
            if (read_line(base + "/online") == "1") ac_online = true;
            continue;
        }
        if (type != "Battery" || has_bat) continue;
        if (read_line(base + "/scope") == "Device") continue;  // skip wireless mice/keyboards
        if (read_line(base + "/present") == "0") continue;
        const std::string cap = read_line(base + "/capacity");
        if (cap.empty()) continue;
        char* end = nullptr;
        long v = std::strtol(cap.c_str(), &end, 10);
        if (end == cap.c_str() || v < 0 || v > 100) continue;
        has_bat = true;
        pct = static_cast<int>(v);
        const std::string st = read_line(base + "/status");
        if (st == "Charging") charging = true;
        else if (st == "Discharging") discharging = true;
        else if (st == "Full" || st == "Not charging") ac_online = true;
    }
    closedir(dir);
    if (!has_bat || pct < 0) return 0;
    uint32_t state = 0x100u | static_cast<uint32_t>(pct);
    if (ac_online || charging) state |= 0x200u;
    if (charging) state |= 0x400u;
    if (discharging) state |= 0x800u;
    if (saver_on) state |= 0x1000u;
    return state;
}

void probe_network(uint32_t& net_type, uint32_t& net_bars, bool& vpn, std::string& detail) {
    net_type = phone_status::kNetOffline;
    net_bars = 4;
    vpn = false;
    detail.clear();

    const std::string def = default_route_iface();
    std::string chosen = def;
    std::string chosen_ip;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0 && list) {
        for (ifaddrs* it = list; it; it = it->ifa_next) {
            if (!it->ifa_name || !(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_RUNNING) || (it->ifa_flags & IFF_LOOPBACK)) continue;
            const std::string name = it->ifa_name;
            if (starts_with_any(name, {"tun", "tap", "wg", "tailscale", "ppp", "utun"})) vpn = true;
            if (it->ifa_addr && it->ifa_addr->sa_family == AF_INET) {
                char ipbuf[INET_ADDRSTRLEN]{};
                auto* sin = reinterpret_cast<sockaddr_in*>(it->ifa_addr);
                if (inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof ipbuf)) {
                    if (chosen.empty()) chosen = name;
                    if (name == chosen && chosen_ip.empty()) chosen_ip = ipbuf;
                }
            }
        }
        freeifaddrs(list);
    }
    if (chosen.empty()) return;

    const std::string net_dir = "/sys/class/net/" + chosen;
    if (dir_exists(net_dir + "/wireless") || dir_exists(net_dir + "/phy80211")) {
        net_type = phone_status::kNetWifi;
        net_bars = wifi_bars_from_proc(chosen);
        detail = query_ssid_ioctl(chosen);
        if (detail.empty()) detail = chosen_ip;
    } else if (starts_with_any(chosen, {"wwan", "wwp", "rmnet", "cdc-wdm"})) {
        net_type = phone_status::kNetCellular;
        detail = chosen_ip;
    } else if (starts_with_any(chosen, {"tun", "tap", "wg", "tailscale", "ppp"})) {
        net_type = phone_status::kNetVpnOnly;
        detail = chosen;
    } else {
        net_type = phone_status::kNetEthernet;
        detail = chosen_ip.empty() ? chosen : chosen_ip;
    }
}

void probe_bluetooth(bool& present, bool& on) {
    present = false;
    on = false;
    if (DIR* dir = opendir("/sys/class/bluetooth")) {
        while (dirent* e = readdir(dir)) {
            if (std::strncmp(e->d_name, "hci", 3) == 0) {
                present = true;
                break;
            }
        }
        closedir(dir);
    }
    if (!present) return;
    bool saw_rfkill = false;
    if (DIR* dir = opendir("/sys/class/rfkill")) {
        while (dirent* e = readdir(dir)) {
            if (e->d_name[0] == '.') continue;
            const std::string base = std::string("/sys/class/rfkill/") + e->d_name;
            if (read_line(base + "/type") != "bluetooth") continue;
            saw_rfkill = true;
            if (read_line(base + "/soft") == "0" && read_line(base + "/hard") == "0") on = true;
        }
        closedir(dir);
    }
    if (!saw_rfkill) on = true;
}

std::string find_backlight_dir() {
    DIR* dir = opendir("/sys/class/backlight");
    if (!dir) return "";
    std::string chosen;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string base = std::string("/sys/class/backlight/") + e->d_name;
        if (file_exists(base + "/brightness") && file_exists(base + "/max_brightness")) {
            chosen = base;
            break;
        }
    }
    closedir(dir);
    return chosen;
}

bool probe_brightness(uint32_t& out_pct) {
    const std::string dir = find_backlight_dir();
    if (dir.empty()) return false;
    const std::string cur_s = read_line(dir + "/brightness");
    const std::string max_s = read_line(dir + "/max_brightness");
    if (cur_s.empty() || max_s.empty()) return false;
    const long cur = std::strtol(cur_s.c_str(), nullptr, 10);
    const long max_v = std::strtol(max_s.c_str(), nullptr, 10);
    if (max_v <= 0 || cur < 0) return false;
    out_pct = static_cast<uint32_t>(std::clamp<long>((cur * 100 + max_v / 2) / max_v, 1, 100));
    return true;
}

}  // namespace

Lines query() {
    Lines out{};
    bool saver_present = false, saver_on = false;
    const uint32_t bat = probe_battery(saver_present, saver_on);
    out.battery = "B " + std::to_string(bat);

    uint32_t net_type = phone_status::kNetOffline, net_bars = 4, bright = 50;
    bool vpn = false, bt_present = false, bt_on = false;
    std::string net_detail;
    probe_network(net_type, net_bars, vpn, net_detail);
    probe_bluetooth(bt_present, bt_on);
    const bool has_bright = probe_brightness(bright);

    uint32_t flags = phone_status::kValid | phone_status::kHostDesktop;
    if (bt_present) flags |= phone_status::kBtPresent;
    if (bt_on) flags |= phone_status::kBtOn;
    if (saver_present) flags |= phone_status::kBatterySaverPresent;
    if (saver_on) flags |= phone_status::kBatterySaver;
    if (vpn) flags |= phone_status::kVpn;
    if (has_bright) flags |= phone_status::kBrightnessPresent;

    char head[128];
    std::snprintf(head, sizeof head, "S %u %u %u %u\t", flags, net_type, net_bars, bright);
    out.status = std::string(head) + sanitize(net_detail) + "\t";
    return out;
}

void set_brightness(int percent) {
    if (percent <= 0 || percent > 100) return;
    const std::string dir = find_backlight_dir();
    if (dir.empty()) return;
    const long max_v = std::strtol(read_line(dir + "/max_brightness").c_str(), nullptr, 10);
    if (max_v <= 0) return;
    const long val = std::clamp<long>((max_v * percent + 50) / 100, 1, max_v);
    std::ofstream f(dir + "/brightness");
    if (f) f << val << "\n";
}

}  // namespace host_status
