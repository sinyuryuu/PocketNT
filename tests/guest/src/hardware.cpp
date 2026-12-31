// Checks that Windows programs see the phone's real hardware through standard interfaces.
// The output is invariant across devices: values that differ are checked against each other.
#include <windows.h>
#include <winternl.h>
#include <dxgi.h>
#include <stdio.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct PROCESSOR_POWER_INFORMATION {
    ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
};
extern "C" NTSTATUS NTAPI NtPowerInformation(ULONG, PVOID, ULONG, PVOID, ULONG);

static std::string utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n - 1, nullptr, nullptr);
    return s;
}

static bool reg_sz(const wchar_t* key, const wchar_t* name, std::wstring& out) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return false;
    out = buf;
    return !out.empty();
}

static bool reg_number(const wchar_t* key, const wchar_t* name, DWORD& out) {
    DWORD size = sizeof out;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &out, &size) == ERROR_SUCCESS;
}

static bool reg_qword(const wchar_t* key, const wchar_t* name, unsigned long long& out) {
    DWORD size = sizeof out;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_QWORD, nullptr, &out, &size) == ERROR_SUCCESS;
}

static int bits(uint64_t m) {
    int n = 0;
    while (m) m &= m - 1, ++n;
    return n;
}

#ifdef _M_ARM64
constexpr bool kArm = true;
#else
constexpr bool kArm = false;
#endif

static void cpu() {
    std::wstring name, ident, vendor;
    bool have_name = reg_sz(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", name);
    bool have_ident = reg_sz(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"Identifier", ident);
    bool have_vendor = reg_sz(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"VendorIdentifier", vendor);
    printf("cpu name: %s\n", have_name ? "present" : "missing");
    printf("cpu vendor: %s\n", have_vendor ? "present" : "missing");
    printf("cpu identifier: %s\n", have_ident && wcsstr(ident.c_str(), kArm ? L"Family 8 Model" : L" Family ") ? "valid" : "invalid");

    char brand[128] = {};
    ULONG got = 0;
    NTSTATUS s = NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)0x69, brand, sizeof brand, &got);
    const std::string wanted = utf8(name.c_str());
    printf("brand string: %s\n", s == 0 && got && brand == wanted.substr(0, 63) ? "matches" : "differs");

    DWORD mhz = 0;
    bool have_mhz = reg_number(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", mhz);
    unsigned long long isar = 0;
    bool have_isar = reg_qword(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"CP 4030", isar);
    printf("id registers: %s\n", !have_isar || isar ? "consistent" : "invalid");

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    std::vector<PROCESSOR_POWER_INFORMATION> power(si.dwNumberOfProcessors);
    NTSTATUS ps = NtPowerInformation(11 /* ProcessorInformation */, nullptr, 0, power.data(), static_cast<ULONG>(power.size() * sizeof power[0]));
    bool freq_ok = ps == 0;
    for (DWORD i = 0; freq_ok && i < power.size(); ++i) {
        if (power[i].Number != i) freq_ok = false;
        if (power[i].CurrentMhz > power[i].MaxMhz * 2 && power[i].MaxMhz) freq_ok = false;
    }
    if (freq_ok && have_mhz && mhz && !power.empty() && power[0].MaxMhz && power[0].MaxMhz != mhz) freq_ok = false;
    printf("frequencies: %s\n", freq_ok ? "consistent" : "inconsistent");
}

static void topology() {
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &len);
    std::vector<char> buffer(len);
    bool ok = len && GetLogicalProcessorInformationEx(RelationAll, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &len);
    uint64_t union_mask = 0, cache_masks = 0;
    int core_count = 0, cache_count = 0, bad = 0, min_eff = 999, max_eff = -1;
    std::vector<uint64_t> core_masks;
    std::vector<BYTE> core_eff;
    uint64_t group_mask = 0;
    for (DWORD at = 0; ok && at < len;) {
        auto* r = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
        if (r->Size < 8 || at + r->Size > len) {
            bad = 1;
            break;
        }
        if (r->Relationship == RelationProcessorCore) {
            uint64_t m = r->Processor.GroupMask[0].Mask;
            int n = bits(m);
            if (!m || r->Processor.GroupCount < 1 || (!!(r->Processor.Flags & LTP_PC_SMT) != (n > 1)) || (union_mask & m)) bad = 1;
            union_mask |= m;
            core_masks.push_back(m);
            core_eff.push_back(r->Processor.EfficiencyClass);
            min_eff = std::min<int>(min_eff, r->Processor.EfficiencyClass);
            max_eff = std::max<int>(max_eff, r->Processor.EfficiencyClass);
            ++core_count;
        } else if (r->Relationship == RelationCache) {
            if (!r->Cache.GroupMask.Mask || r->Cache.LineSize < 16 || (r->Cache.LineSize & (r->Cache.LineSize - 1)) || !r->Cache.CacheSize || r->Cache.Level < 1) bad = 1;
            cache_masks |= r->Cache.GroupMask.Mask;
            ++cache_count;
        } else if (r->Relationship == RelationGroup) {
            if (r->Group.ActiveGroupCount != 1 || r->Group.GroupInfo[0].ActiveProcessorCount == 0) bad = 1;
            else group_mask = r->Group.GroupInfo[0].ActiveProcessorMask;
        }
        at += r->Size;
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uint64_t all = si.dwNumberOfProcessors >= 64 ? ~0ull : ((1ull << si.dwNumberOfProcessors) - 1);
    if (!ok || union_mask != all || group_mask != all || !core_count || min_eff != 0 || max_eff >= 256) bad = 1;
    printf("topology: %s\n", bad ? "inconsistent" : "consistent");

    // CPU sets must agree with the core topology and carry efficiency classes.
    ULONG set_need = 0;
    using Sets = BOOL(WINAPI*)(void*, ULONG, ULONG*, HANDLE, ULONG);
    auto sets = reinterpret_cast<Sets>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemCpuSetInformation")));
    BOOL set_ok = sets && !sets(nullptr, 0, &set_need, GetCurrentProcess(), 0) && GetLastError() == ERROR_INSUFFICIENT_BUFFER && set_need >= si.dwNumberOfProcessors * 32;
    std::vector<BYTE> data(set_need + 1);
    set_ok = set_ok && sets(data.data(), set_need, &set_need, GetCurrentProcess(), 0);
    int set_bad = 0;
    std::vector<int> core_of(si.dwNumberOfProcessors, -1);
    std::vector<BYTE> eff_of(si.dwNumberOfProcessors, 0);
    for (int c = 0; c < core_count; ++c)
        for (DWORD i = 0; i < si.dwNumberOfProcessors; ++i)
            if (core_masks[c] >> i & 1) core_of[i] = c, eff_of[i] = core_eff[c];
    for (DWORD i = 0; set_ok && (i + 1) * 32 <= set_need; ++i) {
        BYTE* p = data.data() + i * 32;
        if (*(DWORD*)p != 32 || *(DWORD*)(p + 8) != 0x100 + i || p[14] != i || p[15] != core_of[i] || p[18] != eff_of[i]) set_bad = 1;
    }
    printf("cpu sets: %s\n", set_ok && !set_bad ? "consistent" : "inconsistent");

    DWORD legacy_need = 0;
    GetLogicalProcessorInformation(nullptr, &legacy_need);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> legacy(legacy_need / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    int legacy_caches = 0;
    bool legacy_ok = legacy_need && GetLogicalProcessorInformation(legacy.data(), &legacy_need);
    for (const auto& l : legacy)
        if (l.Relationship == RelationCache) ++legacy_caches;
    printf("caches: %s\n", legacy_ok && legacy_caches == cache_count && cache_count >= 0 ? "consistent" : "inconsistent");
}

static void memory_and_storage() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    printf("memory: %s\n", m.ullTotalPhys > 0 && m.ullAvailPhys <= m.ullTotalPhys ? "consistent" : "inconsistent");
    ULARGE_INTEGER avail, total, free_bytes;
    BOOL ok = GetDiskFreeSpaceExW(L"C:\\", &avail, &total, &free_bytes);
    printf("storage: %s\n", ok && total.QuadPart > 0 ? "present" : "missing");
}

struct Smbios {
    std::vector<BYTE> raw;
    struct Entry {
        BYTE type, len;
        WORD handle;
        const BYTE* body;
        const BYTE* strings;
    };
    std::vector<Entry> entries;
    std::string str(const Entry& e, BYTE index) const {
        if (!index) return {};
        const BYTE* p = e.strings;
        for (BYTE i = 1; i < index && *p; ++i) p += std::strlen(reinterpret_cast<const char*>(p)) + 1;
        return *p ? std::string(reinterpret_cast<const char*>(p)) : std::string();
    }
};

static void smbios() {
    UINT need = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);
    if (!need) {
        printf("smbios: missing\n");
        return;
    }
    Smbios s;
    s.raw.resize(need);
    UINT got = GetSystemFirmwareTable('RSMB', 0, s.raw.data(), need);
    bool ok = got == need && need >= 8 && s.raw[1] >= 2;
    if (ok) {
        uint32_t length = 0;
        std::memcpy(&length, s.raw.data() + 4, 4);
        if (length + 8 > s.raw.size()) ok = false;
        size_t at = 8, end = 8 + length;
        while (ok && at + 4 <= end) {
            Smbios::Entry e{};
            e.type = s.raw[at];
            e.len = s.raw[at + 1];
            std::memcpy(&e.handle, s.raw.data() + at + 2, 2);
            if (e.len < 4 || at + e.len > end) {
                ok = false;
                break;
            }
            e.body = s.raw.data() + at;
            e.strings = e.body + e.len;
            s.entries.push_back(e);
            at += e.len;
            while (at + 1 < end && (s.raw[at] || s.raw[at + 1])) ++at;
            if (at + 1 > end) {
                ok = false;
                break;
            }
            at += 2;
            if (e.type == 127) break;
        }
    }
    std::string mfr, product, cpu_version;
    int has_bios = 0, has_system = 0, has_proc = 0, has_mem = 0;
    uint64_t smbios_mb = 0;
    for (const auto& e : s.entries) {
        if (e.type == 0) ++has_bios;
        if (e.type == 1 && e.len >= 0x1B) {
            mfr = s.str(e, e.body[4]);
            product = s.str(e, e.body[5]);
            ++has_system;
        }
        if (e.type == 4 && e.len >= 0x30) {
            cpu_version = s.str(e, e.body[16]);
            WORD family2 = 0, threads = 0;
            std::memcpy(&family2, e.body + 40, 2);
            std::memcpy(&threads, e.body + 46, 2);
            if ((e.body[24] & 0x40) && family2 == 0x101 && threads > 0) ++has_proc;
        }
        if (e.type == 17 && e.len >= 0x24) {
            WORD size16 = 0;
            DWORD ext = 0;
            std::memcpy(&size16, e.body + 12, 2);
            std::memcpy(&ext, e.body + 28, 4);
            if (size16 != 0x7FFF) smbios_mb = size16;
            else smbios_mb = ext;
            ++has_mem;
        }
    }
    std::wstring reg_mfr, reg_model, reg_cpu;
    bool reg_ok = reg_sz(L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemManufacturer", reg_mfr) &&
                  reg_sz(L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemProductName", reg_model) &&
                  reg_sz(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", reg_cpu);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    const uint64_t expected_mb = (ms.ullTotalPhys + (1u << 20) - 1) >> 20;
    if (!ok || !has_bios || !has_system || !has_proc || !has_mem || !reg_ok || utf8(reg_mfr.c_str()) != mfr ||
        utf8(reg_model.c_str()) != product || utf8(reg_cpu.c_str()).substr(0, 63) != cpu_version || smbios_mb != expected_mb)
        ok = false;
    printf("smbios: %s\n", ok ? "consistent" : "inconsistent");

    std::wstring sys_mfr, sys_model;
    UINT ids = EnumSystemFirmwareTables('RSMB', nullptr, 0);
    DWORD id = 0xFFFFFFFF;
    if (ids == sizeof id) EnumSystemFirmwareTables('RSMB', &id, sizeof id);
    bool sys_ok = ids == sizeof id && id == 0 &&
                  reg_sz(L"SYSTEM\\CurrentControlSet\\Control\\SystemInformation", L"SystemManufacturer", sys_mfr) &&
                  reg_sz(L"SYSTEM\\CurrentControlSet\\Control\\SystemInformation", L"SystemProductName", sys_model) &&
                  reg_sz(L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemManufacturer", reg_mfr) &&
                  reg_sz(L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemProductName", reg_model) &&
                  sys_mfr == reg_mfr && sys_model == reg_model;
    printf("system identity: %s\n", sys_ok ? "consistent" : "inconsistent");
}

static void graphics() {
    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    bool ok = false;
    if (CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)) == S_OK && factory)
        ok = factory->EnumAdapters1(0, &adapter) == S_OK && adapter;
    DXGI_ADAPTER_DESC1 d{};
    if (ok) ok = adapter->GetDesc1(&d) == S_OK && d.Description[0] && (d.VendorId || d.DeviceId);
    printf("dxgi adapter: %s\n", ok ? "present" : "missing");
    if (adapter) adapter->Release();
    if (factory) factory->Release();
}

// A Windows for several sessions says so in two places of the page that every process shares, and services look at the second.
static void sessions() {
    const auto* shared = reinterpret_cast<const unsigned char*>(0x7ffe0000);
    const bool suite = *reinterpret_cast<const DWORD*>(shared + 0x2d0) & VER_SUITE_SINGLEUSERTS;
    const bool flag = *reinterpret_cast<const DWORD*>(shared + 0x2f0) & 0x100;  // DbgMultiSessionSku
    printf("sessions: %s\n", suite && flag ? "consistent" : "inconsistent");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    cpu();
    topology();
    memory_and_storage();
    smbios();
    graphics();
    sessions();
    return 0;
}
