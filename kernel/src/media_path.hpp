#pragma once
#include <string_view>

namespace pn {

constexpr bool media_api_supported(int api) { return api >= 28; }

// The caller folds the registry value to upper case. Match only the inbox
// decoder paths, including the expandable form used by COM registrations.
constexpr std::u16string_view aac_system_directory(std::u16string_view path) {
    for (auto prefix : {u"C:\\WINDOWS\\", u"%SYSTEMROOT%\\", u"\\SYSTEMROOT\\"}) {
        const std::u16string_view base(prefix);
        if (!path.starts_with(base)) continue;
        const auto rest = path.substr(base.size());
        if (rest == u"SYSTEM32\\MSAUDDECMFT.DLL") return u"System32";
        if (rest == u"SYSWOW64\\MSAUDDECMFT.DLL") return u"SysWOW64";
    }
    return {};
}

// The inbox DTV-DVD/MPEG decoder module. Its DTV-DVD and MPEG classes are
// reached through the kernel's pntmpeg alias.
constexpr std::u16string_view video_system_directory(std::u16string_view path) {
    for (auto prefix : {u"C:\\WINDOWS\\", u"%SYSTEMROOT%\\", u"\\SYSTEMROOT\\"}) {
        const std::u16string_view base(prefix);
        if (!path.starts_with(base)) continue;
        const auto rest = path.substr(base.size());
        if (rest == u"SYSTEM32\\MSMPEG2VDEC.DLL") return u"System32";
        if (rest == u"SYSWOW64\\MSMPEG2VDEC.DLL") return u"SysWOW64";
    }
    return {};
}

}  // namespace pn
