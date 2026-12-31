#pragma once

#include <cstdlib>

#include "../nt.hpp"

namespace pn::win32k {

// How many pictures the display shows a second: what the host says in POCKETNT_HZ, else 60.
inline u32 refresh_rate() {
    static const u32 hz = [] {
        const char* s = std::getenv("POCKETNT_HZ");
        const int n = s ? std::atoi(s) : 0;
        return n >= 30 && n <= 240 ? u32(n) : 60u;
    }();
    return hz;
}

// How long one of them is there, in nanoseconds.
inline u64 picture_time() { return 1'000'000'000ull / refresh_rate(); }

}  // namespace pn::win32k
