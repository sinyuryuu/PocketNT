// TrueType fonts from C:\Windows\Fonts: outlines (glyf), character maps, metrics, and an
// anti-aliased scanline rasterizer.
#pragma once
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "../nt.hpp"

namespace pn::win32k {

struct Glyph {
    i32 width = 0, height = 0;  // bitmap
    i32 left = 0, top = 0;      // bitmap origin relative to the pen position on the baseline (top: up)
    i32 advance = 0;            // pixels
    std::vector<u8> alpha;      // width * height coverage, 0..255
};

// The coverage bits of OS/2: Unicode subranges and code pages (FONTSIGNATURE).
struct FontSignature {
    u32 usb[4];
    u32 csb[2];
};

class FontCode;

// The path of a font that a program has in memory: this and a descriptor.
constexpr std::string_view kFontInMemory = "/proc/self/fd/";

class FontFile {
public:
    static std::shared_ptr<FontFile> open(const std::string& host_path, u32 face_index);
    ~FontFile();

    u16 glyph_index(u32 cp) const;
    u16 units_per_em = 2048;
    i32 win_ascent = 0, win_descent = 0, line_gap = 0, avg_width = 0, max_advance = 0;
    u16 weight_class = 400;
    bool fixed = false, italic = false, symbol = false;
    u16 num_glyphs = 0;
    u8 panose[10] = {};
    FontSignature sig{};
    u32 os2 = 0, head = 0, hhea = 0, post = 0, directory = 0;  // table offsets
    std::string path;                             // on the host
    u64 written = 0;                              // the file's time, as Windows counts it
    u32 index = 0;                                // face in a collection
    bool windows = false;                         // from C:\\Windows\\Fonts
    // How many times the program added it, by FR_PRIVATE (1) and FR_NOT_ENUM (2).
    std::atomic<int> added[4] = {};
    bool there() const { return windows || added[0] > 0 || added[1] > 0 || added[2] > 0 || added[3] > 0; }
    bool listed() const { return windows || (there() && !(added[2] > 0 || added[3] > 0)); }
    std::u16string family, style, full;           // in the system's language, else English
    std::vector<std::u16string> families;         // the family name in every language

    struct Point {
        float x, y;
        bool on;
    };
    // The glyph's contours in font units (y up), from where the pen is.
    void outline(u16 g, std::vector<std::vector<Point>>& contours) const;
    i32 advance_units(u16 g) const;
    // Where the pen is among the coordinates of a glyph: the left side bearing says how far before the glyph's start.
    i32 pen_units(u16 g, int depth = 0) const;
    // Where the data of a glyph is, and how much.
    u32 glyph_offset(u16 g, u32& len) const;
    // The points of a glyph that is not made of others, and after which each contour ends; returns where its instructions are (their
    // length comes before them).
    u32 points(u32 glyph, std::vector<Point>& pts, std::vector<u16>& ends) const;
    // Another glyph that one is made of: how it is turned and sized, and its offset, or without bit 1 two points that meet.
    struct Part {
        u16 flags, glyph;
        i32 dx, dy;
        float xx = 1, xy = 0, yx = 0, yy = 1;
    };
    Part part(u32& at) const;
    // A table by its tag ('cmap' = 0x636d6170), or the whole file for 0, and for 'ttcf' in a collection.
    bool table(u32 tag, u32& offset, u32& length) const;
    // Runs of characters the font has: {first, count}.
    std::vector<std::pair<u32, u32>> coverage() const;
    // How wide the font itself says that a glyph is at a size (hdmx), -1 if it does not.
    i32 advance_at(u16 g, i32 em) const;
    // The size for a LOGFONT's height other than 0, and how far glyphs go up and down at it.
    struct Size {
        i32 em, ascent, descent;
        i64 scale;  // for what goes in proportion: pixels per font unit, times 65536 and rounded as Windows does
    };
    Size size_for(i32 height) const;

    const u8* bytes() const { return base_; }
    size_t size() const { return size_; }
    u8 b(u32 o) const { return o < size_ ? base_[o] : 0; }
    u16 u16_(u32 o) const { return static_cast<u16>((b(o) << 8) | b(o + 1)); }
    i16 i16_(u32 o) const { return static_cast<i16>(u16_(o)); }
    u32 u32_(u32 o) const { return (u32(u16_(o)) << 16) | u16_(o + 2); }

private:
    const u8* base_ = nullptr;
    size_t size_ = 0;
    u32 cmap_ = 0, cmap_format_ = 0, glyf_ = 0, loca_ = 0, hmtx_ = 0;
    u16 num_hmetrics_ = 0;
    bool long_loca_ = false;
    u32 hmtx_end_ = 0;

    mutable std::once_flag code_read_;
    mutable std::unique_ptr<FontCode> code_;
    void read_names(u32 name);
    void raw_outline(u16 g, std::vector<std::vector<Point>>& contours, int depth) const;
};

using Contours = std::vector<std::vector<FontFile::Point>>;

// Glyph numbers from kLinkedGlyph up are of other fonts, for characters that the face lacks; they get them as they are met, and
// mean the same in every font of the process.
constexpr u16 kLinkedGlyph = 0x8000;
struct LinkedGlyph {
    const FontFile* file;
    u16 glyph;
};
LinkedGlyph linked_glyph(u16 id);

// How far GDI slants the letters of a font that has no italic ones.
constexpr float kFontSlant = 0.34f;

// One face at one pixel size.
struct FontInstance {
    u32 id = 0;  // differs for every face, size and style; programs cache metrics under it
    std::shared_ptr<FontFile> file;
    std::shared_ptr<FontFile> fallback;  // the font of the installed language, where the face is not for it
    float scale = 0;   // pixels per font unit
    i32 em = 0;        // pixels
    i32 ascent = 0, descent = 0, internal_leading = 0, external_leading = 0;
    i32 ave_width = 0, max_width = 0;
    i32 weight = 400;
    bool italic = false, underline = false, strikeout = false, bold_synth = false;
    bool fixed_pitch = false;
    bool own_widths = true;  // those that the font has for the size count
    u8 charset = 1;
    std::u16string face;
    float turn[4] = {1, 0, 0, 1};  // where a pixel right and a pixel down go: other than this for text that is turned
    std::map<u32, Glyph> cache;

    // 0 when no font has it. Without `any`, only the face and the language's font count: programs that ask which characters a font
    // has look for another one themselves.
    u16 glyph_id(u32 codepoint, bool any = true) const;
    bool is_linked(u16 id) const { return id >= kLinkedGlyph && id >= file->num_glyphs && linked_glyph(id).file; }
    const Glyph& glyph_by_id(u16 id);
    const Glyph& glyph(u32 codepoint) { return glyph_by_id(glyph_id(codepoint)); }
    i32 advance(u32 codepoint) { return glyph(codepoint).advance; }
    // The font that a glyph is from, with its number there.
    LinkedGlyph glyph_source(u16 id) const;
    // How wide it is at a size, without what makes it bold.
    i32 advance_for(u16 id, i32 size) const;
    // Its contours in pixels, y up, through a matrix as in MAT2: to 1/64, as Windows has them.
    Contours outline(u16 id, const float m[4], bool bold) const;
};

// The picture of such contours for GetGlyphOutline, as small as they let it be: `alpha` is how many of `fine` x `fine` samples in a pixel are in
// them. With `bold_x` or `bold_y` the same is added once more, so many pixels to the right or up. Without `draw` it is only how large.
Glyph outline_picture(const Contours& contours, i32 fine, i32 bold_x, i32 bold_y, bool draw);

// The instance for a LOGFONT (height as LOGFONT.lfHeight: negative = em height, positive =
// cell height, 0 = default).
std::shared_ptr<FontInstance> font_instance(const std::u16string& face, i32 height, i32 weight, bool italic,
                                            bool underline, bool strikeout, u8 charset, bool own_widths = true);

// The same with its glyphs turned; their advance stays that along the line.
std::shared_ptr<FontInstance> turned_font(const std::shared_ptr<FontInstance>& f, const float turn[4]);

// Every face in C:\\Windows\\Fonts, and after them those the program added for itself. Its order stays, as programs know a face
// by its place.
const std::vector<std::shared_ptr<FontFile>>& all_fonts();
int add_fonts(const std::string& host_path, u32 flags);  // how many faces the file has
bool remove_fonts(const std::string& host_path, u32 flags);
// The character sets (LOGFONT.lfCharSet) a font covers.
std::vector<u8> font_charsets(const FontFile& f);

}  // namespace pn::win32k
