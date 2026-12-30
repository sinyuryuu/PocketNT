// Power requests. Android looks after power, but it cannot know that a program plays a video: programs say so with
// SetThreadExecutionState and PowerSetRequest, and the display is told whether the screen has to stay on. A thread's request
// ends with the thread, a request object's with its last handle, and all of them with the process.
#include "power.hpp"

#include <cstring>
#include <iterator>
#include <mutex>

#include "../hostinfo.hpp"
#include "../log.hpp"
#include "../syscall.hpp"
#include "../win32k/session.hpp"
#include "../win32k/window.hpp"
#include "wnf.hpp"

namespace pn {
namespace {

using win32k::display;
using win32k::DisplayRequest;

std::mutex g_mu;
u32 g_holds[2];  // of this process: for the system, for the display

DisplayRequest* own(bool make) {
    const u32 pid = static_cast<u32>(process().pid);
    for (auto& r : display().requests)
        if (r.pid == pid) return &r;
    if (!make) return nullptr;
    for (auto& r : display().requests) {
        u32 nobody = 0;
        if (!r.pid.compare_exchange_strong(nobody, pid)) continue;
        r.needs = 0;
        r.until = 0;
        return &r;
    }
    return nullptr;
}

// Under g_mu.
void publish() {
    const u32 needs = (g_holds[0] ? kSystemRequired : 0) | (g_holds[1] ? kDisplayRequired : 0);
    DisplayRequest* r = own(needs != 0);
    if (!r || r->needs == needs) return;
    r->needs = needs;
    PN_INFO("[power] needs %u", needs);
    display().ev.notify_all();
}

void hold(u32 needs, int by) {
    std::lock_guard lk(g_mu);
    for (int i = 0; i < 2; ++i)
        if (needs >> i & 1) g_holds[i] += by;
    publish();
}

constexpr char kPowerRequest[] = "power request";

// PowerCreateRequest's. It counts, as PowerSetRequest and PowerClearRequest do.
struct PowerRequest : Event {
    PowerRequest() : Event(true, false) { kind = kPowerRequest; }
    ~PowerRequest() override {
        for (int i = 0; i < 2; ++i)
            if (count[i]) hold(1u << i, -1);
    }
    u32 count[2] = {};
};

// POWER_REQUEST_ACTION
struct RequestAction {
    u64 request;
    u32 type;  // POWER_REQUEST_TYPE
    u8 set;
    u64 process;
};

NTSTATUS request_action(const RequestAction& a) {
    auto r = std::static_pointer_cast<PowerRequest>(handles().get(a.request));
    if (!r) return st::INVALID_HANDLE;
    if (r->kind != kPowerRequest) return st::OBJECT_TYPE_MISMATCH;
    if (a.type > 1) return st::SUCCESS;  // away mode, and that the process goes on: it does
    const int i = a.type == 0;
    static std::mutex mu;
    std::lock_guard lk(mu);
    if (!a.set && !r->count[i]) return st::INVALID_PARAMETER;
    r->count[i] += a.set ? 1 : -1;
    if (a.set && r->count[i] == 1) hold(1u << i, 1);
    if (!a.set && r->count[i] == 0) hold(1u << i, -1);
    return st::SUCCESS;
}

constexpr u32 ES_AWAYMODE_REQUIRED = 0x40, ES_CONTINUOUS = 0x80000000;
constexpr u64 kOnce = 60000;  // a request that is not continuous starts the display's timer again

}  // namespace

u32 power_required(u64 now) {
    u32 needs = 0;
    for (auto& r : display().requests)
        if (r.pid) needs |= r.needs | (r.until > now ? kDisplayRequired : 0);
    return needs;
}

void power_reap() {
    for (auto& r : display().requests)
        if (u32 pid = r.pid; pid && !win32k::process_alive(pid)) {
            r.needs = 0;
            r.until = 0;
            r.pid = 0;
        }
}

void power_thread_gone(Thread& th) {
    if (const u32 needs = th.execution_state & (kSystemRequired | kDisplayRequired)) hold(needs, -1);
    th.execution_state = 0;
}

// NtSetThreadExecutionState(NewFlags, *PreviousFlags)
NTSYS(NtSetThreadExecutionState) {
    const u32 flags = c.arg32(0);
    if (!flags || (flags & ~(ES_CONTINUOUS | ES_AWAYMODE_REQUIRED | kSystemRequired | kDisplayRequired))) return st::INVALID_PARAMETER;
    if ((flags & ES_AWAYMODE_REQUIRED) && !(flags & ES_CONTINUOUS)) return st::INVALID_PARAMETER;
    if (c.arg(1)) *gp<u32>(c.arg(1)) = c.th->execution_state | ES_CONTINUOUS;
    if (flags & ES_CONTINUOUS) {
        const u32 before = c.th->execution_state;
        c.th->execution_state = flags & ~ES_CONTINUOUS;
        const u32 more = flags & ~before & 3, less = before & ~flags & 3;
        if (more) hold(more, 1);
        if (less) hold(less, -1);
    } else if (flags & kDisplayRequired) {
        std::lock_guard lk(g_mu);
        if (DisplayRequest* r = own(true)) r->until = win32k::now_ms() + kOnce;
        display().ev.notify_all();
    }
    return st::SUCCESS;
}

// The power settings of which we know the value; Microsoft's "Power Setting GUIDs" says what the numbers mean.
struct PowerSetting {
    u32 guid[4];
    u32 (*now)(u32 battery);
};
constexpr PowerSetting kSettings[] = {
    {{0x5D3E9A59, 0x4B00E9D5, 0x34FFBDA6, 0x486551FF}, [](u32 b) { return u32((b & 0x300) == 0x100); }},  // the source: 0 the mains, 1 the battery
    {{0xA7AD8041, 0x4CAEB45A, 0xCBEEA387, 0xE1A968B4}, [](u32 b) { return b & 0x100 ? b & 255 : 100; }},  // what is left in the battery
    {{0xE00958C0, 0x4ACEC213, 0xCCFE77AC, 0xA5EE2EED}, [](u32) { return 0u; }},  // battery saver
    {{0x6FE69556, 0x47A0704A, 0x8DC2248F, 0x47DA6F93}, [](u32) { return 1u; }},  // the display
    {{0x02731015, 0x45264510, 0xA1E5E699, 0xEA1ABD7E}, [](u32) { return 1u; }},  // the monitor
    {{0x2B84C20E, 0x4DDFAD23, 0xFF05DB93, 0xA5FC7EBD}, [](u32) { return 1u; }},  // the session's display
    // Standby; it has no public name. On the battery BITS says BG_E_STANDBY_MODE while this is 1 or not known.
    {{0xE1233993, 0x470FEAA4, 0x51A3E79D, 0x71FBB6C1}, [](u32) { return 0u; }},
};

// Who watches a setting (PowerSettingRegisterNotification) asks for the name of a WNF state, and waits for its first value.
// Seen from the outside: the state holds a number, the value's length and the value, once for a computer on the mains and once for
// one on the battery. The callback gets the value if the number is not 0 and not the last one it saw.
static u64 setting_state(const u32* guid) {
    u32 i = 0;
    while (i < std::size(kSettings) && std::memcmp(kSettings[i].guid, guid, sizeof kSettings[i].guid)) ++i;
    return wnf_name(i);  // the one after the last never holds anything
}

void power_changed() {
    const u32 battery = display().battery;
    for (const PowerSetting& s : kSettings) {
        const u32 value = s.now(battery), state[13] = {value + 1, sizeof value, value, value + 1, sizeof value, value};
        wnf_set(setting_state(s.guid), state, sizeof state);
    }
}

// NtPowerInformation(Level, In, InLength, Out, OutLength). Questions that are not here get zeros (no sleep
// states), and orders are obeyed by doing nothing.
NTSYS(NtPowerInformation) {
    constexpr u32 ProcessorInformation = 11, ProcessorInformationEx = 46, SystemExecutionState = 16, PowerRequestCreate = 43, PowerRequestAction = 44;
    constexpr u32 PowerSettingNotificationName = 58, PlmPowerRequestCreate = 72;
    const u32 level = c.arg32(0), len = c.arg(3) ? c.arg32(4) : 0;
    PN_TRACE("    power level 0x%x, %u bytes in, %u out", level, c.arg32(2), len);
    if (len) std::memset(gp<void>(c.arg(3)), 0, len);
    if (level == 5) {  // SystemBatteryState
        if (len < 32) return st::BUFFER_TOO_SMALL;
        const u32 b = display().battery.load();
        if (b & 0x100) {
            // Android gives us a percentage, not a charge rate or an estimate of time left.
            const u32 flags = ((b >> 9) & 1) | 0x100 | (((b >> 10) & 1) << 16) | (((b >> 11) & 1) << 24);
            const u32 state[8] = {flags, 0, 100, b & 255, 0x80000000u, 0xffffffffu, 0, 0};
            std::memcpy(gp<void>(c.arg(3)), state, sizeof state);
        }
        return st::SUCCESS;
    }
    if (level == PowerRequestAction && c.arg(1) && c.arg32(2) >= 16) {
        RequestAction a{};
        std::memcpy(&a, gp<void>(c.arg(1)), std::min<size_t>(c.arg32(2), sizeof a));
        return request_action(a);
    }
    if ((level == PowerRequestCreate || level == PlmPowerRequestCreate) && len >= 8)
        put_word(c.arg(3), handles().insert(std::make_shared<PowerRequest>(), 0x1F0003));
    if (level == PowerSettingNotificationName && len >= 8 && c.arg(1) && c.arg32(2) >= 16) {
        const u32* g = gp<u32>(c.arg(1));
        PN_TRACE("    power setting %08x-%08x-%08x-%08x", g[0], g[1], g[2], g[3]);
        power_changed();
        put_word(c.arg(3), setting_state(g));
    }
    if (level == ProcessorInformation || level == ProcessorInformationEx) {  // {number, MHz at most, now, allowed, deepest idle state, the one now} of each
        const auto cpus = cpu_times();
        for (u32 i = 0; i < cpus.size() && (i + 1) * 24 <= len; ++i) {
            const u32 v[6] = {i, cpus[i].max_mhz, cpus[i].mhz, cpus[i].max_mhz, 0, 0};
            std::memcpy(gp<void>(c.arg(3) + i * 24), v, sizeof v);
        }
    }
    if (level == SystemExecutionState && len >= 4) *gp<u32>(c.arg(3)) = power_required(win32k::now_ms());
    return st::SUCCESS;
}

}  // namespace pn
