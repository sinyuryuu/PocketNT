// What the phone's Linux knows of processors and processes, in Windows' units.
#pragma once
#include <vector>

#include "nt.hpp"

namespace pn {

struct CpuTimes {
    u64 idle = 0, user = 0, kernel = 0;  // 100 ns; kernel without idle
    u32 mhz = 0, max_mhz = 0;            // now, and the most it can do
};
// Of every processor. Android keeps /proc/stat from apps; the idle time is then from cpuidle.
std::vector<CpuTimes> cpu_times();

struct HostThread {
    u64 tid = 0;  // Windows'
    u64 user = 0, kernel = 0, created = 0;
    bool running = false;
    u64 cpu = 0;  // both together; exact for this process' own
};
struct HostUsage {
    u64 user = 0, kernel = 0, created = 0;  // 100 ns, in steps of 10 ms; created: a system time
    u64 cpu = 0;                            // both together, exact
    u64 virtual_size = 0, working_set = 0, private_size = 0;
    u64 read_ops = 0, write_ops = 0, read_bytes = 0, write_bytes = 0;
    u32 faults = 0, handles = 0;
};
struct HostProcess : HostUsage {
    std::vector<HostThread> threads;
};
// Bytes that programs can still have; includes what Linux only caches.
u64 available_memory();

enum HostField : u32 {
    HP_STAT = 1u << 0,
    HP_STATUS = 1u << 1,
    HP_IO = 1u << 2,
    HP_FDS = 1u << 3,
    HP_THREADS = 1u << 4,
    HP_ALL = HP_STAT | HP_STATUS | HP_IO | HP_FDS | HP_THREADS,
};

// Current and maximum clock of one logical processor in MHz, 0 when sysfs does not say.
u32 host_cpu_cur_mhz(u32 cpu);
u32 host_cpu_max_mhz(u32 cpu);

bool host_process(int host_pid, HostProcess& out, bool with_threads, u32 fields = HP_ALL);
HostUsage host_usage(int host_pid, u32 fields);
bool host_thread(int host_pid, u64 win_tid, HostThread& out);
std::vector<int> host_thread_ids(int host_pid);

struct HostMemory {
    u64 total, available, committed, limit;
    u64 free = 0, dirty = 0;  // MemFree and Dirty from /proc/meminfo, for memory list counters
};
HostMemory host_memory();

// GPU temperature in tenths of a degree Celsius from Linux thermal_zone sysfs, or 0 if unavailable.
u32 host_gpu_temp_deci_c();

}  // namespace pn
