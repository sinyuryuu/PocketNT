// The instructions in a TrueType font, as far as the shape of a glyph depends on them: some fonts, among them DFKai-SB, put the
// parts that their characters are made of in place with them.
#pragma once
#include <vector>

#include "font.hpp"

namespace pn::win32k {

class FontCode {
public:
    explicit FontCode(const FontFile& f);

    // The contours of a glyph made of parts, after its instructions and those of the parts ran; false where they can not.
    bool outline(u16 g, std::vector<std::vector<FontFile::Point>>& contours) const;

    struct Spot {
        i32 x = 0, y = 0;
    };
    // Points that instructions move. The last four of a glyph are not drawn: where it starts and ends, across and down.
    struct Zone {
        std::vector<Spot> org, cur;
        std::vector<u8> on, touched;
        std::vector<u16> ends;
        void size(size_t n) { org.resize(n); cur.resize(n); on.resize(n); touched.resize(n); }
    };
    struct State {
        u32 rp[3] = {}, zp[3] = {1, 1, 1};
        i32 loop = 1, min_distance = 64, cut_in = 68, single_cut_in = 0, single_width = 0, delta_base = 9, delta_shift = 3;
        i32 period = 64, phase = 0, threshold = 32;  // rounding; no period: none
        bool flip = true;
        u32 control = 0;
        Spot projection{0x4000, 0}, freedom{0x4000, 0}, dual{0x4000, 0};
    };
    struct Function {
        u32 at = 0, end = 0;
    };
    // What the font's own programs leave for those of its glyphs.
    struct Setup {
        std::vector<i32> values, storage;
        std::vector<Function> functions, instructions;
        Zone twilight;
        State state;
    };

private:
    const FontFile& f_;
    Setup setup_;
    u32 stack_ = 0;
    bool usable_ = false;

    bool load(u16 g, Zone& z, u32& steps, int depth) const;
    bool run(u32 at, u32 len, Setup& s, Zone& z, u32& steps, bool first) const;
};

}  // namespace pn::win32k
