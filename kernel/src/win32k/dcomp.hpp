// What Direct3D's presents and DirectComposition's visuals share: surfaces (dcomp.cpp).
#pragma once
#include <chrono>
#include <memory>
#include <vector>

#include "../nt.hpp"

namespace pn::win32k {

// A picture a composition surface shows.
struct Frame {
    i32 width = 0, height = 0;
    std::vector<u32> pixels;             // B8G8R8A8, colours multiplied by alpha
    std::shared_ptr<const void> source;  // instead of a copy: what keeps `live` in place
    const u8* live = nullptr;
    u32 pitch = 0;
    bool opaque = false;  // alpha is to be ignored
    const u32* row(i32 y) const { return live ? reinterpret_cast<const u32*>(live + size_t(y) * pitch) : pixels.data() + size_t(y) * width; }
};

// A swap chain without a window presented to the surface with that handle.
bool show_frame(u64 surface, std::shared_ptr<Frame> f);
void frame_shown(u64 surface);  // the swap chain of this surface may draw the next one
std::shared_ptr<Frame> shown_frame(u64 surface);  // the last one, or null
// The display shows 60 pictures a second, by the clock: there is no other sign of the real one here (dxgk.cpp).
constexpr u64 kPicture = 1'000'000'000 / 60;
inline u64 display_clock() { return u64(std::chrono::steady_clock::now().time_since_epoch().count()); }  // in nanoseconds

}  // namespace pn::win32k
