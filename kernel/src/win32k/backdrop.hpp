// What DWM draws behind what a program has in its window: the blurred wallpaper (Mica), and what is below the window (acrylic).
#pragma once
#include <memory>

#include "filter.hpp"

namespace pn::win32k {

struct Window;

// The wallpaper, blurred: one pixel for a square of so many, as it is the same nearly everywhere around it.
struct Wallpaper {
    static constexpr i32 kCoarse = 16;
    Image raw;
    std::shared_ptr<const Image> soft;
    bool look();  // true: it is not the one that it was
    static u32 at(const Image& soft, i32 x, i32 y);
};

// DWMWA_SYSTEMBACKDROP_TYPE. Any number can be set and is read back; 2 to 4 are Mica, acrylic and the other Mica.
bool has_backdrop(const Window* w);
// Only the active window shows it, and only with "Transparency effects"; otherwise there is one colour.
bool shows_backdrop(const Window* w);
// The same, and it is acrylic: it changes with what is below the window.
bool shows_below(const Window* w);
void look_at_transparency();  // a program asks for a backdrop, or says that a setting has changed
constexpr i32 kBlurReach = 96;  // from so far away something is in the blur

// Draws it at r, which is on the screen, in a picture that is `wide`. below(r, pixels) gives what is below the window there, in a picture of
// the screen's size; it is not asked for more than a few windows one above the other.
struct BelowWindow {
    virtual void draw(const Rect& r, u32* pixels) = 0;
};
void draw_backdrop(const Window* w, const Rect& r, u32* out, i32 wide, const Rect& screen, BelowWindow& below);
bool mica_changed();  // the wallpaper is another one than before


}  // namespace pn::win32k
