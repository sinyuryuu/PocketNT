#pragma once
#import <Foundation/Foundation.h>

// Safe macOS host status probe (battery, low-power mode, Wi-Fi/Ethernet/VPN).
// Returns ready-to-send socket lines ("B ..." and "S ..."); never crashes on desktop Macs or restricted sandboxes.
void host_status_query(NSString* _Nonnull * _Nonnull batteryLine, NSString* _Nonnull * _Nonnull statusLine);
