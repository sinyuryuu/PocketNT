#pragma once
#include <string>

// Safe, zero-dependency Linux host hardware probes (battery, network, Bluetooth, backlight).
// Missing sysfs/procfs entries or desktop hardware without batteries/radios are omitted cleanly.
namespace host_status {

struct Lines {
    std::string battery;  // "B <state>"
    std::string status;   // "S <flags> <net_type> <net_bars> <brightness>\t<net_detail>\t<bt_detail>"
};

Lines query();
void set_brightness(int percent);  // best-effort write to /sys/class/backlight/*; silent no-op if unavailable

}  // namespace host_status
