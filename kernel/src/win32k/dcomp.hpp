// What Direct3D's presents and DirectComposition's visuals share: surfaces (dcomp.cpp).
#pragma once
#include <chrono>
#include <iterator>
#include <memory>
#include <vector>

#include "../nt.hpp"
#include "../object.hpp"
#include "gdi.hpp"
#include "refresh.hpp"

namespace pn::win32k {

// Which picture of a composition surface something is: of which surface, the how manieth there, and its size. Surface 0: any.
struct Stamp {
    u64 surface = 0, serial = 0;
    i32 width = 0, height = 0;
};

// A picture a composition surface shows.
struct Frame {
    i32 width = 0, height = 0;
    std::vector<u32> pixels;             // B8G8R8A8, colours multiplied by alpha
    std::shared_ptr<const void> source;  // instead of a copy: what keeps `live` in place
    const u8* live = nullptr;
    u32 pitch = 0;
    bool opaque = false;  // alpha is to be ignored
    bool rgba = false;    // red comes first, in a texture of that format
    u64 surface = 0, serial = 0;  // see Stamp; a texture that the program draws on has none, as it is another one each time
    Rect recent[4];               // where it is not like the one before, like that and the one before it...
    Stamp stamp() const { return {surface, serial, width, height}; }
    // Where this picture is not like that one.
    Rect changed_since(const Stamp& old) const {
        const u64 n = serial - old.serial;
        if (!surface || surface != old.surface || width != old.width || height != old.height || n > std::size(recent)) return {0, 0, width, height};
        return n ? recent[n - 1] : Rect{};
    }
    const u32* row(i32 y) const { return live ? reinterpret_cast<const u32*>(live + size_t(y) * pitch) : pixels.data() + size_t(y) * width; }
};

// A swap chain without a window presented to the surface with that handle. changed: where it is not like the one before.
bool show_frame(u64 surface, std::shared_ptr<Frame> f, const Rect& changed);
std::shared_ptr<Semaphore> frame_slot_of(u64 surface);  // what the swap chain of this surface waits for before the next one
std::shared_ptr<Frame> shown_frame(u64 surface);  // the last one, or null
void windows_changed();  // something on the screen is not as it was, which an effect brush may show
// The display's pictures go by the clock, at refresh_rate(): there is no other sign of the real one here (dxgk.cpp).
inline u64 display_clock() { return u64(std::chrono::steady_clock::now().time_since_epoch().count()); }  // in nanoseconds

}  // namespace pn::win32k
