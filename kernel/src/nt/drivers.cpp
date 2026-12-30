// The database of the driver store: which packages of drivers there are, by which names, and for which devices. For Windows these
// are things of Plug and Play as devices are and the classes of them, and setupapi, pnputil and the service that adds a package ask
// the kernel for them by kind and name. Each is a key of the registry, which who makes it fills in.
//
// There are two of these: SYSTEM is Windows' own, in the hive of that name, and DRIVERS has what was added. @SYSTEM:name means one
// of them, and a name alone the first that has it.
//
// Nothing here runs a driver: they are made for Windows' own kernel.
#include "drivers.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "../log.hpp"
#include "../object.hpp"
#include "../registry.hpp"

namespace pn {

namespace {

constexpr u32 kClass = 2, kDatabase = 0x10001, kPackage = 0x10002, kInf = 0x10003, kFile = 0x10004, kDeviceId = 0x10005;
constexpr const char16_t* kConfigurable = u"\\{8163eb01-142c-4f7a-94e1-a274cc47dbba}\\0012";
constexpr const char16_t* kDatabases[] = {u"SYSTEM", u"DRIVERS"};

bool known(u32 kind) { return kind == kClass || (kind >= kDatabase && kind <= kDeviceId); }

// The key where a database has its things of a kind.
std::u16string place(u32 kind, const std::u16string& database) {
    std::u16string at = u"\\Registry\\Machine\\" + database + u"\\DriverDatabase";
    if (kind == kPackage) at += u"\\DriverPackages";
    if (kind == kInf) at += u"\\DriverInfFiles";
    if (kind == kDeviceId) at += u"\\DeviceIds";
    if (kind == kFile) at += u"\\DriverFiles";
    return at;
}

std::shared_ptr<RegNode> find_key(const std::u16string& path) {
    std::shared_ptr<RegNode> n;
    return !path.empty() && nt_success(reg_open(path, false, n)) ? n : nullptr;
}

// With the keys above it.
std::shared_ptr<RegNode> make_key(const std::u16string& path) {
    std::shared_ptr<RegNode> n;
    for (size_t at = sizeof "\\Registry\\Machine\\";; ++at) {
        at = path.find(u'\\', at);
        bool created;
        if (!nt_success(reg_create(path.substr(0, at), 0, u"", n, created))) return nullptr;
        if (at == std::u16string::npos) return n;
    }
}

bool is_database(const std::u16string& name) {
    return std::any_of(std::begin(kDatabases), std::end(kDatabases), [&](auto* d) { return upcase(name) == d; });
}

// The key of a thing: where it is, or where it would be. Empty if there can be none of this name.
std::u16string key_of(u32 kind, const std::u16string& name) {
    if (name.empty() || name.find(u'\\') != std::u16string::npos) return {};
    if (kind == kClass) return u"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class\\" + name;
    if (kind == kDatabase) return is_database(name) ? place(kind, name) : std::u16string();
    if (const size_t colon = name.find(u':'); name[0] == u'@' && colon != std::u16string::npos) {
        const std::u16string database = name.substr(1, colon - 1);
        return is_database(database) && colon + 1 < name.size() ? place(kind, database) + u"\\" + name.substr(colon + 1) : std::u16string();
    }
    std::u16string path;
    for (auto* database : kDatabases)
        if (find_key(path = place(kind, database) + u"\\" + name)) break;
    return path;
}

// Properties are kept as Windows keeps those of devices: Properties\{format}\number below the key, with 0xFFFF0000 on the type.
std::u16string key_of_property(const u8* format, u32 id) {
    char b[64];
    u32 a;
    u16 v[2];
    std::memcpy(&a, format, 4), std::memcpy(v, format + 4, 4);
    std::snprintf(b, sizeof b, "\\Properties\\{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\\%04X", a, v[0], v[1], format[8], format[9],
                  format[10], format[11], format[12], format[13], format[14], format[15], id);
    return widen(b);
}

NTSTATUS delete_tree(RegNode& n) {
    reg_load(n);
    for (auto& k : reg_kids(n)) delete_tree(*k);
    return reg_delete(n);
}

// What is asked, by programs of 64 and of 32 bits: {bytes, flags, kind, name, its bytes, ...}.
struct Asked {
    u64 in;
    u32 bytes, at;
    bool narrow_in;
    u32 number() { return bytes - at < 4 ? 0 : (at += 4, *gp<u32>(in + at - 4)); }
    u64 pointer() {
        if (narrow_in) return number();
        if (at & 7) number();
        const u64 low = number();
        return low | static_cast<u64>(number()) << 32;
    }
    std::u16string text() {
        const u64 p = pointer();
        const u32 size = number();
        std::u16string s(gp<char16_t>(p), p ? size / 2 : 0);
        while (!s.empty() && !s.back()) s.pop_back();
        return s;
    }
};

}  // namespace

bool driver_database(u32 code, u64 in, u32 in_len, u64 out, u32 room) {
    constexpr u32 kList = 0x470877, kOpen = 0x47086B, kGet = 0x470813, kSet = 0x470817, kDelete = 0x470873;
    if (!in || in_len < 12 || !out || room < 8) return false;
    const u32 kind = *gp<u32>(in + 8);
    if (!known(kind) || (kind == kClass && code != kOpen)) return false;
    const u32 wide = code == kOpen ? 0x30 : code == kDelete ? 0x28 : 0x48;
    Asked asked{in, in_len & ~3u, 12, code != kList && in_len < wide};
    auto* head = gp<u32>(out);  // {bytes, status, ...}
    auto answer = [&](NTSTATUS s) { return head[0] = room, head[1] = static_cast<u32>(s), true; };
    auto give = [&](const void* p, size_t bytes, u32 type) {  // {..., bytes, type, value}
        if (room < 12) return answer(st::INVALID_PARAMETER);
        head[2] = static_cast<u32>(bytes);
        if (room >= 16) head[3] = type;
        if (room < 20 || room < 16 + bytes) return answer(st::BUFFER_TOO_SMALL);
        std::memcpy(head + 4, p, bytes);
        return answer(st::SUCCESS);
    };
    if (code == kList) {
        RegistryLock lk;
        std::u16string all;
        for (auto* database : kDatabases) {
            if (kind == kDatabase) all += database, all += u'\0';
            else if (auto n = find_key(place(kind, database)))
                for (auto& k : reg_kids(*n)) all += k->name, all += u'\0';
        }
        all += u'\0';
        std::memset(head, 0, room);
        return give(all.data(), all.size() * 2, 0);
    }
    if (code != kOpen && code != kGet && code != kSet && code != kDelete) return false;
    const std::u16string name = asked.text();
    if (code == kOpen) {  // {..., access, 1 to make it if there is none}
        const u32 access = asked.number(), how = asked.number();
        std::shared_ptr<Object> key;
        {
            RegistryLock lk;
            const std::u16string path = key_of(kind, name);
            if (how == 1 && kind != kDatabase && !path.empty() && !find_key(path) && make_key(path) && kind == kPackage)
                logf("[drivers] %s is added to the store. It will not run: it is made for Windows' own kernel", narrow(name.substr(name.find(u':') + 1)).c_str());
            if (find_key(path)) key = open_key_path(path);
        }
        std::memset(head, 0, room);
        const u64 handle = key ? handles().insert(key, access, 0) : 0;
        std::memcpy(head + 2, &handle, std::min<size_t>(room - 8, 8));
        PN_TRACE("    %s of kind %x: %s", narrow(name).c_str(), kind, key ? "there" : "not there");
        return answer(key ? st::SUCCESS : st::OBJECT_NAME_NOT_FOUND);
    }
    RegistryLock lk;
    const std::u16string path = key_of(kind, name);
    std::memset(head, 0, room);
    auto thing = find_key(path);
    if (!thing) return answer(st::OBJECT_NAME_NOT_FOUND);
    if (code == kDelete) return answer(kind == kDatabase ? st::ACCESS_DENIED : delete_tree(*thing));
    if (asked.bytes - asked.at < 20) return answer(st::INVALID_PARAMETER);
    const std::u16string property = path + key_of_property(gp<u8>(in + asked.at), *gp<u32>(in + asked.at + 16));
    asked.at += 20;
    auto value = find_key(property);
    if (code == kGet) {
        const RegValue* v = value ? reg_value(*value, u"") : nullptr;
        PN_TRACE("    property %s: %s", narrow(property).c_str(), v ? "there" : "not there");
        if (v) return give(v->data.data(), v->data.size(), v->type & 0xFFFF);
        // Whether Windows is to set the package up, for the devices there are: no, for want of a kernel that runs drivers.
        constexpr u8 kNo = 0;
        if (kind == kPackage && property.ends_with(kConfigurable)) return give(&kNo, 1, 0x11);  // DEVPROP_TYPE_BOOLEAN
        return answer(st::NOT_FOUND);
    }
    const u32 type = asked.number();  // {..., DEVPROPKEY, type, value, its bytes}
    const u64 data = asked.pointer();
    const u32 bytes = asked.number();
    PN_TRACE("    property %s: type %x, %u bytes", narrow(property).c_str(), type, bytes);
    if (!type) return answer(value ? delete_tree(*value) : st::NOT_FOUND);
    if (!value) value = make_key(property);
    return answer(value ? reg_set_value(*value, u"", 0xFFFF0000 | type, gp<u8>(data), data ? bytes : 0) : st::ACCESS_DENIED);
}

}  // namespace pn
