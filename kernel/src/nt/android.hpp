// \Device\PntAndroid, by which our shell hands files to Android's programs.
#pragma once
#include "../nt.hpp"

namespace pn {

// The input is "open" or "share", a tab, and a Windows path or an address, in UTF-16; or "menu" and a tab, for the app's menu;
// or "taskbar", a tab and where the taskbar's button for that menu is, in thousandths of the screen's width, 0 while it is covered.
// Quick Settings have some of their own: "external", "mouse", "keyboard" and "awake" turn something of the app on or off, "settings" opens a page
// of Android's, "brightness" is 1 to 100, or 0 for Android's own, and "status" asks the app to tell what there is now. That comes as an `S` line
// (win32k/host.cpp) and is read with phone_status::kIoctlQuery.
// "carried", a tab and numbers are for files that are dragged here from outside (shell/carry.cpp).
NTSTATUS android_ioctl(u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info);

}  // namespace pn
