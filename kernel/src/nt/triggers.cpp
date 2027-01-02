// Services that start when somebody looks for them. A service can have triggers in the registry, and one kind says: start when a program
// looks for this interface of remote procedure calls. RPC's endpoint mapper, which is asked for it, has a list of such interfaces. If
// the one that is asked for is on it and nobody has it yet, the mapper writes an event with its name, and who asked waits until the
// interface is there. On Windows the service manager reads the event. Here no events go through trace sessions, so the kernel takes this
// one, and has the service started.
//
// The mapper reads its list for every question. The task scheduler empties it when it starts, so an interface that is missing there is
// looked up among the services again. A service that is disabled is not on it: who asks then hears at once that nobody has the
// interface, and does not wait for a minute.
//
// Only the triggers that fix_triggers (registry.cpp) leaves to the services of Windows count, and what installers add.
#include "triggers.hpp"

#include <cstring>

#include "../log.hpp"
#include "../registry.hpp"
#include "../win32k/session.hpp"

namespace pn {

namespace {

// Microsoft-Windows-EndpointTriggerProvider. Its one event has two texts: the kind of trigger, and what it is for.
constexpr Guid kProvider = {0x92AAB24D, 0x4A60D9A9, 0x1F20949F, 0x883E3EED};
constexpr const char16_t* kInterface = u"bc90d167-9470-4139-a9ba-be0bbbf5b74d";  // RPC_INTERFACE_EVENT_GUID

u32 number(RegNode& n, const std::u16string& name) {
    const RegValue* v = reg_value(n, name);
    u32 x = 0;
    if (v && v->data.size() >= 4) std::memcpy(&x, v->data.data(), 4);
    return x;
}

std::u16string until_zero(const u8* p, size_t bytes) {
    std::u16string s(bytes / 2, 0);
    std::memcpy(s.data(), p, s.size() * 2);
    return s.substr(0, s.find(u'\0'));
}

bool disabled(RegNode& service) { return number(service, u"Start") == 4; }

// Calls f(interface) for all that this service starts for.
template <class F>
void each_interface(RegNode& service, F f) {
    RegNode* triggers = reg_child(service, u"TriggerInfo");
    if (!triggers) return;
    reg_load(*triggers);
    for (auto& t : reg_kids(*triggers))
        if (const std::u16string interface = interface_of_trigger(*t); !interface.empty()) f(interface);
}

// Calls f(service, interface) for all services that start this way.
template <class F>
void each_trigger(F f) {
    std::shared_ptr<RegNode> services;
    if (!nt_success(reg_open(u"\\Registry\\Machine\\System\\CurrentControlSet\\Services", false, services))) return;
    for (auto& s : reg_kids(*services))
        if (!disabled(*s)) each_interface(*s, [&](const std::u16string& interface) { f(s->name, interface); });
}

const std::u16string kList = u"\\Registry\\Machine\\Software\\Microsoft\\Windows\\CurrentVersion";
bool g_mapper = false;  // this process is the endpoint mapper

// The mapper's list. On Windows the service manager keeps it.
void list(const std::u16string& interface, bool wanted) {
    if (interface.empty() || interface.find(u'\\') != std::u16string::npos) return;
    std::u16string path = kList;
    std::shared_ptr<RegNode> key;
    for (const std::u16string& part : {std::u16string(u"NetworkServiceTriggers"), std::u16string(u"Triggers"), std::u16string(kInterface), interface}) {
        bool created;
        path += u"\\" + part;
        if (!nt_success(wanted ? reg_create(path, reg::OPTION_VOLATILE, u"", key, created) : reg_open(path, false, key))) return;
    }
    if (!wanted) reg_delete(*key);
}

}  // namespace

std::u16string interface_of_trigger(RegNode& trigger) {
    constexpr u32 kEndpoint = 6, kStart = 1, kText = 2;  // SERVICE_TRIGGER_...
    Guid interface;
    parse_guid("{" + narrow(kInterface) + "}", interface);
    const RegValue *kind = reg_value(trigger, u"Guid"), *data = reg_value(trigger, u"Data0");
    if (number(trigger, u"Type") != kEndpoint || number(trigger, u"Action") != kStart || number(trigger, u"DataType0") != kText) return {};
    if (!kind || kind->data.size() != sizeof interface || std::memcmp(kind->data.data(), interface.data(), sizeof interface) || !data) return {};
    return until_zero(data->data.data(), data->data.size());
}

bool provider_of_triggers(u64 registration) {
    if (std::memcmp(gp<u8>(registration), kProvider.data(), sizeof kProvider)) return false;
    // TRACE_ENABLE_INFO: enabled, for all levels and keywords, and with ENABLE_KEYWORD_0 for an event that has none.
    u32* info = gp<u32>(registration + 0x70);
    info[0] = 1, info[1] = 0xFF, info[2] = 0x40, info[3] = 0;
    info[4] = info[5] = ~0u, info[6] = info[7] = 0;
    RegistryLock lk;
    each_trigger([](const std::u16string&, const std::u16string& interface) { list(interface, true); });
    return g_mapper = true;
}

bool missing_trigger(const std::u16string& path) {
    if (!g_mapper) return false;
    static const std::u16string above = upcase(kList + u"\\NetworkServiceTriggers\\Triggers\\" + kInterface + u"\\");
    const std::u16string up = upcase(path);
    if (!up.starts_with(above)) return false;
    RegistryLock lk;
    bool found = false;
    each_trigger([&](const std::u16string&, const std::u16string& interface) { found |= upcase(interface) == up.substr(above.size()); });
    if (found) list(path.substr(above.size()), true);
    return found;
}

void service_set(RegNode& service, const std::u16string& name) {
    if (upcase(name) != u"START") return;
    RegistryLock lk;
    each_interface(service, [&](const std::u16string& interface) { list(interface, !disabled(service)); });
}

void trigger_services(u64 fields, u32 size) {
    if (!fields || size < 0x60) return;
    // {..., +0x28: EVENT_DESCRIPTOR, ..., +0x54: how many, +0x58: EVENT_DATA_DESCRIPTORs of {address, bytes, kind}}
    const u32 count = *gp<u32>(fields + 0x54);
    const u64 all = *gp<u64>(fields + 0x58);
    std::u16string text[2];
    u32 n = 0;
    for (u32 i = 0; all && i < count && n < 2; ++i) {
        const u64 at = all + 16 * i;
        if (*gp<u8>(at + 12) || !*gp<u32>(at + 8)) continue;  // about the provider, not of the event
        text[n++] = until_zero(gp<u8>(*gp<u64>(at)), *gp<u32>(at + 8));
    }
    if (n < 2 || upcase(text[0]) != upcase(kInterface)) return;
    std::vector<std::u16string> found;
    {
        RegistryLock lk;
        each_trigger([&](const std::u16string& service, const std::u16string& interface) {
            if (upcase(interface) == upcase(text[1])) found.push_back(service);
        });
    }
    for (const std::u16string& service : found) {
        PN_INFO("[services] somebody looks for %s of %s", narrow(text[1]).c_str(), narrow(service).c_str());
        win32k::want_service(service);
    }
}

}  // namespace pn
