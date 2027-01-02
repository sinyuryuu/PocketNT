#include "../../kernel/src/media_path.hpp"
#include <cassert>
#include <cstdio>
#include <string>

int main() {
    using namespace pn;
    assert(!media_api_supported(0));
    assert(!media_api_supported(26) && !media_api_supported(27));
    assert(media_api_supported(28) && media_api_supported(35));
    for (auto prefix : {u"C:\\WINDOWS\\", u"%SYSTEMROOT%\\", u"\\SYSTEMROOT\\"}) {
        std::u16string system(prefix);
        assert(aac_system_directory(system + u"SYSTEM32\\MSAUDDECMFT.DLL") == u"System32");
        assert(aac_system_directory(system + u"SYSWOW64\\MSAUDDECMFT.DLL") == u"SysWOW64");
        assert(video_system_directory(system + u"SYSTEM32\\MSMPEG2VDEC.DLL") == u"System32");
        assert(video_system_directory(system + u"SYSWOW64\\MSMPEG2VDEC.DLL") == u"SysWOW64");
    }
    assert(aac_system_directory(u"C:\\APPS\\MSAUDDECMFT.DLL").empty());
    assert(aac_system_directory(u"%SYSTEMROOTX%\\SYSTEM32\\MSAUDDECMFT.DLL").empty());
    assert(aac_system_directory(u"C:\\WINDOWS\\SYSTEM32\\OTHER.DLL").empty());
    assert(aac_system_directory(u"C:\\WINDOWS\\SYSTEM32\\MSAUDDECMFT.DLL.EXTRA").empty());
    assert(video_system_directory(u"C:\\APPS\\MSMPEG2VDEC.DLL").empty());
    assert(video_system_directory(u"%SYSTEMROOTX%\\SYSTEM32\\MSMPEG2VDEC.DLL").empty());
    assert(video_system_directory(u"C:\\WINDOWS\\SYSTEM32\\OTHER.DLL").empty());
    assert(video_system_directory(u"C:\\WINDOWS\\SYSTEM32\\MSMPEG2VDEC.DLL.EXTRA").empty());
    puts("media path and API checks passed");
}
