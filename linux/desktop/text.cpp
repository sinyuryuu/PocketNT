#include "text.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

namespace text {
namespace {

struct Font {
    void* data = nullptr;
    stbtt_fontinfo info{};
};

// The first font the system picks for this character that stb_truetype can read (e.g. skipping CFF2 variable fonts).
// fontconfig's own command is on every desktop, so nothing has to be linked.
Font* load(Uint32 c) {
    char command[112], path[1024] = {}, number[16] = {};
    std::snprintf(command, sizeof command, "fc-match -s -f '%%{file}\\n%%{index}\\n' 'sans:charset=%x' 2>/dev/null", c);
    FILE* p = popen(command, "r");
    if (!p) return nullptr;
    static std::map<std::string, std::unique_ptr<Font>> all;
    Font* found = nullptr;
    for (int tried = 0; tried < 16 && std::fgets(path, sizeof path, p) && std::fgets(number, sizeof number, p); ++tried) {
        path[std::strcspn(path, "\n")] = 0;
        auto& f = all[std::string(path) + "\n" + number];
        if (!f) {
            f = std::make_unique<Font>();
            size_t n = 0;
            f->data = SDL_LoadFile(path, &n);
            const int start = f->data && n > 12 ? stbtt_GetFontOffsetForIndex(static_cast<unsigned char*>(f->data), std::atoi(number) & 0xFFFF) : -1;
            if (start < 0 || !stbtt_InitFont(&f->info, static_cast<unsigned char*>(f->data), start)) SDL_free(f->data), f->data = nullptr;
        }
        if (f->data && stbtt_FindGlyphIndex(&f->info, static_cast<int>(c))) {
            found = f.get();
            break;
        }
    }
    pclose(p);
    return found;
}

Font* font_for(Uint32 c) {
    static std::map<Uint32, Font*> known;
    static Font* usual = load('A');
    if (usual && usual->data && stbtt_FindGlyphIndex(&usual->info, static_cast<int>(c))) return usual;
    auto [at, fresh] = known.try_emplace(c, nullptr);
    if (fresh) at->second = load(c);
    return at->second && at->second->data && stbtt_FindGlyphIndex(&at->second->info, static_cast<int>(c)) ? at->second : nullptr;
}

struct Glyph {
    SDL_Texture* picture = nullptr;
    float x = 0, y = 0, w = 0, h = 0, advance = 0;
};

const Glyph* glyph(SDL_Renderer* to, Uint32 c, int size) {
    static std::map<std::pair<Uint32, int>, Glyph> all;
    static SDL_Renderer* whose;
    if (to && whose != to) all.clear(), whose = to;  // the pictures went with the renderer
    auto [at, fresh] = all.try_emplace({c, size});
    Glyph& g = at->second;
    if (!fresh && (g.picture || !to || !g.w)) return &g;
    Font* f = font_for(c);
    if (!f) return nullptr;
    const float scale = stbtt_ScaleForPixelHeight(&f->info, static_cast<float>(size));
    int advance, side, up, down, gap, w = 0, h = 0, x = 0, y = 0;
    stbtt_GetCodepointHMetrics(&f->info, static_cast<int>(c), &advance, &side);
    stbtt_GetFontVMetrics(&f->info, &up, &down, &gap);
    unsigned char* bits = stbtt_GetCodepointBitmap(&f->info, scale, scale, static_cast<int>(c), &w, &h, &x, &y);
    g = {nullptr, static_cast<float>(x), static_cast<float>(y) + static_cast<float>(up) * scale, bits ? static_cast<float>(w) : 0.0f, static_cast<float>(h), static_cast<float>(advance) * scale};
    if (to && bits) {
        std::vector<Uint32> px(static_cast<size_t>(w) * static_cast<size_t>(h));
        for (size_t i = 0; i < px.size(); ++i) px[i] = Uint32{bits[i]} << 24 | 0xFFFFFF;
        g.picture = SDL_CreateTexture(to, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        SDL_UpdateTexture(g.picture, nullptr, px.data(), w * 4);
        SDL_SetTextureBlendMode(g.picture, SDL_BLENDMODE_BLEND);
    }
    stbtt_FreeBitmap(bits, nullptr);
    return &g;
}

float line(SDL_Renderer* to, float x, float y, float size, SDL_Color k, const char* s, size_t n) {
    const float from = x;
    for (const char* end = s + n; s < end;) {
        size_t left = static_cast<size_t>(end - s);
        const Uint32 c = SDL_StepUTF8(&s, &left);
        if (!c) break;
        if (const Glyph* g = glyph(to, c, static_cast<int>(size))) {
            if (g->picture) {
                const SDL_FRect r{SDL_roundf(x + g->x), SDL_roundf(y + g->y), g->w, g->h};
                SDL_SetTextureColorMod(g->picture, k.r, k.g, k.b);
                SDL_RenderTexture(to, g->picture, nullptr, &r);
            }
            x += g->advance;
        } else {
            const float scale = size / 12;
            if (to && c < 128) {
                const char one[2] = {static_cast<char>(c), 0};
                float sx, sy;
                SDL_GetRenderScale(to, &sx, &sy);
                SDL_SetRenderScale(to, scale, scale), SDL_SetRenderDrawColor(to, k.r, k.g, k.b, 255);
                SDL_RenderDebugText(to, x / scale, y / scale + 2, one);
                SDL_SetRenderScale(to, sx, sy);
            }
            x += 8 * scale;
        }
    }
    return x - from;
}

}  // namespace

float draw(SDL_Renderer* to, float x, float y, float size, SDL_Color color, const std::string& s, float width, float* height) {
    float widest = 0;
    const float top = y;
    for (size_t at = 0; at <= s.size();) {
        size_t end = std::min(s.find('\n', at), s.size()), next = end + 1;
        while (width > 0 && line(nullptr, 0, 0, size, color, s.data() + at, end - at) > width) {
            const size_t space = s.rfind(' ', end - 1);
            if (space == s.npos || space <= at) break;
            end = space, next = space + 1;
        }
        widest = std::max(widest, line(to, x, y, size, color, s.data() + at, end - at));
        y += size * 1.3f;
        at = next;
    }
    if (height) *height = y - top;
    return widest;
}

}  // namespace text
