#pragma once
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "counter.hpp"
#include "image.hpp"
#include "spawn.hpp"

namespace pn {

struct BootConfig {
    bool console_windows = false;  // console programs without a terminal get a window, from conhost.exe
    std::u16string cwd = u"C:\\Users\\user";
    u32 acp = 936, oemcp = 936;  // code pages of the installed Windows language
    u32 lcid = 0x804;
    u32 build = 26100;
    u32 cpus = 1;
    i32 screen_w = 1280, screen_h = 800;  // the display win32k draws on
    u32 dpi = 96;                         // and its initial DPI
};
extern BootConfig g_config;

// Maps ntdll and the program, builds the PEB, TEB and parameters, and runs the first thread.
[[noreturn]] void boot(const BootSpec& spec);
// Joins arguments into a command line, quoting as the C runtime parses it.
std::u16string command_line(const std::vector<std::u16string>& argv);

// ACTIVATION_CONTEXT_DATA with the common controls, the assemblies next to the program its manifest names, and
// the shared ones (sxs.cpp).
std::vector<u8> default_activation_context(const std::u16string& program, u64 base);

std::shared_ptr<Section> open_image_section(const std::u16string& nt_path, NTSTATUS& status);
u64 system_time_100ns();
u64 shown_time_100ns();  // as programs read it: up to a step behind
// When a wait with a time limit ends. Windows looks for that when its clock ticks, 64 times a second. A program that has asked for a finer
// clock (timeBeginPeriod) has one, and a timer can be exact by itself; those of the thread pool never are.
enum class Clocked { Program, Ticks, Exact };
constexpr u32 kTick100ns = 156250;
std::chrono::steady_clock::time_point on_tick(std::chrono::steady_clock::time_point at, Clocked by = Clocked::Program);
u32 clock_resolution();                 // of this program, in 100 ns
bool ask_clock_resolution(u32 wanted);  // 0: no more; false: it had not asked
bool deadline_of(u64 timeout_ptr, std::chrono::steady_clock::time_point& out, bool as_it_is = false);  // of an NT timeout, on a tick unless it is wanted as it is; false: none
u64 interrupt_time_100ns();
u32 tick_count();
// What QueryPerformanceCounter tells: the processor's counter, which ntdll reads by itself. On x64 it is a clock of 10 MHz, and a system call.
#ifdef __x86_64__
inline u64 performance_frequency() { return 10'000'000; }
inline u64 performance_counter() { return interrupt_time_100ns(); }
#else
inline u64 performance_frequency() { return counter_frequency(); }
inline u64 performance_counter() {
    u64 v;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
    return v;
}
#endif
// In the session's host: keeps the time that programs read from memory. busy: something is going on.
[[noreturn]] void keep_time(const std::atomic<u32>& nanoseconds);

}  // namespace pn
