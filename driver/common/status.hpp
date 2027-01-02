// Live phone status shared between Android (PhoneStatus.java), the kernel (Display::phone),
// and pntshell.exe (shell/status.cpp) via \Device\PntAndroid.
#pragma once
#include <stdint.h>

namespace phone_status {

constexpr uint32_t kIoctlQuery = 0x222004;

constexpr uint32_t kValid = 1u << 0;
constexpr uint32_t kBtPresent = 1u << 1;
constexpr uint32_t kBtOn = 1u << 2;
constexpr uint32_t kBtConnected = 1u << 3;
constexpr uint32_t kNfcPresent = 1u << 4;
constexpr uint32_t kNfcOn = 1u << 5;
constexpr uint32_t kBatterySaver = 1u << 6;
constexpr uint32_t kExternalConnected = 1u << 7;
constexpr uint32_t kExternalActive = 1u << 8;
constexpr uint32_t kMouseMode = 1u << 9;
constexpr uint32_t kAwake = 1u << 10;
constexpr uint32_t kVpn = 1u << 11;
constexpr uint32_t kOwnBrightness = 1u << 12;  // chosen in Quick Settings; otherwise it is Android's
constexpr uint32_t kManyProcesses = 1u << 13;  // not Android, which ends apps with too many; from the kernel, also without kValid
constexpr uint32_t kHostDesktop = 1u << 14;    // Linux/macOS desktop host (not Android)
constexpr uint32_t kBrightnessPresent = 1u << 15;
constexpr uint32_t kBatterySaverPresent = 1u << 16;

constexpr uint32_t kNetOffline = 0;
constexpr uint32_t kNetWifi = 1;
constexpr uint32_t kNetCellular = 2;
constexpr uint32_t kNetEthernet = 3;
constexpr uint32_t kNetVpnOnly = 4;

struct Info {
    uint32_t flags;
    uint32_t net_type;
    uint32_t net_bars;    // 0..4
    uint32_t brightness;  // 0..100
    char net_detail[64];  // UTF-8: who the mobile network is of
    char bt_detail[64];   // UTF-8: the headphones or speakers that play
};

}  // namespace phone_status
