// The filters of DirectComposition: what they make of pictures.
#pragma once
#include <array>
#include <span>
#include <vector>

#include "draw.hpp"

namespace pn::win32k {

// Pixels of a window, B8G8R8A8 with the colours multiplied by alpha. There is nothing around them.
struct Image {
    Rect at;
    std::vector<u32> px;
    u32* row(i32 y) { return px.data() + size_t(y - at.top) * size_t(at.width()); }
    const u32* row(i32 y) const { return px.data() + size_t(y - at.top) * size_t(at.width()); }
    static Image of(const Rect& r) { return {r, std::vector<u32>(r.empty() ? 0 : size_t(r.width()) * size_t(r.height()))}; }
};

// The types as 26H2 numbers them, and what `n` holds for each.
struct Filter {
    enum Type : u32 {
        kAffine = 1,        // 3x2 matrix, 0: the nearest pixels
        kArithmetic = 6,    // four factors, clamped
        kBlend = 14,        // mode
        kBrightness = 16,   // x and y of white, and of black
        kColours = 24,      // 5x4 matrix, 2: of colours that alpha is not taken out of, clamped
        kComposite = 31,    // mode
        kBlur = 62,         // deviation, 1: nothing comes from and goes to what is around the picture
        kHue = 81,          // angle
        kLinear = 99,       // for red, green, blue and alpha: what is added, the factor, whether it is off; clamped
        kSaturation = 136,  // factor
        kShadow = 153,      // deviation, red, green, blue, alpha
        kTable = 169,       // whether red, green, blue, alpha are off; clamped
        kTurbulence = 176,  // place, frequency, size (two of each), octaves, seed, 1: of the absolute values
    };
    u32 type = 0;
    std::vector<float> n;
    std::array<std::vector<float>, 4> tables;
    float across = 1, down = 1;  // how much the visual is stretched
    bool operator==(const Filter&) const = default;

    static bool is(u32 type);
    // Where its picture is, when those of its inputs are there. x and y: the place of its visual.
    Rect bounds(std::span<const Rect> in, float x, float y) const;
    // And that picture, as far as it is within a rectangle.
    Image run(std::vector<Image>&& in, float x, float y, const Rect& within) const;
};

// An effect brush of Windows.UI.Composition: effects of Direct2D, one made of another. dcomp.dll sends them as a list, which is
// cut into parts where one needs what is around a pixel (a blur): a part is done for the whole picture before the next one.
struct Effect {
    enum Type : u32 {
        kFlood, kOpacity, kSaturation, kHue, kGrayscale, kInvert, kExposure, kContrast, kSepia, kTemperature, kTint, kLuminance, kGamma, kLinear,
        kColours, kCrossFade, kMask, kArithmetic, kComposite, kBlend, kBlur, kAffine, kBorder
    };
    struct Ref {
        enum : u32 { kNode = 1, kSource, kPart };
        u32 what, which;
        bool operator==(const Ref&) const = default;
    };
    struct Node {
        Type type;
        std::vector<Ref> in;
        std::vector<float> n;     // its properties one after the other, whole numbers too
        std::vector<u32> places;  // where each one begins
        bool operator==(const Node&) const = default;
    };
    // A property that the program has given a name, to change it later: the numbers are those of a colour, a matrix...
    struct Named {
        u32 node, property, type, how;
        bool operator==(const Named&) const = default;
    };
    u32 sources = 0;
    std::vector<std::vector<u32>> parts;
    std::vector<Node> nodes;
    std::vector<Named> names;
    bool operator==(const Effect&) const = default;

    bool read(std::span<const u8> list);
    void set(u32 name, std::span<const float> value);
    // How far from a pixel there is something that it depends on; and whether a source is needed as a whole, and as large as the brush
    // has it, however large that is in the window.
    float reach() const;
    bool whole(u32 source) const;
    // The picture at a rectangle. across and down: how much it is stretched.
    Image run(const std::vector<Image>& from, const Rect& at, float across, float down) const;
};

// The blur of DWM for what is behind a window: at the edges, the picture once more, turned round.
Image blurred(const Image& in, float deviation, const Rect& at);

}  // namespace pn::win32k
