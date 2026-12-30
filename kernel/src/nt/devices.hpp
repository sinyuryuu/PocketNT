// The devices that programs are told of (nt/devices.cpp).
#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../nt.hpp"
#include "../registry.hpp"

namespace pn {

struct ListedDevice {
    std::u16string id;                                      // below Enum, such as ROOT\DISK\0000
    std::u16string cls;                                     // its class, a GUID in braces; none for the root of the tree
    std::vector<std::pair<const char16_t*, std::u16string>> values, driver;  // of its key and of its driver's, all text
    std::u16string driver_key;                              // {class}\0000
    std::u16string parent;                                  // the id of what it is below in the tree; none for the root
    bool operator==(const ListedDevice& d) const { return id == d.id && driver_key == d.driver_key; }
};
using Devices = std::shared_ptr<const std::vector<ListedDevice>>;
// As they were when this program last looked: it looks again when it asks for the list, or for a scan.
Devices listed_devices();
bool has_devices(const std::u16string& cls);  // whether there may be some of this class, without looking

// The one monitor, which programs ask for its size and its name: the path of its interface, \\?\DISPLAY#PNT0001#...#{...}, and its EDID,
// which its key in the registry has, as the screen is now.
constexpr const char16_t* kMonitorId = u"DISPLAY\\PNT0001\\1&0&UID0";
constexpr u16 kMonitorMaker = 0xD441, kMonitorProduct = 1;  // "PNT", as it is in the EDID
std::u16string monitor_path();
std::vector<u8> monitor_edid();

// Devices and classes, by their names: ROOT\DISK\0000, {class}.
enum class Listed { Device, Class };
struct PropertyKey {
    Guid set;
    u32 pid;
};
enum PropertyType : u32 { kUint32 = 0x7, kUint64 = 0x9, kGuid = 0xD, kFileTime = 0x10, kBoolean = 0x11, kString = 0x12, kIndirect = 0x19, kStrings = 0x2012 };  // DEVPROP_TYPE_*
struct DeviceProperty {
    NTSTATUS status = st::SUCCESS;
    u32 type = 0;
    std::vector<u8> data;
};
std::vector<std::u16string> all_listed(Listed what);
std::vector<PropertyKey> properties_of(Listed what, const std::u16string& name);
DeviceProperty property_of(Listed what, const std::u16string& name, const PropertyKey& key);

// The Plug and Play manager's requests, \Device\DeviceApi\CMApi.
NTSTATUS cmapi_ioctl(u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info);
// Queries, \Device\DeviceApi\Dev\Query (nt/devquery.cpp). `state` is what is kept of one; PENDING: there is nothing to say yet.
NTSTATUS devquery_ioctl(std::shared_ptr<void>& state, u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info);

}  // namespace pn
