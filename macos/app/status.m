#import "status.h"

#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/ps/IOPSKeys.h>
#import <objc/message.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_media.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static NSString* sanitize_detail(NSString* s) {
    if (!s.length) return @"";
    NSString* cleaned = [[s stringByReplacingOccurrencesOfString:@"\t" withString:@" "]
        stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    cleaned = [cleaned stringByReplacingOccurrencesOfString:@"\r" withString:@" "];
    if (cleaned.length > 60) cleaned = [cleaned substringToIndex:60];
    return cleaned;
}

static uint32_t probe_battery(bool* saver_on) {
    *saver_on = false;
    @try {
        *saver_on = NSProcessInfo.processInfo.lowPowerModeEnabled;
    } @catch (NSException* ignored) {
        (void)ignored;
    }

    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (!info) return 0;
    CFArrayRef list = IOPSCopyPowerSourcesList(info);
    uint32_t state = 0;
    if (list) {
        const CFIndex count = CFArrayGetCount(list);
        for (CFIndex i = 0; i < count; ++i) {
            CFTypeRef src = CFArrayGetValueAtIndex(list, i);
            CFDictionaryRef desc = src ? IOPSGetPowerSourceDescription(info, src) : NULL;
            if (!desc) continue;
            CFStringRef type = CFDictionaryGetValue(desc, CFSTR(kIOPSTypeKey));
            if (!type || CFGetTypeID(type) != CFStringGetTypeID() ||
                CFStringCompare(type, CFSTR(kIOPSInternalBatteryType), 0) != kCFCompareEqualTo)
                continue;
            int cur = 0, max_v = 0;
            CFNumberRef n_cur = CFDictionaryGetValue(desc, CFSTR(kIOPSCurrentCapacityKey));
            CFNumberRef n_max = CFDictionaryGetValue(desc, CFSTR(kIOPSMaxCapacityKey));
            if (!n_cur || !n_max || CFGetTypeID(n_cur) != CFNumberGetTypeID() || CFGetTypeID(n_max) != CFNumberGetTypeID())
                continue;
            if (!CFNumberGetValue(n_cur, kCFNumberIntType, &cur) || !CFNumberGetValue(n_max, kCFNumberIntType, &max_v) || max_v <= 0)
                continue;
            int pct = (int)((100LL * cur + max_v / 2) / max_v);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            state = 0x100u | (uint32_t)pct;

            CFStringRef pstate = CFDictionaryGetValue(desc, CFSTR(kIOPSPowerSourceStateKey));
            const bool on_ac = pstate && CFGetTypeID(pstate) == CFStringGetTypeID() &&
                               CFStringCompare(pstate, CFSTR(kIOPSACPowerValue), 0) == kCFCompareEqualTo;
            CFBooleanRef chg = CFDictionaryGetValue(desc, CFSTR(kIOPSIsChargingKey));
            const bool is_charging = chg && CFGetTypeID(chg) == CFBooleanGetTypeID() && CFBooleanGetValue(chg);
            if (on_ac || is_charging) state |= 0x200u;
            if (is_charging) state |= 0x400u;
            else if (!on_ac) state |= 0x800u;
            if (*saver_on) state |= 0x1000u;
            break;
        }
        CFRelease(list);
    }
    CFRelease(info);
    return state;
}

static bool iface_is_wifi(const char* name) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    struct ifmediareq ifmr;
    memset(&ifmr, 0, sizeof ifmr);
    snprintf(ifmr.ifm_name, sizeof ifmr.ifm_name, "%s", name);
    bool wifi = false;
    if (ioctl(fd, SIOCGIFMEDIA, &ifmr) == 0) {
        wifi = IFM_TYPE(ifmr.ifm_active) == IFM_IEEE80211;
    }
    close(fd);
    return wifi;
}

static void probe_corewlan_optional(NSString* iface, uint32_t* bars, NSString** ssid_out) {
    @try {
        static BOOL loaded = NO;
        if (!loaded) {
            loaded = YES;
            [[NSBundle bundleWithPath:@"/System/Library/Frameworks/CoreWLAN.framework"] load];
        }
        Class cls = NSClassFromString(@"CWWiFiClient");
        if (!cls) return;
        id client = ((id (*)(id, SEL))objc_msgSend)(cls, sel_registerName("sharedWiFiClient"));
        if (!client) return;
        id wi = iface.length
            ? ((id (*)(id, SEL, id))objc_msgSend)(client, sel_registerName("interfaceWithName:"), iface)
            : ((id (*)(id, SEL))objc_msgSend)(client, sel_registerName("interface"));
        if (!wi) return;
        NSInteger rssi = ((NSInteger (*)(id, SEL))objc_msgSend)(wi, sel_registerName("rssiValue"));
        if (rssi < 0 && rssi > -120) {
            if (rssi >= -55) *bars = 4;
            else if (rssi >= -65) *bars = 3;
            else if (rssi >= -75) *bars = 2;
            else if (rssi >= -85) *bars = 1;
            else *bars = 0;
        }
        NSString* ssid = ((id (*)(id, SEL))objc_msgSend)(wi, sel_registerName("ssid"));
        if ([ssid isKindOfClass:NSString.class] && ssid.length) *ssid_out = sanitize_detail(ssid);
    } @catch (NSException* ignored) {
        (void)ignored;
    }
}

static void probe_network(uint32_t* net_type, uint32_t* net_bars, bool* vpn, NSString** detail) {
    *net_type = 0;  // kNetOffline
    *net_bars = 4;
    *vpn = false;
    *detail = @"";

    struct ifaddrs* list = NULL;
    if (getifaddrs(&list) != 0 || !list) return;

    NSString* wifi_if = nil, *wifi_ip = nil;
    NSString* eth_if = nil, *eth_ip = nil;
    NSString* vpn_if = nil;

    for (struct ifaddrs* it = list; it; it = it->ifa_next) {
        if (!it->ifa_name || !it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
        if (!(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_RUNNING) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        char ipbuf[INET_ADDRSTRLEN] = {0};
        struct sockaddr_in* sin = (struct sockaddr_in*)it->ifa_addr;
        if (!inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof ipbuf)) continue;
        if (strncmp(ipbuf, "169.254.", 8) == 0 || strncmp(ipbuf, "127.", 4) == 0) continue;

        const char* n = it->ifa_name;
        if (strncmp(n, "utun", 4) == 0 || strncmp(n, "ppp", 3) == 0 || strncmp(n, "ipsec", 5) == 0) {
            *vpn = true;
            if (!vpn_if) vpn_if = @(n);
            continue;
        }
        if (strncmp(n, "en", 2) == 0) {
            if (iface_is_wifi(n)) {
                if (!wifi_if) wifi_if = @(n), wifi_ip = @(ipbuf);
            } else {
                if (!eth_if) eth_if = @(n), eth_ip = @(ipbuf);
            }
        }
    }
    freeifaddrs(list);

    if (eth_if) {
        *net_type = 3;  // kNetEthernet
        *detail = eth_ip ?: eth_if;
    } else if (wifi_if) {
        *net_type = 1;  // kNetWifi
        NSString* ssid = @"";
        probe_corewlan_optional(wifi_if, net_bars, &ssid);
        *detail = ssid.length ? ssid : (wifi_ip ?: @"");
    } else if (vpn_if) {
        *net_type = 4;  // kNetVpnOnly
        *detail = vpn_if;
    }
}

void host_status_query(NSString* _Nonnull * _Nonnull batteryLine, NSString* _Nonnull * _Nonnull statusLine) {
    uint32_t bat = 0, net_type = 0, net_bars = 4;
    bool saver_on = false, vpn = false;
    NSString* net_detail = @"";
    @try {
        bat = probe_battery(&saver_on);
        probe_network(&net_type, &net_bars, &vpn, &net_detail);
    } @catch (NSException* ignored) {
        (void)ignored;
    }
    uint32_t flags = (1u << 0) /*kValid*/ | (1u << 14) /*kHostDesktop*/ | (1u << 16) /*kBatterySaverPresent*/;
    if (saver_on) flags |= (1u << 6) /*kBatterySaver*/;
    if (vpn) flags |= (1u << 11) /*kVpn*/;

    *batteryLine = [NSString stringWithFormat:@"B %u", bat];
    *statusLine = [NSString stringWithFormat:@"S %u %u %u 50\t%@\t", flags, net_type, net_bars, sanitize_detail(net_detail)];
}
