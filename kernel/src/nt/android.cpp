#include "android.hpp"
#include "disc.hpp"

#include <algorithm>
#include <cstring>
#include <string>

#include "../../../driver/common/status.hpp"
#include "../fs.hpp"
#include "../linux.hpp"
#include "../log.hpp"
#include "../win32k/host.hpp"
#include "../win32k/window.hpp"

namespace pn {

NTSTATUS android_ioctl(u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info) {
    info = 0;
    if (code == phone_status::kIoctlQuery) {
        if (!out || out_len < sizeof(phone_status::Info)) return st::BUFFER_TOO_SMALL;
        phone_status::Info copy{};
        {
            win32k::UserGuard g;
            copy = win32k::display().phone;
        }
        if (on_linux()) copy.flags |= phone_status::kManyProcesses;
        std::memcpy(gp<void>(out), &copy, sizeof copy);
        info = sizeof copy;
        return st::SUCCESS;
    }
    if (code != 0x222000) return st::INVALID_DEVICE_REQUEST;
    const std::u16string text(gp<char16_t>(in), in_len / 2);
    const size_t tab = text.find(u'\t');
    if (tab == std::u16string::npos) return st::INVALID_PARAMETER;
    const std::u16string verb = text.substr(0, tab);
    std::string what = narrow(text.substr(tab + 1));
    if (verb == u"menu") return win32k::tell_display("menu ") ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    if (verb == u"external" || verb == u"mouse" || verb == u"keyboard" || verb == u"awake" || verb == u"status") {
        return win32k::tell_display(narrow(verb) + " ") ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    }
    if (verb == u"settings") {
        if (what != "internet" && what != "bluetooth" && what != "nfc" && what != "battery_saver" && what != "sound")
            return st::INVALID_PARAMETER;
        return win32k::tell_display("settings " + what) ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    }
    if (verb == u"brightness") {
        if (what.empty() || what.size() > 3 || !std::all_of(what.begin(), what.end(), [](char c) { return c >= '0' && c <= '9'; }))
            return st::INVALID_PARAMETER;
        return win32k::tell_display("brightness " + what) ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    }
    if (verb == u"taskbar") {  // where its button for the app's menu is, a number
        if (what.empty() || what.size() > 4 || !std::all_of(what.begin(), what.end(), [](char c) { return c >= '0' && c <= '9'; })) return st::INVALID_PARAMETER;
        return win32k::tell_display("taskbar " + what) ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    }
    // Files from outside that are dragged here: which ones, and what the window under the pointer would do with them. And those of Windows that
    // are dragged to the outside: which ones.
    if (verb == u"carried" || verb == u"handed") {
        if (what.empty() || what.size() > 20 || !std::all_of(what.begin(), what.end(), [](char c) { return (c >= '0' && c <= '9') || c == ' '; })) return st::INVALID_PARAMETER;
        return win32k::tell_display((verb == u"handed" ? "handed " : "carried ") + what) ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
    }
    if (verb == u"eject") return disc_eject();
    if (verb != u"open" && verb != u"share" && verb != u"mount") return st::INVALID_PARAMETER;
    if (what.compare(0, 7, "http://") != 0 && what.compare(0, 8, "https://") != 0 && what.compare(0, 7, "mailto:") != 0) {
        ResolvedPath rp;
        const NTSTATUS s = resolve_nt_path(dos_to_nt(text.substr(tab + 1)), rp);
        if (verb == u"mount" && (!nt_success(s) || !rp.exists))
            PN_INFO("[disc] mount '%s': status %08x, exists %d, host '%s'", what.c_str(), s, rp.exists, rp.host.c_str());
        if (!nt_success(s)) return s;
        if (!rp.exists) return st::OBJECT_NAME_NOT_FOUND;
        what = rp.host;
        if (verb == u"mount") return disc_mount(what);
    }
    if (std::any_of(what.begin(), what.end(), [](char c) { return c == '\n'; })) return st::INVALID_PARAMETER;
    return win32k::tell_display(narrow(verb) + " " + what) ? st::SUCCESS : 0xC00000A3 /* STATUS_DEVICE_NOT_READY */;
}

}  // namespace pn
